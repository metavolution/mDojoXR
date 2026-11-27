"""Exercise production draw transaction and temporal-pose compaction on host stubs."""
from pathlib import Path
import os
import shlex
import subprocess
import sys

from test_island_water_switch_admission import block

root = Path(__file__).resolve().parents[2]
output = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else root / '.work/temporal-collection-rollback'
output.relative_to(root)
output.mkdir(parents=True, exist_ok=True)
queue = (root / 'mGFX/src/DrawQueue.cpp').read_text()
drawable = (root / 'mGFX/src/Drawable.cpp').read_text()
material = (root / 'mGFX/include/mgfx/MaterialLibrary.h').read_text()
erase = block(queue, 'void DrawQueue::eraseItems(')
atomic = block(drawable, 'bool Drawable::tryAtomicOwnedDraws(').replace('Drawable::', 'Draw::', 1)
alternatives = block(drawable, 'bool Drawable::tryOwnedAlternatives(').replace('Drawable::', 'Draw::', 1)
live = block(material, '    [[nodiscard]] bool isLive(')
check = block(queue, 'bool DrawQueue::canDrawTemporalInstances(')
if '!m_matLib->isLive(material)' not in check:
    raise AssertionError('checked temporal draw no longer verifies material liveness')

program = r'''
#include "mgfx/DrawSelection.h"
#include <cassert>
#include <cstdint>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>
using mgfx::DrawSelectionScope;
struct Material { unsigned refCount=0; };
using MaterialHandle = unsigned;
struct MaterialLibrary { std::vector<Material> m_materials;
''' + live + r'''
};
struct Item { bool temporalInstances=false; std::uint32_t temporalInstanceFirst=0,instanceCount=0; };
struct DrawQueue {
    std::vector<Item> m_items; std::vector<int> m_temporalInstancePoses;
    std::size_t limit=4;
    const auto& items() const { return m_items; }
    void eraseItems(std::size_t first,std::size_t last) noexcept;
    void rollbackItems(std::size_t count) noexcept { if (count<=m_items.size()) eraseItems(count,m_items.size()); }
    bool draw(int first,unsigned count) {
        if (m_temporalInstancePoses.size()+count>limit) return false;
        const auto index=m_temporalInstancePoses.size();
        for (unsigned i=0;i<count;++i) m_temporalInstancePoses.push_back(first+int(i));
        m_items.push_back({true,static_cast<std::uint32_t>(index),count});
        return true;
    }
};
''' + erase + r'''
struct Loop { bool frameActive() const { return true; } };
struct Engine { Loop loop; Loop& frameLoop() { return loop; } };
struct Draw {
    Engine* m_engine; DrawQueue* m_dq; DrawSelectionScope* m_drawSelectionScope=nullptr;
    bool tryAtomicOwnedDraws(const std::function<bool()>&);
    bool tryOwnedAlternatives(const std::function<bool()>&,const std::function<bool()>&,bool&);
};
''' + atomic + '\n' + alternatives + r'''
int main() {
    MaterialLibrary lib{{Material{1},Material{0}}};
    assert(lib.isLive(0) && !lib.isLive(1) && !lib.isLive(2));
    Engine engine; DrawQueue q; Draw d{&engine,&q}; bool selected=false;
    assert(!d.tryAtomicOwnedDraws([&] { assert(q.draw(10,4)); return false; }));
    assert(q.m_items.empty() && q.m_temporalInstancePoses.empty());
    assert(q.draw(20,4)); q.rollbackItems(0);
    assert(d.tryOwnedAlternatives([&] { return q.draw(30,2); },
        [&] { assert(q.draw(40,2)); return false; },selected) && !selected);
    assert((q.m_temporalInstancePoses==std::vector<int>{30,31}));
    assert(q.draw(50,2)); q.rollbackItems(0);
    q.limit=8; assert(q.draw(1,1));
    assert(d.tryOwnedAlternatives([&] { return q.draw(10,2); },
        [&] { return q.draw(20,3); },selected) && selected);
    assert((q.m_temporalInstancePoses==std::vector<int>{1,20,21,22}));
    assert(q.m_items.size()==2 && q.m_items[0].temporalInstanceFirst==0 &&
           q.m_items[1].temporalInstanceFirst==1);
    assert(!d.tryAtomicOwnedDraws([&] {
        assert(q.draw(30,1));
        assert(!d.tryAtomicOwnedDraws([&] { assert(q.draw(40,1)); return false; }));
        assert(q.draw(50,1)); return false;
    }));
    assert((q.m_temporalInstancePoses==std::vector<int>{1,20,21,22}));
    try { d.tryAtomicOwnedDraws([&]() -> bool { assert(q.draw(60,1)); throw std::runtime_error("reject"); }); }
    catch (const std::runtime_error&) {}
    assert((q.m_temporalInstancePoses==std::vector<int>{1,20,21,22}));
    q.rollbackItems(0); q.limit=4;
    assert(d.tryOwnedAlternatives([&] { return q.draw(70,4); },
        [&] { return q.draw(80,1); },selected) && !selected);
    assert((q.m_temporalInstancePoses==std::vector<int>{70,71,72,73}));
    std::cout << "temporal collection rollback passed\n";
}
'''
source = output / 'contract.cpp'
binary = output / 'contract'
source.write_text(program)
compiler = shlex.split(os.environ.get('CXX', 'c++'))
subprocess.run(compiler + ['-std=c++20', '-O0', '-Wall', '-Wextra',
               '-I', str(root / 'mGFX/include'), str(source), '-o', str(binary)],
               env=dict(os.environ, TMPDIR=str(output)), check=True)
