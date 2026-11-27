"""Exercise the production atlas admission cache with controlled resource ownership."""
from pathlib import Path
import os
import shlex
import subprocess
import sys

from test_island_water_switch_admission import block

root = Path(__file__).resolve().parents[2]
output = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else root / '.work/shadow-atlas-cache'
output.relative_to(root)
output.mkdir(parents=True, exist_ok=True)
source = (root / 'mGFX/src/ShadowPass.cpp').read_text()
header = (root / 'mGFX/src/ShadowPass.h').read_text()
assign = block(source, 'void ShadowPass::assignShadowAtlasTiles(')
invalidate = block(header, '    void invalidateShadowAtlasAdmission()')
set_config = block(header, '    void setConfig(')
for name in ('void ShadowPass::initialize(', 'void ShadowPass::destroy('):
    if 'invalidateShadowAtlasAdmission();' not in block(source, name):
        raise AssertionError(name + ' does not invalidate atlas admission')

program = r'''
#include "mgfx/ShadowAtlasAdmission.h"
#include <algorithm>
#include <cassert>
#include <iostream>
#include <vector>
using namespace mgfx;
constexpr bool VK_NULL_HANDLE=false;
struct ShadowAtlas { bool image=false,view=false; };
struct ShadowPass {
    ShadowPassConfig m_cfg{};
    ShadowAtlasAdmission m_shadowAtlasAdmission{};
    std::uint64_t m_shadowAtlasLightsGeneration=0;
    bool m_shadowAtlasAdmissionDirty=true;
    std::uint32_t m_ownedAtlasSize=0;
    std::vector<int> m_targets;
    std::vector<ShadowAtlas> m_atlases;
''' + invalidate + '\n' + set_config + r'''
    void assignShadowAtlasTiles(const pbr::LightSourceRegistry&,std::uint64_t=0);
};
''' + assign + r'''
void same(const ShadowAtlasAdmission& a,const ShadowAtlasAdmission& b) {
    assert(a.requestedCount==b.requestedCount && a.unsupportedCount==b.unsupportedCount &&
           a.invalidCount==b.invalidCount && a.unavailableCount==b.unavailableCount &&
           a.capacityRefusedCount==b.capacityRefusedCount && a.selectedCount==b.selectedCount &&
           a.selectedSourceSlots==b.selectedSourceSlots && a.matrices==b.matrices);
}
int main() {
    ShadowPass pass; pass.m_targets.resize(1); pass.m_atlases.push_back({true,true});
    pass.m_ownedAtlasSize=pass.m_cfg.shadowAtlasSize;
    pbr::LightSourceRegistry lights{};
    auto& spot=lights.slots[3]; spot.kind=pbr::LightKind::Spot; spot.castsShadow=true;
    spot.positionOrDirection={1,2,3}; spot.spotDirection={0,-1,0};
    spot.outerConeRadians=.4f; spot.rangeMeters=25;
    pass.assignShadowAtlasTiles(lights,7);
    same(pass.m_shadowAtlasAdmission,admitShadowAtlasLights(lights,pass.m_cfg,true));
    // Deliberately violate the caller's token promise to detect actual reuse.
    spot.positionOrDirection.x=9;
    const auto changed=admitShadowAtlasLights(lights,pass.m_cfg,true);
    pass.assignShadowAtlasTiles(lights,7);
    assert(pass.m_shadowAtlasAdmission.matrices[0]!=changed.matrices[0]);
    pass.assignShadowAtlasTiles(lights,8);
    same(pass.m_shadowAtlasAdmission,changed);
    // Token zero keeps the original direct-call contract, on every call.
    spot.positionOrDirection.x=10;
    pass.assignShadowAtlasTiles(lights);
    same(pass.m_shadowAtlasAdmission,admitShadowAtlasLights(lights,pass.m_cfg,true));
    spot.positionOrDirection.x=11;
    pass.assignShadowAtlasTiles(lights);
    same(pass.m_shadowAtlasAdmission,admitShadowAtlasLights(lights,pass.m_cfg,true));
    pass.assignShadowAtlasTiles(lights,9);
    auto cfg=pass.m_cfg; cfg.shadowZNear=.5f; pass.setConfig(cfg);
    pass.assignShadowAtlasTiles(lights,9);
    same(pass.m_shadowAtlasAdmission,admitShadowAtlasLights(lights,cfg,true));
    // Owner transitions explicitly invalidate even if light generation stays.
    pass.m_atlases[0].view=false; pass.invalidateShadowAtlasAdmission();
    pass.assignShadowAtlasTiles(lights,9);
    same(pass.m_shadowAtlasAdmission,admitShadowAtlasLights(lights,cfg,false));
    assert(pass.m_shadowAtlasAdmission.unavailableCount==1);
    pass.m_atlases[0].view=true; pass.invalidateShadowAtlasAdmission();
    pass.assignShadowAtlasTiles(lights,9);
    same(pass.m_shadowAtlasAdmission,admitShadowAtlasLights(lights,cfg,true));
    assert(pass.m_shadowAtlasAdmission.selectedSourceSlots[0]==3);
    cfg.shadowAtlasSize=4096; pass.setConfig(cfg);
    pass.assignShadowAtlasTiles(lights,9);
    same(pass.m_shadowAtlasAdmission,admitShadowAtlasLights(lights,cfg,false));
    cfg.shadowAtlasSize=2048; pass.setConfig(cfg);
    pass.assignShadowAtlasTiles(lights,9);
    same(pass.m_shadowAtlasAdmission,admitShadowAtlasLights(lights,cfg,true));
    // A new light generation must update slot mappings and diagnostics too.
    lights.slots[1]=spot; lights.slots[3].castsShadow=false;
    lights.slots[5].kind=pbr::LightKind::Point; lights.slots[5].castsShadow=true;
    pass.assignShadowAtlasTiles(lights,10);
    same(pass.m_shadowAtlasAdmission,admitShadowAtlasLights(lights,cfg,true));
    assert(pass.m_shadowAtlasAdmission.selectedSourceSlots[0]==1 &&
           pass.m_shadowAtlasAdmission.unsupportedCount==1);
    // Explicit invalidation also handles a wrapped/reused caller generation.
    lights.slots[1].positionOrDirection.x=12; pass.invalidateShadowAtlasAdmission();
    pass.assignShadowAtlasTiles(lights,10);
    same(pass.m_shadowAtlasAdmission,admitShadowAtlasLights(lights,cfg,true));
    std::cout << "shadow atlas cache contract passed\n";
}
'''
source_file = output / 'contract.cpp'
binary = output / 'contract'
source_file.write_text(program)
compiler = shlex.split(os.environ.get('CXX', 'c++'))
glm = os.environ.get('MGFX_TEST_GLM_INCLUDE', str(root / 'build/mgfx-launcher/_deps/glm-src'))
subprocess.run(compiler + ['-std=c++20', '-DGLM_FORCE_DEPTH_ZERO_TO_ONE', '-O0',
               '-I', str(root / 'mGFX/include'), '-I', glm, str(source_file), '-o', str(binary)], check=True)
subprocess.run([str(binary)], check=True)
