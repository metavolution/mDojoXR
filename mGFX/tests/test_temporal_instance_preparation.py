"""Compile the actual frame-plan admission branches against bounded host stubs."""
from pathlib import Path
import os
import subprocess
import sys

root = Path(__file__).resolve().parents[2]
source = (root / "mGFX/src/Engine_FramePlan.cpp").read_text()
work = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else root / ".work/temporal-instance-test"
if not work.is_relative_to(root):
    raise ValueError("fixture directory must remain inside the project")
work.mkdir(parents=True, exist_ok=True)


def balanced(start):
    pos = source.index(start)
    opening = source.index("{", pos)
    depth = 0
    for end in range(opening, len(source)):
        if source[end] == "{":
            depth += 1
        elif source[end] == "}":
            depth -= 1
            if depth == 0:
                return source[pos:end + 1]
    raise ValueError(f"unbalanced source: {start}")


reset = balanced("void Engine::resetTemporalRigidIndex()")
lookup = balanced("Engine::TemporalRigidIndexEntry* Engine::findTemporalRigidIndexSlot(")
equal = balanced("[[nodiscard]] bool exactRigidTransformEqual(")
color_guard = balanced("if (it.translucent)")
instances = balanced("if (it.temporalInstances)")
direct_begin = source.index("std::size_t poseIndex = rigidCandidate.poses.size();", source.index("if (it.temporalInstances)"))
direct_end = source.index("it.temporalRigidPredecessorValid = true;", direct_begin) + len("it.temporalRigidPredecessorValid = true;")
direct = source[direct_begin:direct_end]