subprocess.run([str(binary)], check=True)

# Exercise the actual checked temporal collection with a tiny arena/draw
# boundary. The lower draw implementation is stubbed here; this fixture proves
# world-pose collection and validation, not native playback or GPU culling.
collect = block(queue, 'bool DrawQueue::drawTemporalInstances(')
finite_vec = block(queue, '[[nodiscard]] bool finiteVector(')
finite_affine = block(queue, '[[nodiscard]] bool finiteAffine(')
mesh_pass = (root / 'mGFX/src/MeshPass.cpp').read_text()
same_predecessor = block(mesh_pass, '[[nodiscard]] bool sameTemporalPredecessor(')
same_vec = block(mesh_pass, '[[nodiscard]] bool sameVec4Exact(')
same_mat = block(mesh_pass, '[[nodiscard]] bool sameMat4Exact(')
direct_run = block(mesh_pass, '[[nodiscard]] bool canShareDirectInstanceRun(')
program = r'''
#include "mgfx/TemporalRigidHistory.h"
#include "mgfx/TemporalMotionContract.h"
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>
using namespace mgfx;
using VkDeviceSize = std::uint64_t;
using MaterialHandle = unsigned;
namespace vk {
enum class MeshVertexFormat { Canonical, Other };
struct Mesh { std::vector<int> chunks_{1}; MeshVertexFormat vertexFormat() const { return MeshVertexFormat::Canonical; }
    const auto& chunks() const { return chunks_; } };
struct InstanceData { math::mat4 model{1.f}; math::vec4 baseColorTint{1.f}, pbrOverride{0.f}, velocity{0.f}; };
}
namespace pbr { enum class RenderMode { Full }; }
struct Material { bool alphaTestedShadow=false, usesSceneRefraction=false; };
struct MaterialLibrary { Material entry; bool isLive(unsigned h) const { return h==0; }
    const Material& getForDraw(unsigned) const { return entry; } };
''' + finite_vec + '\n' + finite_affine + r'''
struct Item { bool temporalInstances=false; std::uint32_t temporalInstanceFirst=0, instanceCount=0; };
struct DrawQueue {
    struct Arena { VkDeviceSize byteOffset=0, capacity=4096; };
    MaterialLibrary* m_matLib; std::vector<Arena> m_instanceArenas{{}};
    std::size_t m_currentFrameForArena=0, m_maxTemporalInstancesPerFrame=4;
    std::vector<TemporalRigidPose> m_temporalInstancePoses;
    std::vector<Item> m_items;
    bool canDrawTemporalInstances(const vk::Mesh&, MaterialHandle, std::span<const vk::InstanceData>,
        std::span<const TemporalObjectId>, const math::mat4&, const math::vec4&) const noexcept;
    bool drawTemporalInstances(const vk::Mesh&, MaterialHandle, std::span<const vk::InstanceData>,
        std::span<const TemporalObjectId>, const math::mat4&, const math::vec4&, bool);
    void rollbackItems(std::size_t n) { m_items.resize(n); m_temporalInstancePoses.clear(); }
    void drawInstanced(const vk::Mesh&, MaterialHandle, std::span<const vk::InstanceData> instances,
        const math::mat4&, const math::vec4&, pbr::RenderMode, unsigned, bool, bool, const math::vec4&) {
        m_instanceArenas[0].byteOffset += instances.size() * sizeof(vk::InstanceData);
        m_items.push_back({false,0,static_cast<std::uint32_t>(instances.size())});
    }
};
''' + check + '\n' + collect + r'''
struct Drawable { struct Item {
    bool temporalRigidPredecessorValid=false, isIndirect=false, alphaTestedShadow=false, hasSkinning=false;
    const void* mesh=nullptr;
    std::uint32_t temporalTransformIndex=0, indexCount=3, firstIndex=0, firstInstance=0, instanceCount=1;
    std::uint32_t material=0, featureFlags=0, jointOffset=0;
    std::uint64_t instanceBuf=0, instanceOffset=0, dynamicVbo=0, dynamicVboOffset=0;
    pbr::RenderMode renderMode=pbr::RenderMode::Full;
    math::mat4 groupModel{1.f}; math::vec4 baseColorTint{1.f}, extraData{0.f};
}; };
''' + same_predecessor + '\n' + same_vec + '\n' + same_mat + '\n' + direct_run + r'''
int main() {
    MaterialLibrary lib; DrawQueue q{}; q.m_matLib=&lib; vk::Mesh mesh;
    std::vector<vk::InstanceData> instances(2);
    instances[0].model[3][0]=1.f; instances[1].model[3][0]=2.f;
    std::vector<TemporalObjectId> ids{{11,1},{22,1}};
    math::mat4 group(1.f); group[0][0]=2.f; group[3][0]=10.f;
    assert(q.drawTemporalInstances(mesh,0,instances,ids,group,math::vec4(1.f),false));
    assert(q.m_items.size()==1 && q.m_items[0].temporalInstances && q.m_items[0].temporalInstanceFirst==0);
    assert(q.m_temporalInstancePoses[0].model[3][0]==12.f && q.m_temporalInstancePoses[1].model[3][0]==14.f);
    assert(q.m_temporalInstancePoses[0].model[0][0]==2.f);
    auto before=q.m_instanceArenas[0].byteOffset;
    lib.entry.alphaTestedShadow=true;
    assert(!q.drawTemporalInstances(mesh,0,instances,ids,group,math::vec4(1.f),false));
    assert(q.m_items.size()==1 && q.m_instanceArenas[0].byteOffset==before);
    lib.entry.alphaTestedShadow=false;
    ids[0].revision=0;
    assert(!q.drawTemporalInstances(mesh,0,instances,ids,group,math::vec4(1.f),false));
    assert(q.m_temporalInstancePoses.size()==2);
    Drawable::Item a, b;
    assert(sameTemporalPredecessor(a,b));
    a.temporalRigidPredecessorValid=true; assert(!sameTemporalPredecessor(a,b));
    b.temporalRigidPredecessorValid=true; a.temporalTransformIndex=3; b.temporalTransformIndex=3;
    assert(sameTemporalPredecessor(a,b));
    b.temporalTransformIndex=4; assert(!sameTemporalPredecessor(a,b));
    a.temporalTransformIndex=b.temporalTransformIndex=MGFX_TEMPORAL_INSTANCE_INDEX_BIT | 4u;
    assert(!sameTemporalPredecessor(a,b));
    Drawable::Item previous, next;
    previous.mesh=next.mesh=&mesh;
    next.firstInstance=1;
    assert(canShareDirectInstanceRun(previous,next,true,1));
    previous.temporalRigidPredecessorValid=true;
    previous.temporalTransformIndex=MGFX_TEMPORAL_INSTANCE_INDEX_BIT | 4u;
    assert(!canShareDirectInstanceRun(previous,next,true,1));
    previous.temporalRigidPredecessorValid=false;
    next.temporalRigidPredecessorValid=true;
    assert(!canShareDirectInstanceRun(previous,next,true,1));
}
'''
source.write_text(program)
glm_include = os.environ.get('MGFX_TEST_GLM_INCLUDE', str(root / 'build/mgfx-launcher/_deps/glm-src'))
glm_args = [part for path in glm_include.split(';') if path for part in ('-isystem', path)]
subprocess.run(compiler + ['-std=c++20', '-O0', '-Wall', '-Wextra', '-Werror', '-pedantic',
               '-I', str(root / 'mGFX/include'), *glm_args, str(source), '-o', str(binary)],
               env=dict(os.environ, TMPDIR=str(output)), check=True)
subprocess.run([str(binary)], check=True)
