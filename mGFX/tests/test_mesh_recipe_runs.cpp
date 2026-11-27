#include <array>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include "mgfx/TemporalMotionContract.h"
namespace math {
using vec4 = std::array<float, 4>;
using mat4 = std::array<vec4, 4>;
}
namespace {
unsigned checks = 0;
void check(bool yes, const char* message) { ++checks; if (!yes) throw std::runtime_error(message); }
struct Mesh { std::uint32_t indexCount() const { return 30; } };
struct Drawable {
    struct Item {
        static constexpr std::uint32_t kNoCullingIndex = std::numeric_limits<std::uint32_t>::max();
        bool multiDrawPacketEligible = true, isIndirect = false, isCompact = false, hasSkinning = false;
        bool temporalRigidPredecessorValid = false, alphaTestedShadow = false;
        std::uint32_t temporalTransformIndex = 0, cullingIndex = 0;
        Mesh* mesh = nullptr;
        int material = 1, instanceBuf = 1, instanceOffset = 0, dynamicVbo = 0, dynamicVboOffset = 0;
        int renderMode = 0, featureFlags = 0, jointOffset = 0;
        std::uint32_t instanceCount = 1, firstInstance = 0, indexCount = 3, firstIndex = 0;
        math::mat4 groupModel{};
        math::vec4 baseColorTint{}, extraData{};
    };
};
#include "mesh_predicates.inc"
void run() {
    Mesh mesh;
    Drawable::Item a, b;
    a.mesh = b.mesh = &mesh;
    b.cullingIndex = 1;
    check(canShareOpaqueIndirectPacket(a, b), "ordinary adjacent packet failed");
    b.alphaTestedShadow = true;
    check(!canShareOpaqueIndirectPacket(a, b), "solid and mask shared indirect packet");
    b.alphaTestedShadow = false;
    a.temporalRigidPredecessorValid = b.temporalRigidPredecessorValid = true;
    a.temporalTransformIndex = 2; b.temporalTransformIndex = 3;
    check(!canShareOpaqueIndirectPacket(a, b), "different previous transforms shared packet");
    b.temporalTransformIndex = 2;
    check(canShareOpaqueIndirectPacket(a, b), "same rigid predecessor split packet");
    a.temporalTransformIndex |= MGFX_TEMPORAL_INSTANCE_INDEX_BIT;
    b.temporalTransformIndex = a.temporalTransformIndex;
    check(!canShareOpaqueIndirectPacket(a, b), "unproven instance history shared packet");
    a.temporalRigidPredecessorValid = b.temporalRigidPredecessorValid = false;
    b.temporalTransformIndex = 100;
    check(canShareOpaqueIndirectPacket(a, b), "inactive predecessor affected packet");
    b.firstInstance = 1;
    check(canShareDirectInstanceRun(a, b, true, 1), "ordinary instance run failed");
    b.alphaTestedShadow = true;
    check(!canShareDirectInstanceRun(a, b, true, 1), "solid and mask merged instance run");
    b.alphaTestedShadow = false; b.temporalRigidPredecessorValid = true;
    check(!canShareDirectInstanceRun(a, b, true, 1), "temporal instance run merged");
    b.temporalRigidPredecessorValid = false; b.firstInstance = 0; b.firstIndex = 3;
    check(canShareDirectIndexRun(a, b), "ordinary contiguous index run failed");
    b.alphaTestedShadow = true;
    check(!canShareDirectIndexRun(a, b), "solid and mask merged index run");
    b.alphaTestedShadow = false; a.temporalRigidPredecessorValid = b.temporalRigidPredecessorValid = true;
    a.temporalTransformIndex = 1; b.temporalTransformIndex = 2;
    check(!canShareDirectIndexRun(a, b), "different previous transforms merged index run");
    b.temporalTransformIndex = 1;
    check(canShareDirectIndexRun(a, b), "same rigid predecessor split index run");
    b.renderMode = 3;
    check(!canShareDirectIndexRun(a, b), "ordinary and implicit merged index run");
}
}
int main() {
    try { run(); std::printf("mesh recipe runs: %u checks passed\n", checks); }
    catch (const std::exception& e) { std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1; }
}