program = r'''
#include "mgfx/TemporalRigidHistory.h"
#include "mgfx/TemporalHistoryAdmission.h"
#include "mgfx/TemporalMotionContract.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>
using namespace mgfx;
''' + equal + r'''
struct Mesh { std::vector<int> chunk{1}; const auto& chunks() const { return chunk; } };
struct Item {
    bool temporalInstances = true, isCompact = false, waterVertex = false, usesSceneDepthWater = false;
    bool translucent = false, alphaTestedShadow = false, isIndirect = false;
    bool hasSkinning = false, externalInstanceStream = false, externalVertexStream = false;
    std::uint32_t featureFlags = 0, temporalInstanceFirst = 0, instanceCount = 0, firstInstance = 0;
    std::uint32_t temporalTransformIndex = 0;
    bool temporalRigidPredecessorValid = false;
    TemporalObjectId temporalObject{};
    math::mat4 groupModel{1.0f};
    Mesh* mesh = nullptr;
};
struct Queue {
    std::vector<TemporalRigidPose> poses;
    std::span<const TemporalRigidPose> temporalInstancePoses() const { return poses; }
};
struct Engine {
    struct TemporalRigidIndexEntry {
        TemporalObjectId object{}; std::uint32_t poseIndex = 0, epoch = 0; bool instanced = false;
    };
    TemporalRigidHistory m_temporalRigidHistory{4};
    std::vector<TemporalRigidIndexEntry> m_temporalRigidIndex = std::vector<TemporalRigidIndexEntry>(8);
    std::uint32_t m_temporalRigidIndexEpoch = 0;
    std::vector<std::uint8_t> m_temporalRigidPredecessorValid = std::vector<std::uint8_t>(4);
    bool m_temporalInstancesEnabled = true;
    struct AttachmentPlan { bool temporalDepthHistory = false; } m_presentationAttachmentPlan;
    Queue queue; Queue* m_drawQueue = &queue;
    struct Candidate { std::vector<TemporalRigidPose> poses; bool coherent = true; } candidate;
    struct Plan { TemporalHistoryAdmission temporalHistory; } plan;
    std::vector<math::mat4> previous = std::vector<math::mat4>(8, math::mat4(1.0f));
    void resetTemporalRigidIndex() noexcept;
    TemporalRigidIndexEntry* findTemporalRigidIndexSlot(TemporalObjectId object) noexcept;
    void prepare(std::vector<Item>& items) {
        resetTemporalRigidIndex(); candidate = {}; plan = {};
        auto& rigidCandidate = candidate;
        auto* previousRigidModels = previous.data();
        const std::size_t maxRigidCandidateObjects = m_temporalRigidHistory.capacity();
        const std::uint64_t predecessorSequence = m_temporalRigidHistory.renderSequence();
        std::size_t instanceMatrixCount = 0;
        for (auto& it : items) {
''' + color_guard + "\n" + instances + r'''
            const std::uint32_t deformationSignature = 0U;
''' + direct + r'''
        }
    }
};
''' + reset + "\n" + lookup + r'''
static TemporalRigidPose pose(std::uint64_t id, std::uint64_t revision, float x) {
    TemporalRigidPose p{{id, revision}, math::mat4(1.0f)}; p.model[3][0] = x; return p;
}
static Item batch(Mesh& mesh, unsigned first, unsigned count) {
    Item it{}; it.mesh = &mesh; it.temporalInstanceFirst = first; it.instanceCount = count; return it;
}
static Item directItem(std::uint64_t id, std::uint64_t revision, float x) {
    Item it{}; it.temporalInstances = false; it.temporalObject = {id, revision}; it.groupModel[3][0] = x; return it;
}
int main() {
    Engine e; Mesh mesh;
    // Collection supplies world matrices, including the nonidentity group.
    math::mat4 group(1.0f); group[0][0] = 2.0f; group[3][0] = 10.0f;
    auto a = pose(11, 1, 1), b = pose(22, 1, 2);
    a.model = group * a.model; b.model = group * b.model;
    e.queue.poses = {a, b};
    std::vector<Item> items{batch(mesh, 0, 2)};
    e.prepare(items);
    assert(e.candidate.coherent && !items[0].temporalRigidPredecessorValid);
    assert(e.plan.temporalHistory.rejectedBy(TemporalHistoryRejection::MissingRigidPredecessor));
    assert(e.plan.temporalHistory.allowsResolve() && !e.plan.temporalHistory.allowsReprojection());
    assert(e.m_temporalRigidHistory.commit(e.candidate.poses, 1));
    e.queue.poses = {pose(22, 1, 20), pose(11, 1, 10)};
    items = {batch(mesh, 0, 2)}; e.prepare(items);
    assert(items[0].temporalRigidPredecessorValid);
    auto base = items[0].temporalTransformIndex & ~MGFX_TEMPORAL_INSTANCE_INDEX_BIT;
    assert((items[0].temporalTransformIndex & MGFX_TEMPORAL_INSTANCE_INDEX_BIT) && base == 4);
    assert(base + 2 <= e.previous.size());
    assert(e.previous[base][3][0] == 14 && e.previous[base + 1][3][0] == 12);
    assert(e.previous[base][0][0] == 2 && e.previous[base + 1][0][0] == 2);
    // A rejected attempt does not commit; retry observes the same accepted poses.
    items = {batch(mesh, 0, 2)}; e.prepare(items);
    assert(e.previous[base][3][0] == 14 && e.previous[base + 1][3][0] == 12);
    assert(e.m_temporalRigidHistory.commit(e.candidate.poses, 2));
    e.queue.poses[0].object.revision = 2;
    items = {batch(mesh, 0, 2)}; e.prepare(items);
    assert(e.candidate.coherent && !items[0].temporalRigidPredecessorValid);
    assert(e.plan.temporalHistory.rejectedBy(TemporalHistoryRejection::MissingRigidPredecessor));
    assert(e.plan.temporalHistory.allowsResolve() && !e.plan.temporalHistory.allowsReprojection());
    assert(e.m_temporalRigidHistory.commit(e.candidate.poses, 3));
    items = {batch(mesh, 0, 2)}; e.prepare(items);
    assert(items[0].temporalRigidPredecessorValid && e.plan.temporalHistory.allowsReprojection());
    // Birth, accepted removal and later reappearance each require a cold seed.
    Engine churn;
    churn.queue.poses = {pose(1,1,1), pose(2,1,2)};
    items = {batch(mesh,0,2)}; churn.prepare(items);
    assert(churn.m_temporalRigidHistory.commit(churn.candidate.poses,1));
    churn.queue.poses = {pose(2,1,20), pose(3,1,30)};
    items = {batch(mesh,0,2)}; churn.prepare(items);
    assert(!items[0].temporalRigidPredecessorValid && !churn.plan.temporalHistory.allowsReprojection());
    assert(churn.m_temporalRigidHistory.commit(churn.candidate.poses,2));
    items = {batch(mesh,0,2)}; churn.prepare(items);
    assert(items[0].temporalRigidPredecessorValid && churn.plan.temporalHistory.allowsReprojection());
    assert(churn.m_temporalRigidHistory.commit(churn.candidate.poses,3));
    churn.queue.poses = {pose(1,1,100), pose(3,1,300)};
    items = {batch(mesh,0,2)}; churn.prepare(items);
    assert(!items[0].temporalRigidPredecessorValid && !churn.plan.temporalHistory.allowsReprojection());
    Item badInstance = batch(mesh,0,2);
    badInstance.firstInstance = 1;
    items = {badInstance}; churn.prepare(items);
    assert(!churn.plan.temporalHistory.allowsResolve() && !items[0].temporalRigidPredecessorValid);
    badInstance.firstInstance = 0; badInstance.usesSceneDepthWater = true;
    items = {badInstance}; churn.prepare(items);
    assert(!churn.plan.temporalHistory.allowsResolve() && !items[0].temporalRigidPredecessorValid);
    // Duplicate IDs are refused across batches, including distinct revisions.
    e.queue.poses = {pose(11, 1, 1), pose(11, 2, 2)};
    items = {batch(mesh, 0, 1), batch(mesh, 1, 1)}; e.prepare(items);
    assert(!e.candidate.coherent && e.plan.temporalHistory.rejectedBy(TemporalHistoryRejection::ConflictingRigidObjectId));
    items = {directItem(11, 1, 1), batch(mesh, 0, 1)}; e.prepare(items);
    assert(!e.candidate.coherent && e.plan.temporalHistory.rejectedBy(TemporalHistoryRejection::ConflictingRigidObjectId));
    items = {batch(mesh, 0, 1), directItem(11, 1, 1)}; e.prepare(items);
    assert(!e.candidate.coherent && e.plan.temporalHistory.rejectedBy(TemporalHistoryRejection::ConflictingRigidObjectId));
    e.queue.poses = {pose(1,1,1), pose(2,1,2), pose(3,1,3), pose(4,1,4), pose(5,1,5)};
    items = {batch(mesh, 0, 3), batch(mesh, 3, 2)}; e.prepare(items);
    assert(!e.candidate.coherent && e.plan.temporalHistory.rejectedBy(TemporalHistoryRejection::RigidHistoryCapacity));
    assert(e.candidate.poses.size() == 3 && e.previous.size() == 8);
    // An accepted incoherent frame invalidates its predecessor ledger.
    e.m_temporalRigidHistory.invalidateAt(3);
    math::mat4 ignored{1.0f};
    assert(!e.m_temporalRigidHistory.findPredecessor({11,1}, 3, ignored));
    items = {batch(mesh, 0, 3), batch(mesh, 3, 1)}; e.prepare(items);
    assert(e.candidate.coherent && e.m_temporalRigidHistory.commit(e.candidate.poses, 4));
    items = {batch(mesh, 0, 3), batch(mesh, 3, 1)}; e.prepare(items);
    assert(items[0].temporalRigidPredecessorValid && items[1].temporalRigidPredecessorValid);
    assert((items[0].temporalTransformIndex & ~MGFX_TEMPORAL_INSTANCE_INDEX_BIT) == 4);
    assert((items[1].temporalTransformIndex & ~MGFX_TEMPORAL_INSTANCE_INDEX_BIT) == 7);
    assert(e.previous[7][3][0] == 4);
    // Translucent color has no matching motion/depth even without the pilot.
    Item blended = directItem(4, 1, 40);
    blended.translucent = true;
    items = {batch(mesh, 0, 3), blended}; e.prepare(items);
    assert(items[0].temporalRigidPredecessorValid && !items[1].temporalRigidPredecessorValid);
    assert(e.candidate.coherent && e.candidate.poses.size() == 3);
    assert(!e.plan.temporalHistory.allowsResolve());
    assert(e.plan.temporalHistory.rejectedBy(TemporalHistoryRejection::UnprovenColorObservation));
    // This remains unsupported with the depth-history pilot.
    e.m_presentationAttachmentPlan.temporalDepthHistory = true;
    items = {batch(mesh, 0, 3), blended}; e.prepare(items);
    assert(items[0].temporalRigidPredecessorValid && !items[1].temporalRigidPredecessorValid);
    assert(e.candidate.coherent && e.candidate.poses.size() == 3);
    assert(e.plan.temporalHistory.rejectedBy(TemporalHistoryRejection::UnprovenColorObservation));
    assert(e.m_temporalRigidHistory.commit(e.candidate.poses, 5));
    assert(e.m_temporalRigidHistory.findPredecessor({1,1}, 5, ignored));
    assert(!e.m_temporalRigidHistory.findPredecessor({4,1}, 5, ignored));
    // A direct supported object seeds on its first accepted observation.
    items = {directItem(88, 1, 8)}; e.prepare(items);
    assert(!items[0].temporalRigidPredecessorValid &&
           e.plan.temporalHistory.rejectedBy(TemporalHistoryRejection::MissingRigidPredecessor) &&
           e.plan.temporalHistory.allowsResolve() && !e.plan.temporalHistory.allowsReprojection());
    assert(e.m_temporalRigidHistory.commit(e.candidate.poses, 6));
    items = {directItem(88, 1, 9)}; e.prepare(items);
    assert(items[0].temporalRigidPredecessorValid && e.plan.temporalHistory.allowsReprojection());
    // A real unsupported reason dominates a simultaneous cold miss.
    TemporalHistoryAdmission mixed;
    mixed.reject(TemporalHistoryRejection::MissingRigidPredecessor);
    mixed.reject(TemporalHistoryRejection::UnprovenRigidTransform);
    assert(!mixed.allowsResolve() && !mixed.allowsReprojection());
}
'''
cpp = work / "temporal_instance_preparation.cpp"
cpp.write_text(program)
binary = work / "temporal_instance_preparation"
env = dict(os.environ, TMPDIR=str(work))
glm_include = os.environ.get("MGFX_TEST_GLM_INCLUDE", str(root / "build/mgfx-launcher/_deps/glm-src"))
glm_args = [part for path in glm_include.split(";") if path for part in ("-isystem", path)]
subprocess.run(["c++", "-std=c++23", "-Wall", "-Wextra", "-Werror", "-pedantic",
                "-I", str(root / "mGFX/include"), *glm_args, str(cpp), "-o", str(binary)],
               env=env, check=True)
subprocess.run([str(binary)], env=env, check=True)
