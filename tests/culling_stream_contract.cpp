#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <tuple>
#include <vector>

#include "mgfx/DrawFeatures.h"
#include "mgfx/FrameDrawIndex.h"
#include "mgfx/pbr/CullUniformPacker.h"
#include "render/DojoEnvironment.h"
#include "render/Room01sContent.h"

namespace {

using Item = mgfx::DrawQueue::Item;

Item boundedItem(mgfx::MaterialHandle material = 0) {
    Item item{};
    item.material = material;
    item.bounds.radius = 1.0f;
    return item;
}

bool require(bool condition, const char* message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}

bool checkPathTravelEncoding() {
    using namespace mgfx;
    using namespace mgfx::pbr;
    bool ok = true;
    DrawFeatures features{};
    features.pathTravel = PathTravelParams{};
    auto encoded = encodeDrawFeatures(features, DrawVertexLayout::Full, false);
    ok &= require(encoded.flags == kFeatureFlagPathTravel && encoded.extraData.x == 0.0f &&
                      encoded.extraData.y == 0.0f && encoded.extraData.z == 0.1f &&
                      encoded.extraData.w == 0.0f,
                  "zero-amplitude closed path must retain its vertex interpretation and payload");

    features.pathTravel = PathTravelParams{std::nextafter(1.0f, 0.0f), 0.5f, 0.5f, false};
    features.emissiveScale = 2.0f;
    encoded = encodeDrawFeatures(features, DrawVertexLayout::Full, false);
    ok &= require(encoded.flags == (kFeatureFlagPathTravel | kFeatureFlagPathTravelOpen |
                                    kFeatureFlagEmissiveScale) &&
                      encoded.extraData.x == features.pathTravel->wavePhase &&
                      encoded.extraData.y == 0.5f && encoded.extraData.z == 0.25f &&
                      encoded.extraData.w == 2.0f,
                  "open path must pack its bounded crest and preserve emissive scale");
    features.pathTravel = PathTravelParams{0.0f, 0.0f, 0.05f, true};
    encoded = encodeDrawFeatures(features, DrawVertexLayout::Full, false);
    ok &= require(encoded.extraData.z == 0.025f &&
                      (encoded.flags & kFeatureFlagPathTravelOpen) == 0u,
                  "minimum window and closed-loop flag must encode correctly");

    const auto rejects = [](const DrawFeatures& candidate, DrawVertexLayout layout, bool skinning) {
        try {
            (void)encodeDrawFeatures(candidate, layout, skinning);
        } catch (const std::invalid_argument&) {
            return true;
        }
        return false;
    };
    DrawFeatures candidate{};
    candidate.pathTravel = PathTravelParams{};
    ok &= require(rejects(candidate, DrawVertexLayout::Compact, false) &&
                      rejects(candidate, DrawVertexLayout::Full, true),
                  "path travel must reject compact and skinned draws");
    candidate.deformation = ReliefDisplacementParams{};
    ok &= require(rejects(candidate, DrawVertexLayout::Full, false),
                  "path travel must reject relief payload conflicts");
    candidate.deformation = CompactKineticParams{};
    ok &= require(rejects(candidate, DrawVertexLayout::Full, false),
                  "path travel must reject kinetic payload conflicts");
    candidate.deformation = std::monostate{};
    candidate.arcLengthPulse = ArcLengthPulseParams{};
    ok &= require(rejects(candidate, DrawVertexLayout::Full, false),
                  "path travel must reject even an inactive Gaussian pulse");
    candidate.arcLengthPulse.reset();

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    for (const float value : {nan, inf, -inf, -0.001f, 1.0f}) {
        candidate.pathTravel = PathTravelParams{value, 0.0f, 0.2f, true};
        ok &= require(rejects(candidate, DrawVertexLayout::Full, false),
                      "path phase must reject nonfinite or out-of-range values");
    }
    for (const float value : {nan, inf, -inf, -0.001f, std::nextafter(0.5f, 1.0f)}) {
        candidate.pathTravel = PathTravelParams{0.0f, value, 0.2f, true};
        ok &= require(rejects(candidate, DrawVertexLayout::Full, false),
                      "path amplitude must reject nonfinite or out-of-range values");
    }
    for (const float value : {nan, inf, -inf, std::nextafter(0.05f, 0.0f),
                              std::nextafter(0.5f, 1.0f)}) {
        candidate.pathTravel = PathTravelParams{0.0f, 0.0f, value, true};
        ok &= require(rejects(candidate, DrawVertexLayout::Full, false),
                      "path window must reject nonfinite or out-of-range values");
    }
    return ok;
}

bool checkFrustumPlaneNormalization() {
    using namespace mgfx::pbr;
    using mgfx::math::BoundingSphere;
    using mgfx::math::mat4;
    using mgfx::math::vec3;
    using mgfx::math::vec4;

    // The Vulkan near plane is row 2; use it to isolate each extraction case.
    mat4 large(0.0f);
    large[0][2] = 1.0e20f;
    large[1][2] = 2.0e20f;
    large[2][2] = -2.0e20f;
    large[3][2] = -3.0e20f;
    const vec4 raw = glm::row(large, 2);
    const vec3 normal(raw);
    bool ok = require(isVec4Finite(raw) && !std::isfinite(glm::dot(normal, normal)),
                      "large-plane fixture must overflow the float squared length");
    vec4 planes[kNumFrustumClipPlanes];
    extractFrustumClipPlanes(large, planes);
    const double length = std::sqrt(static_cast<double>(raw.x) * raw.x +
                                    static_cast<double>(raw.y) * raw.y +
                                    static_cast<double>(raw.z) * raw.z);
    for (int component = 0; component < 4; ++component) {
        const double expected = static_cast<double>(raw[component]) / length;
        ok &= require(std::isfinite(planes[4][component]) &&
                          std::abs(static_cast<double>(planes[4][component]) - expected) < 1.0e-6,
                      "large plane must match a finite double-precision normalization");
    }
    vec4 visibilityPlanes[kNumFrustumClipPlanes];
    for (auto& plane : visibilityPlanes) plane = vec4(0, 0, 0, 1);
    visibilityPlanes[4] = planes[4];
    ok &= require(classifySphereFrustum(BoundingSphere{vec3(0), 1.1f}, visibilityPlanes) ==
                      FrustumCullResult::Intersecting,
                  "normalized large plane must retain an intersecting sphere");

    CullingPushConstantInput input{};
    input.precomputedClipPlanes = planes;
    const auto packed = packCullingPushConstants(input);
    ok &= require(packed.clipPlanes[4] == planes[4],
                  "packed precomputed plane must preserve the normalized coefficients");
    input.precomputedClipPlanes = nullptr;
    input.proj = large;
    const auto packedFromMatrix = packCullingPushConstants(input);
    ok &= require(packedFromMatrix.clipPlanes[4] == planes[4],
                  "matrix-based packing must extract the same normalized plane");

    mat4 offsetOverflow(0.0f);
    offsetOverflow[0][2] = 0.01f;
    offsetOverflow[3][2] = -std::numeric_limits<float>::max();
    const vec4 offsetRaw = glm::row(offsetOverflow, 2);
    const float offsetLenSq = glm::dot(vec3(offsetRaw), vec3(offsetRaw));
    ok &= require(isVec4Finite(offsetRaw) && std::isfinite(offsetLenSq) &&
                      offsetLenSq > mgfx::math::kEpsilonNormalize &&
                      !std::isfinite(offsetRaw.w / std::sqrt(offsetLenSq)),
                  "offset fixture must overflow only during normalization");
    extractFrustumClipPlanes(offsetOverflow, planes);
    ok &= require(planes[4] == vec4(0, 0, 0, 1),
                  "unrepresentable normalized offset must use the permissive plane");
    input.precomputedClipPlanes = planes;
    const auto packedFallback = packCullingPushConstants(input);
    ok &= require(packedFallback.clipPlanes[4] == planes[4],
                  "packed precomputed plane must preserve the permissive fallback");

    extractFrustumClipPlanes(mat4(1.0f), planes);
    ok &= require(planes[0] == vec4(1, 0, 0, 1) &&
                      planes[4] == vec4(0, 0, 1, 0),
                  "ordinary identity projection planes must remain unchanged");
    mat4 degenerate(0.0f);
    degenerate[3][2] = -2.0f;
    extractFrustumClipPlanes(degenerate, planes);
    ok &= require(planes[4] == vec4(0, 0, 0, -2),
                  "zero-normal plane must preserve its offset and sign");
    return ok;
}

bool checkFrustumTangentVisibility() {
    using namespace mgfx::pbr;
    using mgfx::math::BoundingSphere;
    using mgfx::math::vec3;
    using mgfx::math::vec4;
    const BoundingSphere sphere{vec3(0.0f), 1.0f};
    const float offsets[] = {std::nextafter(-1.0f, 0.0f), -1.0f,
                             std::nextafter(-1.0f, -2.0f)};
    bool ok = true;
    for (int plane = 0; plane < 6; ++plane) {
        for (int sample = 0; sample < 3; ++sample) {
            vec4 planes[kNumFrustumClipPlanes];
            for (auto& p : planes) p = vec4(0.0f, 0.0f, 0.0f, 4.0f);
            vec3 normal(0.0f);
            normal[plane / 2] = plane % 2 ? -1.0f : 1.0f;
            planes[plane] = vec4(normal, offsets[sample]);
            const bool visible = sample != 2;
            const auto expected = visible ? FrustumCullResult::Intersecting
                                          : FrustumCullResult::Outside;
            const BucketBoundsSummary bucket{sphere, true, true};
            ok &= require(classifySphereFrustum(sphere, planes) == expected &&
                          testSphereAgainstFrustumPlanes(sphere, planes) == visible &&
                          classifyBucketFrustum(bucket, planes) == expected &&
                          isSphereWithinFrustum(sphere, true, false, false, planes) == visible &&
                          isShadowCasterWithinFrustum(sphere, true, false, false, planes) == visible,
                          "plane tangency or adjacent float differs across culling paths");
            if (!visible) {
                const BucketBoundsSummary unavailable{sphere, false, true};
                ok &= require(classifyBucketFrustum(unavailable, planes) == FrustumCullResult::Intersecting &&
                              classifyBucketFrustum(bucket, nullptr) == FrustumCullResult::Intersecting &&
                              isSphereWithinFrustum(sphere, false, false, false, planes) &&
                              isShadowCasterWithinFrustum(sphere, true, false, true, planes) &&
                              isShadowCasterWithinFrustum(sphere, true, false, false, nullptr),
                              "unavailable culling facts must retain fail-open behavior");
            }
        }
    }
    return ok;
}

bool checkInvalidSphereFailsOpen() {
    using namespace mgfx::pbr;
    using mgfx::math::BoundingSphere;
    using mgfx::math::vec3;
    using mgfx::math::vec4;
    vec4 planes[kNumFrustumClipPlanes];
    for (auto& plane : planes) plane = vec4(0, 0, 0, 4);
    // A fabricated origin is outside this plane, exposing accidental
    // substitution of a malformed center with zero.
    planes[0] = vec4(1, 0, 0, -10);
    bool ok = true;
    ok &= require(classifySphereFrustum({vec3(0), 1}, planes) == FrustumCullResult::Outside,
                  "fixture must reject a genuine outside sphere");
    for (float bad : {std::numeric_limits<float>::quiet_NaN(),
                      std::numeric_limits<float>::infinity(),
                      -std::numeric_limits<float>::infinity()}) {
        for (int axis = 0; axis < 3; ++axis) {
            BoundingSphere sphere{vec3(12, 0, 0), 1};
            sphere.center[axis] = bad;
            const BucketBoundsSummary bucket{sphere, true, true};
            ok &= require(classifySphereFrustum(sphere, planes) == FrustumCullResult::Intersecting &&
                          testSphereAgainstFrustumPlanes(sphere, planes) &&
                          classifyBucketFrustum(bucket, planes) == FrustumCullResult::Intersecting &&
                          isSphereWithinFrustum(sphere, true, false, false, planes) &&
                          isShadowCasterWithinFrustum(sphere, true, false, false, planes),
                          "invalid center must retain direct and shadow visibility");
        }
        const BoundingSphere badRadius{vec3(0), bad};
        ok &= require(classifySphereFrustum(badRadius, planes) == FrustumCullResult::Intersecting &&
                      testSphereAgainstFrustumPlanes(badRadius, planes),
                      "non-finite radius must not become an outside point");
    }
    const BoundingSphere negativeRadius{vec3(0), -1};
    ok &= require(classifySphereFrustum(negativeRadius, planes) == FrustumCullResult::Intersecting &&
                  testSphereAgainstFrustumPlanes(negativeRadius, planes),
                  "negative radius must not become an outside point");
    return ok;
}

bool checkFrustumDistanceOverflowFailsOpen() {
    using namespace mgfx::pbr;
    using mgfx::math::BoundingSphere;
    using mgfx::math::vec3;
    using mgfx::math::vec4;
    const float unit = 1.0f / std::sqrt(3.0f);
    const BoundingSphere sphere{vec3(3.0e38f), 2.5e38f};
    vec4 planes[kNumFrustumClipPlanes];
    for (auto& plane : planes) plane = vec4(0, 0, 0, 1);
    planes[0] = vec4(-unit, -unit, unit, 0);
    const float distance = glm::dot(vec3(planes[0]), sphere.center);
    const double reference = static_cast<double>(planes[0].x) * sphere.center.x +
                             static_cast<double>(planes[0].y) * sphere.center.y +
                             static_cast<double>(planes[0].z) * sphere.center.z;
    bool ok = require(std::isinf(distance) && distance < 0 &&
                          reference > -static_cast<double>(sphere.radius),
                      "fixture must overflow float distance for an intersecting sphere");
    const BucketBoundsSummary bucket{sphere, true, true};
    ok &= require(classifySphereFrustum(sphere, planes) == FrustumCullResult::Intersecting &&
                      classifyBucketFrustum(bucket, planes) == FrustumCullResult::Intersecting &&
                      isSphereWithinFrustum(sphere, true, false, false, planes) &&
                      isShadowCasterWithinFrustum(sphere, true, false, false, planes),
                  "non-finite plane distance must not hide or fast-accept a sphere");
    for (auto& plane : planes) plane = vec4(0, 0, 0, std::numeric_limits<float>::max());
    planes[0] = vec4(unit, unit, -unit, 0);
    ok &= require(std::isinf(glm::dot(vec3(planes[0]), sphere.center)) &&
                      classifySphereFrustum(sphere, planes) == FrustumCullResult::Intersecting &&
                      classifyBucketFrustum(bucket, planes) == FrustumCullResult::Intersecting,
                  "positive overflow must not fast-accept an uncertain bucket");
    // A different, finite plane can still establish that the sphere is outside.
    planes[1] = vec4(0, 0, 0, -3.0e38f);
    ok &= require(classifySphereFrustum(sphere, planes) == FrustumCullResult::Outside,
                  "uncertain distance must not suppress later finite rejection");
    return ok;
}

bool matches(std::span<const std::uint32_t> actual,
             std::initializer_list<std::uint32_t> expected) {
    return std::equal(actual.begin(), actual.end(), expected.begin(), expected.end());
}

bool checkMixedItemsReceiveOnlyGenericIndices() {
    Item firstOpaque = boundedItem();
    firstOpaque.cullingIndex = 77;

    Item translucent = boundedItem();
    translucent.translucent = true;
    translucent.cullingIndex = 78;

    Item externalIndirect = boundedItem();
    externalIndirect.isIndirect = true;
    externalIndirect.cullingIndex = 79;

    Item externalDirect = boundedItem();
    externalDirect.cullingEligible = false;
    externalDirect.cullingIndex = 80;

    Item secondOpaque = boundedItem();
    secondOpaque.cullingIndex = 81;

    Item skinned = boundedItem();
    skinned.hasSkinning = true;
    skinned.cullingIndex = 82;
    Item unavailable{};
    unavailable.cullingIndex = 83;

    std::vector<Item> items{firstOpaque, translucent, externalIndirect, externalDirect,
                            secondOpaque, skinned, unavailable};
    const std::uint32_t count = mgfx::DrawQueue::assignGenericCullingIndices(items);

    return count == 2
        && items[0].cullingIndex == 0
        && items[1].cullingIndex == Item::kNoCullingIndex
        && items[2].cullingIndex == Item::kNoCullingIndex
        && items[3].cullingIndex == Item::kNoCullingIndex
        && items[4].cullingIndex == 1
        && items[5].cullingIndex == Item::kNoCullingIndex
        && items[6].cullingIndex == Item::kNoCullingIndex
        && items[5].worldBoundsValid
        && !items[6].worldBoundsValid
        && mgfx::DrawQueue::usesGenericCulling(items[0])
        && !mgfx::DrawQueue::usesGenericCulling(items[1])
        && !mgfx::DrawQueue::usesGenericCulling(items[2])
        && !mgfx::DrawQueue::usesGenericCulling(items[3])
        && !mgfx::DrawQueue::usesGenericCulling(items[5])
        && !mgfx::DrawQueue::usesGenericCulling(items[6]);
}

bool checkNoEligibleItemsResetToSentinel() {
    Item translucent = boundedItem();
    translucent.translucent = true;
    translucent.cullingIndex = 1;

    Item externalIndirect = boundedItem();
    externalIndirect.isIndirect = true;
    externalIndirect.cullingIndex = 2;

    std::vector<Item> items{translucent, externalIndirect};
    return mgfx::DrawQueue::assignGenericCullingIndices(items) == 0
        && items[0].cullingIndex == Item::kNoCullingIndex
        && items[1].cullingIndex == Item::kNoCullingIndex;
}

bool checkRepeatedAssignmentRecomputesValidity() {
    std::vector<Item> items{boundedItem(), boundedItem()};
    items[1].cullingEligible = false;
    const auto assign = [&] { return mgfx::DrawQueue::assignGenericCullingIndices(items); };
    bool ok = require(assign() == 1 && items[0].cullingIndex == 0,
                      "finite opaque item did not receive its initial index");

    items[0].bounds.radius = 0.0f;
    ok &= require(assign() == 0 && !items[0].worldBoundsValid &&
                      items[0].cullingIndex == Item::kNoCullingIndex &&
                      items[0].worldBounds.radius == 0.0f && items[0].cullingEligible,
                  "invalidated bound retained an index or erased authored eligibility");
    items[0].bounds.radius = 1.0f;
    items[0].hasSkinning = true;
    ok &= require(assign() == 0 && items[0].worldBoundsValid &&
                      items[0].cullingIndex == Item::kNoCullingIndex,
                  "valid static bound admitted a skinned item");
    items[0].hasSkinning = false;
    items[0].groupModel[3][0] = 3.0f;
    ok &= require(assign() == 1 && items[0].cullingIndex == 0 &&
                      items[0].worldBoundsValid && items[0].worldBounds.center.x == 3.0f &&
                      !items[1].cullingEligible &&
                      items[1].cullingIndex == Item::kNoCullingIndex,
                  "recovery failed to recompute placement or preserve explicit opt-out");
    return ok;
}

bool checkUnavailableBoundsRemainDirect() {
    std::vector<Item> items(7, boundedItem());
    items[0].bounds.radius = 0.0f;
    items[1].bounds.radius = -1.0f;
    items[2].bounds.radius = std::numeric_limits<float>::infinity();
    items[3].bounds.radius = std::numeric_limits<float>::quiet_NaN();
    items[4].bounds.center.x = std::numeric_limits<float>::quiet_NaN();
    items[5].groupModel[0][0] = std::numeric_limits<float>::infinity();
    items[6].groupModel[0][3] = 1.0f; // Projective placement is not an affine bound.
    // Seed stale computed facts: classification must derive fresh validity.
    for (auto& item : items) {
        item.worldBoundsValid = true;
        item.worldBounds.radius = 2.0f;
        item.cullingIndex = 77;
    }
    mgfx::FrameDrawIndex index(7, 7);
    index.rebuild(items, 7);
    bool ok = require(index.genericCullingIndices().empty() &&
                          index.opaqueIndices(mgfx::OpaqueDrawPhase::Late,
                              mgfx::FrameDrawIndex::OpaqueBucket::CoreSingleFull).empty() &&
                          index.opaqueIndices(mgfx::OpaqueDrawPhase::Early,
                              mgfx::FrameDrawIndex::OpaqueBucket::CoreSingleFull).size() == items.size(),
                      "unavailable bounds lost direct coverage or entered generic/Late playback");
    ok &= require(mgfx::DrawQueue::assignGenericCullingIndices(items) == 0,
                  "standalone assignment admitted unavailable bounds");
    for (const auto& item : items) {
        ok &= require(!item.worldBoundsValid && item.worldBounds.radius == 0.0f &&
                          item.cullingIndex == Item::kNoCullingIndex && item.cullingEligible,
                      "unavailable bound retained stale computed state or changed authored policy");
    }
    return ok;
}

bool checkFrameClassificationAndCapacity() {
    std::vector<Item> items{boundedItem(2), boundedItem(1), boundedItem(3),
                            boundedItem(7), boundedItem(1), boundedItem(1)};
    items[1].hasSkinning = true;
    items[2].bounds.radius = 0.0f;
    items[3].translucent = true;
    items[4].cullingEligible = false;
    auto standalone = items;
    bool ok = require(mgfx::DrawQueue::assignGenericCullingIndices(standalone) == 2,
                      "mixed standalone assignment count");
    mgfx::FrameDrawIndex index(6, 6);
    index.rebuild(items, 6);
    constexpr auto bucket = mgfx::FrameDrawIndex::OpaqueBucket::CoreSingleFull;
    ok &= require(matches(index.genericCullingIndices(), {5, 0}) &&
                      matches(index.opaqueIndices(mgfx::OpaqueDrawPhase::Late, bucket), {5, 0}),
                  "generic/Late indices lost state-sorted contiguous membership");
    for (std::uint32_t i = 0; i < items.size(); ++i) {
        const auto early = index.opaqueIndices(mgfx::OpaqueDrawPhase::Early, bucket);
        ok &= require(std::count(early.begin(), early.end(), i) == (i == 3 ? 0 : 1),
                      "opaque item lost or duplicated in Early classification");
        ok &= require((items[i].cullingIndex != Item::kNoCullingIndex) ==
                          (standalone[i].cullingIndex != Item::kNoCullingIndex),
                      "standalone and frame classification disagree on membership");
    }
    ok &= require(items[5].cullingIndex == 0 && items[0].cullingIndex == 1 &&
                      matches(index.translucentIndices(), {3}) &&
                      index.shadowIndices(mgfx::FrameDrawIndex::ShadowBucket::FullSingleOpaque).size() == 5,
                  "classification changed generic order or shadow/translucent membership");

    index.rebuild(items, 1);
    ok &= require(matches(index.genericCullingIndices(), {5}) &&
                      matches(index.opaqueIndices(mgfx::OpaqueDrawPhase::Late, bucket), {5}) &&
                      items[0].cullingIndex == Item::kNoCullingIndex &&
                      index.cullingAdmission().directFallbackDraws == 1,
                  "capacity-limited classification lost conservative direct fallback");
    index.rebuild(items, 0);
    ok &= require(index.genericCullingIndices().empty() &&
                      index.opaqueIndices(mgfx::OpaqueDrawPhase::Late, bucket).empty() &&
                      index.opaqueIndices(mgfx::OpaqueDrawPhase::Early, bucket).size() == 5 &&
                      matches(index.translucentIndices(), {3}) &&
                      index.shadowIndices(mgfx::FrameDrawIndex::ShadowBucket::FullSingleOpaque).size() == 5 &&
                      index.cullingAdmission().directFallbackDraws == 2,
                  "capacity-zero frame lost direct/shadow/translucent coverage");
    for (const auto& item : items)
        ok &= require(item.cullingIndex == Item::kNoCullingIndex,
                      "capacity-zero frame retained a stale generic index");

    items[0].bounds.radius = 0.0f;
    items[5].hasSkinning = true;
    index.rebuild(items, 6);
    ok &= require(index.genericCullingIndices().empty() &&
                      index.opaqueIndices(mgfx::OpaqueDrawPhase::Late, bucket).empty() &&
                      !items[0].worldBoundsValid && items[0].cullingEligible &&
                      !items[4].cullingEligible,
                  "rebuilt invalid/skinned items retained stale classification");
    items[0].bounds.radius = 1.0f;
    items[5].hasSkinning = false;
    index.rebuild(items, 6);
    ok &= require(matches(index.genericCullingIndices(), {5, 0}),
                  "recovered bounds/skinning failed to restore generic membership");
    return ok;
}

// Independent always-sort oracle for the fields varied by this fixture. Mesh,
// buffers, render mode and feature flags are equal, so pointer ordering and
// unrelated material families cannot obscure the ordering under test.
bool checkStateSortEquivalence() {
    using Index = mgfx::FrameDrawIndex;
    using Opaque = Index::OpaqueBucket;
    using Shadow = Index::ShadowBucket;
    std::vector<Item> input;
    for (unsigned i = 0; i < 6; ++i) {
        Item item = boundedItem(i / 2);
        item.instanceOffset = (i % 3) * 16;
        item.dynamicVboOffset = (i % 2) * 8;
        item.alphaTestedShadow = i % 2 != 0;
        item.hasSkinning = i == 4;
        input.push_back(item);
    }
    // Two opaque items have identical state, exercising the index tie-break.
    input[2] = input[0];
    std::vector<unsigned> permutation(input.size());
    std::iota(permutation.begin(), permutation.end(), 0u);
    Index index(6, 6);
    bool ok = true;
    do {
        std::vector<Item> items;
        for (unsigned i : permutation) items.push_back(input[i]);
        std::vector<std::uint32_t> opaque(items.size());
        std::iota(opaque.begin(), opaque.end(), 0u);
        const auto opaqueKey = [&](std::uint32_t i) {
            const auto& item = items[i];
            return std::tuple{item.material, item.instanceOffset, item.dynamicVboOffset,
                              item.hasSkinning, item.jointOffset, i};
        };
        std::sort(opaque.begin(), opaque.end(),
                  [&](auto a, auto b) { return opaqueKey(a) < opaqueKey(b); });
        std::vector<std::uint32_t> shadowOpaque, shadowAlpha;
        for (std::uint32_t i = 0; i < items.size(); ++i)
            (items[i].alphaTestedShadow ? shadowAlpha : shadowOpaque).push_back(i);
        const auto sortShadow = [&](auto& bucket, bool alpha) {
            const auto key = [&](std::uint32_t i) {
                const auto& item = items[i];
                return std::tuple{alpha ? item.material : 0u, item.instanceOffset,
                                  item.dynamicVboOffset, item.hasSkinning, i};
            };
            std::sort(bucket.begin(), bucket.end(),
                      [&](auto a, auto b) { return key(a) < key(b); });
        };
        sortShadow(shadowOpaque, false);
        sortShadow(shadowAlpha, true);

        // Repeat rebuilds with changing capacity to detect stale indices.
        for (std::uint32_t capacity : {6u, 0u, 2u, 6u}) {
            index.rebuild(items, capacity);
            const auto equal = [](auto actual, const auto& expected) {
                return std::equal(actual.begin(), actual.end(), expected.begin(), expected.end());
            };
            std::vector<std::uint32_t> admitted;
            std::uint32_t eligible = 0;
            for (auto i : opaque) {
                if (items[i].hasSkinning) {
                    ok &= items[i].cullingIndex == Item::kNoCullingIndex;
                    continue;
                }
                ++eligible;
                if (admitted.size() < capacity) {
                    ok &= items[i].cullingIndex == admitted.size();
                    admitted.push_back(i);
                } else {
                    ok &= items[i].cullingIndex == Item::kNoCullingIndex;
                }
            }
            const auto admission = index.cullingAdmission();
            ok &= equal(index.opaqueIndices(mgfx::OpaqueDrawPhase::Early, Opaque::CoreSingleFull), opaque)
                && equal(index.shadowIndices(Shadow::FullSingleOpaque), shadowOpaque)
                && equal(index.shadowIndices(Shadow::FullSingleAlphaTested), shadowAlpha)
                && equal(index.genericCullingIndices(), admitted)
                && equal(index.opaqueIndices(mgfx::OpaqueDrawPhase::Late, Opaque::CoreSingleFull), admitted)
                && admission.admittedIndirectDraws == admitted.size()
                && admission.directFallbackDraws == eligible - admitted.size();
            if (!ok) return require(false, "state sort or culling admission differs from reference");
        }
    } while (std::next_permutation(permutation.begin(), permutation.end()));

    std::vector<Item> singleton{boundedItem()};
    index.rebuild(singleton, 1);
    ok &= matches(index.opaqueIndices(mgfx::OpaqueDrawPhase::Early, Opaque::CoreSingleFull), {0})
        && matches(index.shadowIndices(Shadow::FullSingleOpaque), {0});
    index.rebuild({}, 0);
    return require(ok && !index.hasOpaque() && !index.hasShadowCasters(),
                   "singleton/empty rebuild retained incorrect buckets");
}

bool checkEmptyStream() {
    std::vector<Item> items;
    mgfx::FrameDrawIndex index(1, 1);
    index.rebuild(items, 1);
    return mgfx::DrawQueue::assignGenericCullingIndices(items) == 0 &&
           !index.hasOpaque() && !index.hasGenericCulling() &&
           !index.hasTranslucent() && !index.hasShadowCasters();
}

bool checkGuideRejectionState() {
    using Index = mgfx::FrameDrawIndex;
    using Opaque = Index::OpaqueBucket;
    using Shadow = Index::ShadowBucket;
    Item translucent = boundedItem();
    translucent.translucent = true;
    Item guide = boundedItem();
    guide.executionClass = mgfx::MaterialExecutionClass::OpaqueUnlitGuide;

    Index disabled(3, 3, false);
    std::vector<Item> attempted{boundedItem(), translucent, guide};
    bool rejected = false;
    try {
        disabled.rebuild(attempted, 3);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    bool ok = require(rejected, "disabled guide must reject after the valid prefix");
    for (auto bucket : Index::opaqueBucketOrder()) {
        ok &= require(disabled.opaqueIndices(mgfx::OpaqueDrawPhase::Early, bucket).empty() &&
                          disabled.opaqueIndices(mgfx::OpaqueDrawPhase::Late, bucket).empty(),
                      "rejected frame exposed an opaque bucket");
    }
    for (auto bucket : Index::shadowBucketOrder()) {
        ok &= require(disabled.shadowIndices(bucket).empty(),
                      "rejected frame exposed a shadow bucket");
    }
    const auto cleared = disabled.cullingAdmission();
    ok &= require(disabled.translucentIndices().empty() &&
                      disabled.referencesItems({}) && !disabled.referencesItems(attempted) &&
                      disabled.genericCullingIndices().empty() &&
                      cleared.capacity == 0 && cleared.admittedIndirectDraws == 0 &&
                      cleared.directFallbackDraws == 0,
                  "rejected frame retained translucent or culling state");

    // The failed attempt may mutate its items; rebuild with fresh records.
    std::vector<Item> valid{boundedItem(), translucent};
    disabled.rebuild(valid, 3);
    const auto validCopy = valid;
    ok &= require(disabled.referencesItems(valid) && !disabled.referencesItems(validCopy) &&
                      matches(disabled.opaqueIndices(mgfx::OpaqueDrawPhase::Early,
                                                  Opaque::CoreSingleFull), {0}) &&
                      matches(disabled.shadowIndices(Shadow::FullSingleOpaque), {0}) &&
                      matches(disabled.translucentIndices(), {1}) &&
                      matches(disabled.genericCullingIndices(), {0}) &&
                      disabled.cullingAdmission().admittedIndirectDraws == 1,
                  "valid rebuild did not recover after guide rejection");

    Index enabled(3, 3, true);
    std::vector<Item> previous{boundedItem(), translucent};
    enabled.rebuild(previous, 2);
    Item invalidGuide = guide;
    invalidGuide.translucent = true;
    std::vector<Item> invalid{boundedItem(), invalidGuide};
    rejected = false;
    try {
        enabled.rebuild(invalid, 2);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    const auto retained = enabled.cullingAdmission();
    ok &= require(rejected && enabled.referencesItems(previous) && !enabled.referencesItems(invalid) &&
                      matches(enabled.opaqueIndices(mgfx::OpaqueDrawPhase::Early,
                                                    Opaque::CoreSingleFull), {0}) &&
                      matches(enabled.opaqueIndices(mgfx::OpaqueDrawPhase::Late,
                                                    Opaque::CoreSingleFull), {0}) &&
                      matches(enabled.shadowIndices(Shadow::FullSingleOpaque), {0}) &&
                      matches(enabled.translucentIndices(), {1}) &&
                      matches(enabled.genericCullingIndices(), {0}) &&
                      retained.capacity == 2 && retained.admittedIndirectDraws == 1 &&
                      retained.directFallbackDraws == 0,
                  "enabled guide preflight must retain the completed index");
    return ok;
}

bool checkAnalyticFloorPulseAdmission() {
    bool ok = true;
    ok &= require(mdojo::usesRoom01s3AnalyticFloor(true, mdojo::Room01sContent::Lean) &&
                      mdojo::usesRoom01s3AnalyticFloor(true, mdojo::Room01sContent::Lean8) &&
                      !mdojo::usesRoom01s3AnalyticFloor(false, mdojo::Room01sContent::Lean) &&
                      !mdojo::usesRoom01s3AnalyticFloor(true, mdojo::Room01sContent::Reference),
                  "floor construction and draw selection must agree on the analytic variant");
    // The prior generic fused-deck pulse is not representable by the guide
    // pipeline's inline material payload. Keep the fixture non-neutral so it
    // demonstrates the original rejection, rather than passing by coincidence.
    mgfx::DrawFeatures priorFeatures{};
    priorFeatures.emissiveScale = mdojo::computeDojoEnvironmentPulse(1.0f, true).glowPulse;
    Item incompatible = boundedItem();
    incompatible.executionClass = mgfx::MaterialExecutionClass::OpaqueUnlitGuide;
    incompatible.featureFlags = mgfx::encodeDrawFeatures(
        priorFeatures, mgfx::DrawVertexLayout::Full, false).flags;
    ok &= require(!mgfx::DrawQueue::analyticGuideDrawSupported(incompatible),
                  "fixture must reproduce the unsupported generic glow pulse");
    for (bool animated : {false, true}) {
        for (bool glow : {false, true}) {
            const bool analytic = mdojo::usesRoom01s3AnalyticFloor(true, mdojo::Room01sContent::Lean);
            const auto floor = mdojo::computeDojoFloorPulse(
                1.0f, animated, glow, true, false, analytic, false);
            mgfx::DrawFeatures features{};
            features.emissiveScale = floor.deckEmissiveScale;
            const auto encoded = mgfx::encodeDrawFeatures(features, mgfx::DrawVertexLayout::Full, false);
            Item guide = boundedItem();
            guide.executionClass = mgfx::MaterialExecutionClass::OpaqueUnlitGuide;
            guide.featureFlags = encoded.flags;
            guide.extraData = encoded.extraData;
            guide.baseColorTint = floor.deckTint;
            std::vector<Item> items{guide};
            mgfx::FrameDrawIndex index(1, 1, true);
            try {
                index.rebuild(items, 1);
                ok &= require(features.emissiveScale == 1.0f &&
                                  glm::vec3(floor.deckTint) == glm::vec3(1.0f) &&
                                  ((floor.deckTint.w != 1.0f) == (animated && glow)) &&
                                  floor.deckTint.w >= 0.95f && floor.deckTint.w <= 1.05f &&
                                  items[0].baseColorTint == floor.deckTint &&
                                  index.opaqueIndices(mgfx::OpaqueDrawPhase::Early,
                                      mgfx::FrameDrawIndex::OpaqueBucket::GuideSingleFull).size() == 1,
                              "analytic floor must remain eligible for its guide pipeline");
            } catch (const std::invalid_argument&) {
                ok &= require(false, "analytic floor pulse caused guide admission failure");
            }
        }
    }
    struct FloorCase {
        bool animated, requested, fused, separate, analytic, led;
        bool deckPulses, glowPulses, ledPulses;
    };
    // No adopted content represents both lean floors and failed optional glow
    // adoption; a request alone must not activate a deck draw feature.
    const FloorCase cases[] = {
        {true,  true,  false, false, false, false, false, false, false},
        {true,  true,  true,  false, false, false, true,  true,  false},
        {false, true,  true,  false, false, false, false, false, false},
        {true,  false, true,  false, false, false, false, false, false},
        {true,  true,  true,  true,  false, false, false, true,  false},
        {true,  true,  false, true,  false, false, false, true,  false},
        {false, true,  false, true,  false, false, false, false, false},
        {true,  true,  true,  false, true,  false, false, false, false},
        {true,  true,  false, false, false, true,  false, false, true},
        {true,  true,  false, true,  false, true,  false, true,  true},
    };
    for (const auto& c : cases) {
        const auto floor = mdojo::computeDojoFloorPulse(
            1.0f, c.animated, c.requested, c.fused, c.separate, c.analytic, c.led);
        mgfx::DrawFeatures features{};
        features.emissiveScale = floor.deckEmissiveScale;
        const auto encoded = mgfx::encodeDrawFeatures(features, mgfx::DrawVertexLayout::Full, false);
        ok &= require((floor.deckEmissiveScale != 1.0f) == c.deckPulses &&
                          ((encoded.flags & mgfx::pbr::kFeatureFlagEmissiveScale) != 0) == c.deckPulses &&
                          (floor.environment.glowPulse != 1.0f) == c.glowPulses &&
                          (floor.environment.ledPulse != 1.0f) == c.ledPulses &&
                          floor.environment.glowTint.x == floor.environment.glowPulse &&
                          floor.environment.ledTint.x == floor.environment.ledPulse,
                      "adopted glow and LED facts must select independent pulse features");
    }
    constexpr float quarterBreathCycle = 1.5f;
    const auto high = mdojo::computeDojoFloorPulse(
        quarterBreathCycle, true, true, false, false, true, false);
    const auto low = mdojo::computeDojoFloorPulse(
        -quarterBreathCycle, true, true, false, false, true, false);
    ok &= require(std::abs(high.deckTint.w - 1.05f) < 1e-6f &&
                      std::abs(low.deckTint.w - 0.95f) < 1e-6f &&
                      glm::vec3(high.deckTint) == glm::vec3(1.0f) &&
                      glm::vec3(low.deckTint) == glm::vec3(1.0f) &&
                      high.deckEmissiveScale == 1.0f && low.deckEmissiveScale == 1.0f,
                  "analytic floor breathing must stay within its bounded pulse");
    for (float time : {0.0f, 0.75f, 1.5f, 3.0f, 4.5f, 5.25f}) {
        const auto current = mdojo::computeDojoFloorPulse(
            time, true, true, false, false, true, false);
        const auto repeated = mdojo::computeDojoFloorPulse(
            time + 6.0f, true, true, false, false, true, false);
        ok &= require(std::abs(current.deckTint.w - repeated.deckTint.w) < 1e-6f &&
                          glm::vec3(current.deckTint) == glm::vec3(1.0f),
                      "analytic guide breathing must repeat with neutral matte tint");
    }
    for (const float time : {std::numeric_limits<float>::infinity(),
                             std::numeric_limits<float>::quiet_NaN(),
                             std::numeric_limits<float>::max()}) {
        const auto invalid = mdojo::computeDojoFloorPulse(
            time, true, true, false, false, true, false);
        ok &= require(invalid.deckTint == mgfx::math::vec4(1.0f),
                      "invalid presentation time must leave the analytic floor neutral");
    }
    return ok;
}

bool checkCarriedWindPlacementAndReset() {
    Item item = boundedItem();
    item.bounds.radius = 2.0f;  // Caller-owned envelope already includes wind.
    item.boundsContainWorldWind = true;
    item.groupModel[0][0] = 0.25f;
    item.groupModel[1][1] = 0.25f;
    item.groupModel[2][2] = 0.25f;
    std::vector<Item> items{item};
    mgfx::FrameDrawIndex index;
    index.rebuild(items, 1);
    bool ok = require(items[0].worldBoundsValid && items[0].worldBounds.radius >= 2.0f &&
                      index.genericCullingIndices().size() == 1,
                      "frame classification shrank carried world-space wind allowance");

    items[0].boundsContainWorldWind = false;
    index.rebuild(items, 1);
    ok &= require(items[0].worldBoundsValid && items[0].worldBounds.radius < 0.51f &&
                  index.genericCullingIndices().size() == 1,
                  "frame rebuild retained removed carried-wind radius policy");

    items[0].boundsContainWorldWind = true;
    items[0].bounds.radius = std::numeric_limits<float>::infinity();
    index.rebuild(items, 1);
    ok &= require(!items[0].worldBoundsValid && index.genericCullingIndices().empty() &&
                  items[0].cullingIndex == Item::kNoCullingIndex,
                  "carried-wind provenance bypassed invalid bound fallback");
    return ok;
}

bool checkOccluderFirstRunPreservingDepthOrder() {
    using Index = mgfx::FrameDrawIndex;
    using Opaque = Index::OpaqueBucket;

    // 1. Verify Early-Z / Adreno LRZ bucket playback order: CorePbr and
    //    ExtendedPbr foreground geometry primes Z before DigitalPanel, Guide,
    //    TexturedUnlit, and Unlit backdrops.
    const auto order = Index::opaqueBucketOrder();
    const auto posOf = [&](Opaque target) {
        return std::distance(order.begin(),
                             std::find(order.begin(), order.end(), target));
    };
    bool ok = require(
        posOf(Opaque::CoreSingleFull) < posOf(Opaque::ExtendedSingleFull) &&
        posOf(Opaque::ExtendedSingleFull) < posOf(Opaque::DigitalPanelSingleFull) &&
        posOf(Opaque::DigitalPanelSingleFull) < posOf(Opaque::GuideSingleFull) &&
        posOf(Opaque::GuideSingleFull) < posOf(Opaque::TexturedUnlitSingleFull) &&
        posOf(Opaque::TexturedUnlitSingleFull) < posOf(Opaque::UnlitSingleFull),
        "opaqueBucketOrder must schedule CorePbr and ExtendedPbr before DigitalPanel, Guide, TexturedUnlit, and Unlit");

    // 2. Verify intra-bucket run-preserving front-to-back depth ordering:
    //    - Item 0 & Item 3 share material=10 (a distant 2-chunk run at z=-12m).
    //    - Item 1 has material=20 (a near prop at z=-2m, radius=0.8m).
    //    - Item 2 has material=30 (a major architectural occluder at z=-8m, radius=4.0m).
    Item farChunkA = boundedItem(10);
    farChunkA.bounds.center = mgfx::math::vec3(0.0f, 0.0f, -12.0f);
    farChunkA.bounds.radius = 1.0f;

    Item nearProp = boundedItem(20);
    nearProp.bounds.center = mgfx::math::vec3(0.0f, 0.0f, -2.0f);
    nearProp.bounds.radius = 0.8f;

    Item majorWall = boundedItem(30);
    majorWall.bounds.center = mgfx::math::vec3(0.0f, 0.0f, -8.0f);
    majorWall.bounds.radius = 4.0f;

    Item farChunkB = boundedItem(10);
    farChunkB.bounds.center = mgfx::math::vec3(0.5f, 0.0f, -12.5f);
    farChunkB.bounds.radius = 1.0f;

    std::vector<Item> items{farChunkA, nearProp, majorWall, farChunkB};
    Index index(8, 8);
    index.rebuild(items, 8, mgfx::math::vec3(0.0f, 1.5f, 0.0f));

    // Expected order:
    //   1. majorWall (2) — major occluder (radius >= 2.5m)
    //   2. nearProp  (1) — nearest non-major run (z=-2m)
    //   3. farChunkA (0), farChunkB (3) — contiguous run in ascending itemIndex order!
    const auto early = index.opaqueIndices(mgfx::OpaqueDrawPhase::Early, Opaque::CoreSingleFull);
    ok &= require(matches(early, {2, 1, 0, 3}),
                  "run-preserving depth sort failed to prioritize major occluder, near run, and contiguous far run");
    ok &= require(items[2].cullingIndex == 0 &&
                  items[1].cullingIndex == 1 &&
                  items[0].cullingIndex == 2 &&
                  items[3].cullingIndex == 3,
                  "cullingIndex must remain contiguous across reordered runs");
    return ok;
}

// Exercise production classification and run ordering together. These are
// index facts only: MeshPass must still check full draw/push-constant state
// before merging adjacent items.
bool checkOriginOrderingEdgeCases() {
    using Index = mgfx::FrameDrawIndex;
    using Opaque = Index::OpaqueBucket;
    std::vector<Item> items(10);
    auto configure = [&](unsigned i,mgfx::MaterialHandle material,float z,float radius) {
        items[i] = boundedItem(material);
        items[i].bounds.center = {0.f,0.f,z};
        items[i].bounds.radius = radius;
        items[i].multiDrawPacketEligible = true;
    };
    configure(0,10,-12.f,1.f);
    configure(1,20,-2.f,.5f);
    configure(2,30,-9.f,3.f); // A major occluder precedes nearer small runs.
    configure(3,10,-11.f,1.f);
    configure(4,40,-1.f,0.f); // Unknown bounds stay direct and sort last.
    configure(5,10,-8.f,1.f);
    // These differ in push constants but share the index's coarser state run.
    items[5].groupModel[3][0] = .25f;
    items[5].baseColorTint = {.7f,.8f,.9f,1.f};
    configure(6,11,-1.f,.5f);
    items[6].isCompact = true; // Another pipeline bucket, not part of the run.
    configure(7,5,-3.f,.5f);
    items[7].translucent = true;
    configure(8,50,-4.05f,.5f);
    configure(9,60,-4.15f,.5f); // Same half-metre band, ordered by material.

    Index index(10,10);
    index.rebuild(items,3,mgfx::math::vec3(0.f));
    const auto early=index.opaqueIndices(mgfx::OpaqueDrawPhase::Early,Opaque::CoreSingleFull);
    const auto late=index.opaqueIndices(mgfx::OpaqueDrawPhase::Late,Opaque::CoreSingleFull);
    bool ok=require(matches(early,{2,1,8,9,0,3,5,4}),
        "origin reorder lost whole-run adjacency, depth bands, or unknown-bound placement");
    ok &= require(matches(late,{2,1,8}) && matches(index.genericCullingIndices(),{2,1,8}) &&
        items[2].cullingIndex==0 && items[1].cullingIndex==1 && items[8].cullingIndex==2 &&
        items[9].cullingIndex==Item::kNoCullingIndex && items[0].cullingIndex==Item::kNoCullingIndex &&
        items[4].cullingIndex==Item::kNoCullingIndex && items[6].cullingIndex==Item::kNoCullingIndex,
        "partial culling capacity did not follow reordered membership and direct fallback");
    ok &= require(matches(index.opaqueIndices(mgfx::OpaqueDrawPhase::Early,Opaque::CoreSingleCompact),{6}) &&
        matches(index.translucentIndices(),{7}) && !items[4].worldBoundsValid &&
        items[7].cullingIndex==Item::kNoCullingIndex,
        "compact, translucent or unavailable bounds classification changed");
    auto copy=items;
    ok &= require(index.referencesItems(items) && !index.referencesItems(copy),
        "index must bind its exact submitted span, not equal copied values");

    index.rebuild(items,0,mgfx::math::vec3(0.f));
    ok &= require(matches(index.opaqueIndices(mgfx::OpaqueDrawPhase::Early,Opaque::CoreSingleFull),
                          {2,1,8,9,0,3,5,4}) && index.genericCullingIndices().empty() &&
                  index.opaqueIndices(mgfx::OpaqueDrawPhase::Late,Opaque::CoreSingleFull).empty(),
                  "zero-capacity rebuild changed ordering or retained stale culling entries");
    for(const auto& item:items)ok &= require(item.cullingIndex==Item::kNoCullingIndex,
        "zero-capacity rebuild retained a stale culling index");
    return ok;
}

} // namespace

int main() {
    if (!checkPathTravelEncoding()) return 1;
    if (!checkOccluderFirstRunPreservingDepthOrder()) return 1;
    if (!checkOriginOrderingEdgeCases()) return 1;
    if (!checkFrustumPlaneNormalization()) return 1;
    if (!checkFrustumTangentVisibility()) return 1;
    if (!checkInvalidSphereFailsOpen()) return 1;
    if (!checkFrustumDistanceOverflowFailsOpen()) return 1;
    if (!checkGuideRejectionState()) return 1;
    if (!checkAnalyticFloorPulseAdmission()) return 1;
    if (!checkStateSortEquivalence()) return 1;
    if (!checkCarriedWindPlacementAndReset()) return 1;
    if (!checkMixedItemsReceiveOnlyGenericIndices()
        || !checkNoEligibleItemsResetToSentinel()
        || !checkRepeatedAssignmentRecomputesValidity()
        || !checkUnavailableBoundsRemainDirect()
        || !checkFrameClassificationAndCapacity()
        || !checkEmptyStream()) {
        std::cerr << "generic culling stream contract failed\n";
        return 1;
    }
    std::cout << "generic culling stream contract: OK\n";
    return 0;
}
