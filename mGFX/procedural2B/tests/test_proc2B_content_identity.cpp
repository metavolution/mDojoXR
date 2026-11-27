#include "mgfx/procedural2B/core/ContentIdentity.h"

#include <bit>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string_view>

#ifndef EXPECTED_SCHEMA
#define EXPECTED_SCHEMA 4
#endif

using namespace mgfx;
using namespace mgfx::procedural2B;

static_assert(kContentIdentitySchema == EXPECTED_SCHEMA);

namespace {
int failures = 0;

void check(bool condition, std::string_view message) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

ContentIdentityPolicy policy() {
    return {"identity-test", 42, "generator-1", "sha256:" + std::string(64, 'a'),
            "numeric-1", {}};
}

scene::Scene makeScene(bool rich) {
    scene::Scene scene;
    scene.meshes.emplace_back();
    scene.meshes[0].vertices.resize(3);
    scene.meshes[0].vertices[1].position.x = 1.0f;
    scene.meshes[0].vertices[2].position.z = 1.0f;
    scene.meshes[0].indices = {0, 1, 2};
    scene.materials.emplace_back();
    scene.objects.emplace_back();
    auto& object = scene.objects.back();
    object.mesh = 0;
    object.material = 0;
    if (rich) {
        object.instanceAttributes.resize(2);
        object.instanceAttributes[1].model[3][0] = 2.0f;
    } else {
        object.instanceTransforms.resize(2, math::mat4(1.0f));
        object.instanceTransforms[1][3][0] = 2.0f;
    }
    return scene;
}

ContentIdentityResult identity(const scene::Scene& scene, const ContentIdentityPolicy& p) {
    return computeContentIdentity(scene, {}, ResolvedProc2BBudget{}, p);
}

void flagRoundTrip(bool rich, const ContentIdentityPolicy& p) {
    auto scene = makeScene(rich);
    const auto before = identity(scene, p);
    const auto repeat = identity(scene, p);
    check(before.valid && before.cacheable && before.sha256.size() == 64,
          "qualified manifest must produce a valid cacheable digest");
    check(repeat.valid && repeat.sha256 == before.sha256, "identity must be stable");
    scene.objects[0].preserveIndividualReplay = true;
    const auto changed = identity(scene, p);
    check(changed.valid && changed.cacheable && changed.sha256 != before.sha256,
          rich ? "rich replay flag must change digest" : "legacy replay flag must change digest");
    scene.objects[0].preserveIndividualReplay = false;
    const auto restored = identity(scene, p);
    check(restored.valid && restored.sha256 == before.sha256,
          "clearing replay flag must restore digest");
}
} // namespace

int main(int argc, char** argv) {
    const auto p = policy();
    if (argc == 2 && std::string_view(argv[1]) == "--digest-only") {
        const auto result = identity(makeScene(false), p);
        if (!result.valid || !result.cacheable) return 1;
        std::cout << result.sha256 << '\n';
        return 0;
    }

    flagRoundTrip(false, p);
    flagRoundTrip(true, p);
    auto rich = makeScene(true);
    const auto baseline = identity(rich, p);
    auto& object = rich.objects[0];
    auto invalid = math::mat4(1.0f);
    invalid[0][0] = std::numeric_limits<float>::quiet_NaN();
    object.instanceTransforms = {invalid};
    object.instanceTints.assign(3, math::vec4(std::numeric_limits<float>::infinity()));
    object.instancePbrOverrides.assign(4, math::vec4(std::numeric_limits<float>::infinity()));
    const auto shadowed = identity(rich, p);
    check(shadowed.valid && shadowed.sha256 == baseline.sha256,
          "malformed shadowed legacy arrays must be ignored");
    object.instanceAttributes[1].model[3][0] = 3.0f;
    const auto moved = identity(rich, p);
    check(moved.valid && moved.sha256 != baseline.sha256, "rich model mutation must change digest");

    object.instanceAttributes[0].pbrOverride.z = std::bit_cast<float>(std::uint32_t{0x7fc00001});
    const auto nanBitsA = identity(rich, p);
    object.instanceAttributes[0].pbrOverride.z = std::bit_cast<float>(std::uint32_t{0x7fc00002});
    const auto nanBitsB = identity(rich, p);
    check(nanBitsA.valid && nanBitsB.valid && nanBitsA.sha256 != nanBitsB.sha256,
          "opaque NaN-like PBR z bits must be accepted and distinguished");

    auto unqualified = p;
    unqualified.buildFingerprint = "local-build";
    const auto diagnostic = identity(rich, unqualified);
    check(diagnostic.valid && !diagnostic.cacheable && diagnostic.sha256.size() == 64,
          "unqualified manifest must remain valid but noncacheable");
    if (failures) return 1;
    std::cout << "content identity contract: OK\n";
    return 0;
}
