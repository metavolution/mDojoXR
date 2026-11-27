#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <limits>

#include "mgfx/DrawQueue.h"
#include "mgfx/math/Bounds.h"

namespace {

using mgfx::math::AffineSphereTransform;
using mgfx::math::BoundingSphere;
using mgfx::math::mat4;
using mgfx::math::vec3;
using WideVector = std::array<long double, 3>;

struct Checks {
    std::size_t count = 0;
    std::size_t failures = 0;

    void expect(bool condition, const char* message) {
        ++count;
        if (condition) return;
        if (++failures <= 12) std::cerr << "FAIL: " << message << '\n';
    }
};

bool sameSphere(const BoundingSphere& a, const BoundingSphere& b) {
    return a.center == b.center && a.radius == b.radius;
}

bool finiteSphere(const BoundingSphere& sphere) {
    return std::isfinite(sphere.center.x) && std::isfinite(sphere.center.y) &&
           std::isfinite(sphere.center.z) && std::isfinite(sphere.radius) &&
           sphere.radius >= 0.0f;
}

bool unavailable(const BoundingSphere& sphere) {
    return std::isfinite(sphere.center.x) && std::isfinite(sphere.center.y) &&
           std::isfinite(sphere.center.z) && std::isinf(sphere.radius) &&
           sphere.radius > 0.0f;
}

long double length(const WideVector& v) {
    return std::hypot(v[0], v[1], v[2]);
}

bool enclosesSphere(const BoundingSphere& outer, const BoundingSphere& inner) {
    const WideVector offset{
        static_cast<long double>(inner.center.x) - outer.center.x,
        static_cast<long double>(inner.center.y) - outer.center.y,
        static_cast<long double>(inner.center.z) - outer.center.z,
    };
    return finiteSphere(outer) && length(offset) + inner.radius <= outer.radius;
}

// Independent geometric oracle: the transformed sphere's support in direction u
// is u.(A*c+t) + r*|A^T*u|. Adding W*|u| models a world-space wind envelope.
// This never reproduces production's Gram-row stretch or radius rounding logic.
bool enclosesSupport(const BoundingSphere& outer, const BoundingSphere& local,
                     const mat4& model, const WideVector& u,
                     long double worldWind = 0.0L) {
    WideVector transposedDirection{};
    long double centerProjection = 0.0L;
    for (int row = 0; row < 3; ++row) {
        long double center = model[3][row];
        for (int column = 0; column < 3; ++column) {
            center += static_cast<long double>(model[column][row]) * local.center[column];
            transposedDirection[column] +=
                static_cast<long double>(model[column][row]) * u[row];
        }
        centerProjection += (center - outer.center[row]) * u[row];
    }
    const long double required = centerProjection + local.radius * length(transposedDirection) +
                                 worldWind * length(u);
    return required <= static_cast<long double>(outer.radius) * length(u);
}

void checkSupportDirections(Checks& checks, const BoundingSphere& outer,
                            const BoundingSphere& local, const mat4& model,
                            long double worldWind = 0.0L) {
    checks.expect(finiteSphere(outer), "expected a finite conservative sphere");
    if (!finiteSphere(outer)) return;
    // 124 deterministic directions, including diagonal/shear-sensitive planes.
    for (int x = -2; x <= 2; ++x) {
        for (int y = -2; y <= 2; ++y) {
            for (int z = -2; z <= 2; ++z) {
                if (x == 0 && y == 0 && z == 0) continue;
                checks.expect(enclosesSupport(outer, local, model,
                    {static_cast<long double>(x), static_cast<long double>(y),
                     static_cast<long double>(z)}, worldWind),
                    "returned sphere does not enclose independent transformed support");
            }
        }
    }
}

mat4 scaleMatrix(float x, float y, float z) {
    mat4 model(1.0f);
    model[0][0] = x;
    model[1][1] = y;
    model[2][2] = z;
    return model;
}

void checkAffineEnclosure(Checks& checks) {
    std::array<mat4, 7> models{
        mat4(1.0f), scaleMatrix(-2.0f, 0.25f, 1.5f), mat4(1.0f),
        scaleMatrix(1e-20f, 1e-20f, 1e-20f), mat4(1.0f),
        scaleMatrix(0.0f, 0.0f, 0.0f), mat4(1.0f),
    };
    models[1][3] = mgfx::math::vec4(10.0f, -20.0f, 3.0f, 1.0f);
    models[2][1][0] = 1.0f;
    models[2][2][1] = -0.5f;
    models[4][3][0] = 1e8f;  // Center narrowing must be covered by the radius.
    models[6][0][0] = 1e20f;
    models[6][1][0] = -1e20f;  // Cancellation in transformed center accumulation.
    models[6][3][0] = 7.0f;
    const std::array<BoundingSphere, 4> spheres{{
        {vec3(0.0f), 1.0f}, {vec3(1.0f, -2.0f, 3.0f), 0.25f},
        {vec3(1e-20f, 0.0f, 0.0f), 1e-20f}, {vec3(1.0f, 1.0f, 0.0f), 0.0f},
    }};
    for (const auto& model : models) {
        AffineSphereTransform prepared(model);
        checks.expect(prepared.matches(model), "prepared affine map does not match its source");
        for (const auto& local : spheres) {
            BoundingSphere result{};
            checks.expect(prepared.tryTransform(local, result), "finite affine fixture was rejected");
            checks.expect(sameSphere(result, mgfx::math::transformBoundingSphere(local, model)),
                          "source wrapper diverged from prepared affine result");
            checkSupportDirections(checks, result, local, model);
            if (model == mat4(1.0f)) {
                checks.expect(sameSphere(result, local), "identity changed admitted source bounds");
            }
        }
    }
}

void checkAffineFailureAtomicity(Checks& checks) {
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float largest = std::numeric_limits<float>::max();
    const BoundingSphere good{vec3(1.0f), 0.5f};
    const BoundingSphere sentinel{vec3(8.0f, 9.0f, 10.0f), 4.0f};
    const auto rejected = [&](const mat4& model, const BoundingSphere& local) {
        BoundingSphere output = sentinel;
        const AffineSphereTransform prepared(model);
        checks.expect(!prepared.tryTransform(local, output), "invalid affine fixture was admitted");
        checks.expect(sameSphere(output, sentinel), "failed affine transaction modified output");
        checks.expect(unavailable(mgfx::math::transformBoundingSphere(local, model)),
                      "failed source transform did not publish unavailable bounds");
    };
    mat4 projective(1.0f);
    projective[0][3] = 0.25f;
    rejected(projective, good);
    for (const float bad : {inf, -inf, nan}) {
        mat4 model(1.0f);
        model[3][0] = bad;
        rejected(model, good);
        model = mat4(1.0f);
        model[1][1] = bad;
        rejected(model, good);
        model = mat4(1.0f);
        model[0][1] = bad;
        rejected(model, good);
        rejected(mat4(1.0f), {vec3(bad, 0.0f, 0.0f), 1.0f});
        rejected(mat4(1.0f), {vec3(0.0f), bad});
    }
    rejected(mat4(1.0f), {vec3(0.0f), -1.0f});
    rejected(scaleMatrix(2.0f, 2.0f, 2.0f), {vec3(largest, 0.0f, 0.0f), 0.5f});
    rejected(scaleMatrix(2.0f, 2.0f, 2.0f), {vec3(0.0f), largest});

    AffineSphereTransform reusable;
    reusable.reset(projective);
    BoundingSphere result = sentinel;
    checks.expect(!reusable.tryTransform(good, result), "invalid reset retained stale valid map");
    reusable.reset(mat4(1.0f));
    checks.expect(reusable.tryTransform(good, result) && sameSphere(result, good),
                  "valid reset did not recover identity admission");
}

void checkSphereUnions(Checks& checks) {
    const auto merged = [&](const BoundingSphere& a, const BoundingSphere& b) {
        const auto result = mgfx::math::mergeBoundingSpheres(a, b);
        checks.expect(enclosesSphere(result, a) && enclosesSphere(result, b),
                      "finite union lost one of its source spheres");
        return result;
    };
    merged({vec3(0.0f), 0.0f}, {vec3(5e-7f, 0.0f, 0.0f), 0.0f});
    merged({vec3(-1e20f, 0.0f, 0.0f), 0.0f}, {vec3(1e20f, 0.0f, 0.0f), 0.0f});
    merged({vec3(1e8f, 0.0f, 0.0f), 0.25f}, {vec3(1e8f + 8.0f, 0.0f, 0.0f), 0.25f});
    const BoundingSphere outer{vec3(0.0f), 2.0f};
    checks.expect(sameSphere(merged(outer, {vec3(0.5f, 0.0f, 0.0f), 0.5f}), outer),
                  "strict containment needlessly changed the containing sphere");
    const BoundingSphere point{vec3(5.0f), 0.0f};
    checks.expect(sameSphere(merged(point, point), point), "identical points produced invalid union");

    const std::array<float, 8> coordinates{-1e20f, -1.0f, -1e-20f, 0.0f,
                                          1e-20f, 0.5f, 1.0f, 1e20f};
    const std::array<float, 5> radii{0.0f, std::numeric_limits<float>::denorm_min(),
                                     1e-20f, 0.25f, 1e20f};
    for (const float x : coordinates) {
        for (const float y : coordinates) {
            for (const float radius : radii) {
                const BoundingSphere a{vec3(x, -x, 0.0f), radius};
                const BoundingSphere b{vec3(y, 0.0f, y), radius * 0.5f};
                merged(a, b);
                merged(b, a);
            }
        }
    }
    const float largest = std::numeric_limits<float>::max();
    checks.expect(unavailable(mgfx::math::mergeBoundingSpheres(
        {vec3(-largest, 0.0f, 0.0f), largest},
        {vec3(largest, 0.0f, 0.0f), largest})), "unrepresentable union was published as finite");
}

void checkUnavailablePropagation(Checks& checks) {
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const BoundingSphere good{vec3(0.0f), 1.0f};
    const std::array<BoundingSphere, 7> bad{{
        {vec3(nan, 0.0f, 0.0f), 1.0f}, {vec3(0.0f, inf, 0.0f), 1.0f},
        {vec3(0.0f, 0.0f, -inf), 1.0f}, {vec3(0.0f), -1.0f},
        {vec3(0.0f), nan}, {vec3(0.0f), inf}, {vec3(0.0f), -inf},
    }};
    for (const auto& invalid : bad) {
        const auto left = mgfx::math::mergeBoundingSpheres(invalid, good);
        const auto right = mgfx::math::mergeBoundingSpheres(good, invalid);
        checks.expect(unavailable(left) && unavailable(right), "union concealed an invalid source");
        checks.expect(unavailable(mgfx::math::mergeBoundingSpheres(left, good)),
                      "unavailable union regained trust in a later merge");
        checks.expect(std::isinf(mgfx::math::computeFoliageWindRadiusMargin(invalid)),
                      "invalid wind source became a finite margin");
    }
}

long double requiredWind(const BoundingSphere& local, float speed) {
    const long double height = std::max(0.0L,
        static_cast<long double>(local.center.y) + local.radius);
    return static_cast<long double>(mgfx::math::kFoliageWindTotalDisplacementScale) *
           height * speed;
}

void checkWindArithmetic(Checks& checks) {
    const float tiny = std::numeric_limits<float>::denorm_min();
    const float largest = std::numeric_limits<float>::max();
    const std::array<BoundingSphere, 5> locals{{
        {vec3(0.0f, 1.5f, 0.0f), 0.5f}, {vec3(0.0f, largest, 0.0f), largest},
        {vec3(0.0f, tiny, 0.0f), 0.0f}, {vec3(0.0f, -2.0f, 0.0f), 1.0f},
        {vec3(0.0f, -std::nextafter(1.0f, 0.0f), 0.0f), 1.0f},
    }};
    for (const auto& local : locals) {
        for (const float speed : {0.0f, tiny, 1.0f, 6.0f}) {
            const long double required = requiredWind(local, speed);
            const float margin = mgfx::math::computeFoliageWindRadiusMargin(local, speed);
            if (required > largest) {
                checks.expect(std::isinf(margin), "unrepresentable wind margin became finite");
            } else {
                checks.expect(std::isfinite(margin) && margin >= required,
                              "wind margin rounded inward or overflowing height became zero");
                if (required > 0.0L) checks.expect(margin > 0.0f, "positive wind margin disappeared");
            }
        }
    }
    const auto barelyInflated = mgfx::math::transformBoundingSphereWithWindSway(
        locals.back(), mat4(1.0f), true);
    checks.expect(barelyInflated.radius >= 1.0L + requiredWind(locals.back(), 6.0f),
                  "wind increment below radius precision disappeared");
    checks.expect(unavailable(mgfx::math::transformBoundingSphereWithWindSway(
        locals[1], mat4(1.0f), true, 1.0f)), "overflowing wind-inflated radius regained a finite bound");
    for (const float speed : {-1.0f, std::numeric_limits<float>::infinity(),
                               std::numeric_limits<float>::quiet_NaN()}) {
        checks.expect(std::isinf(mgfx::math::computeFoliageWindRadiusMargin(locals[0], speed)),
                      "invalid wind speed was interpreted as zero displacement");
    }
    const auto model = scaleMatrix(0.5f, -0.25f, 2.0f);
    const auto baseline = mgfx::math::transformBoundingSphere(locals[0], model);
    checks.expect(sameSphere(mgfx::math::transformBoundingSphereWithWindSway(
        locals[0], model, false), baseline), "wind-disabled path changed static bounds");
    checks.expect(sameSphere(mgfx::math::transformBoundingSphereWithWindSway(
        locals[0], model, true, 0.0f), baseline), "zero wind changed static bounds");
}

void checkWorldWindCompensation(Checks& checks) {
    const BoundingSphere local{vec3(0.0f, 1.5f, 0.0f), 0.5f};
    const float minimum = std::numeric_limits<float>::min();
    std::array<mat4, 6> models{
        mat4(1.0f), scaleMatrix(0.25f, 0.25f, 0.25f),
        scaleMatrix(0.01f, 2.0f, -0.5f), scaleMatrix(1e-20f, 1e-20f, 1e-20f),
        scaleMatrix(minimum, minimum, minimum), mat4(1.0f),
    };
    models.back()[1][0] = 1.0f;
    models.back()[2][1] = 0.5f;
    for (const auto& model : models) {
        const auto expanded = mgfx::math::expandBoundingSphereForWorldSpaceWindSway(local, model);
        const auto world = mgfx::math::transformBoundingSphere(expanded, model);
        checkSupportDirections(checks, world, local, model, requiredWind(local, 6.0f));
        checks.expect(sameSphere(mgfx::math::expandBoundingSphereForWorldSpaceWindSway(
            local, model, 0.0f), local), "zero world wind altered the local source bound");
    }
    checks.expect(unavailable(mgfx::math::expandBoundingSphereForWorldSpaceWindSway(
        local, scaleMatrix(0.0f, 0.0f, 0.0f))), "positive wind survived a collapsed map with trusted bounds");
    const float tiny = std::numeric_limits<float>::denorm_min();
    checks.expect(unavailable(mgfx::math::expandBoundingSphereForWorldSpaceWindSway(
        local, scaleMatrix(tiny, tiny, tiny))), "unrepresentable local wind inflation became finite");
}

void checkCullingTrustBoundary(Checks& checks) {
    using Item = mgfx::DrawQueue::Item;
    mat4 projective(1.0f);
    projective[0][3] = 1.0f;
    const BoundingSphere good{vec3(0.0f, 1.5f, 0.0f), 0.5f};
    const auto failedTransform = mgfx::math::transformBoundingSphere(good, projective);
    const auto failedUnion = mgfx::math::mergeBoundingSpheres(good, failedTransform);
    const auto failedWind = mgfx::math::expandBoundingSphereForWorldSpaceWindSway(
        good, scaleMatrix(0.0f, 0.0f, 0.0f));
    std::array<Item, 4> items{};
    items[0].bounds = good;
    items[1].bounds = failedTransform;
    items[2].bounds = failedUnion;
    items[3].bounds = failedWind;
    checks.expect(mgfx::DrawQueue::assignGenericCullingIndices(items) == 1,
                  "numerically unavailable bounds entered generic culling");
    for (std::size_t index = 1; index < items.size(); ++index) {
        const auto& item = items[index];
        checks.expect(!item.worldBoundsValid && !mgfx::DrawQueue::usesGenericCulling(item) &&
                      item.cullingIndex == Item::kNoCullingIndex && item.worldBounds.radius == 0.0f &&
                      unavailable(item.bounds), "failed bound did not retain source unavailability and direct fallback");
    }
    for (auto& item : items) item.bounds = good;
    checks.expect(mgfx::DrawQueue::assignGenericCullingIndices(items) == items.size(),
                  "new finite bounds could not recover culling admission");
}

void checkCompactSourceBounds(Checks& checks) {
    const BoundingSphere local{vec3(1.0f, -2.0f, 3.0f), 0.25f};
    const std::array<vec3, 3> translations{
        vec3(0.0f), vec3(1e8f, -1e8f, 1e8f), vec3(0.25f, -0.5f, 0.75f),
    };
    const float tiny = std::numeric_limits<float>::denorm_min();
    for (const auto& translation : translations) {
        for (const float scale : {-2.0f, -1.0f, -0.0f, 0.0f, 0.5f, 1.0f, 2.0f, tiny}) {
            mat4 model = scaleMatrix(scale, scale, scale);
            model[3] = mgfx::math::vec4(translation, 1.0f);
            const auto result = mgfx::math::transformBoundingSphereUniform(local, translation, scale);
            checkSupportDirections(checks, result, local, model);
            if (scale == 0.0f) {
                checks.expect(result.center == translation && result.radius == 0.0f,
                              "collapsed compact instance lost exact point-bound semantics");
            }
        }
    }
    const BoundingSphere subnormal{vec3(0.0f), tiny};
    const auto halfSubnormal = mgfx::math::transformBoundingSphereUniform(
        subnormal, vec3(0.0f), 0.5f);
    checks.expect(finiteSphere(halfSubnormal) && halfSubnormal.radius >=
                      static_cast<long double>(tiny) * 0.5L,
                  "compact radius underflow discarded positive source extent");

    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const auto rejected = [&](const BoundingSphere& sphere, vec3 translation, float scale) {
        const auto result = mgfx::math::transformBoundingSphereUniform(sphere, translation, scale);
        checks.expect(unavailable(result), "invalid compact source did not remain unavailable");
        checks.expect(unavailable(mgfx::math::mergeBoundingSpheres(result, local)),
                      "invalid compact source was hidden by a finite sibling");
    };
    for (const float bad : {inf, -inf, nan}) {
        rejected(local, vec3(bad, 0.0f, 0.0f), 1.0f);
        rejected(local, vec3(0.0f), bad);
        rejected({vec3(bad, 0.0f, 0.0f), 1.0f}, vec3(0.0f), 1.0f);
        rejected({vec3(0.0f), bad}, vec3(0.0f), 0.0f);
    }
    rejected({vec3(0.0f), -1.0f}, vec3(0.0f), 0.0f);
    rejected({vec3(std::numeric_limits<float>::max(), 0.0f, 0.0f), 1.0f}, vec3(0.0f), 2.0f);
    rejected({vec3(0.0f), std::numeric_limits<float>::max()}, vec3(0.0f), 2.0f);

    // Exercise the production helper -> existing union -> actual group-bound
    // admission chain without constructing DrawQueue's Vulkan-backed arenas.
    using Item = mgfx::DrawQueue::Item;
    const auto shifted = mgfx::math::transformBoundingSphereUniform(local, translations[1], -1.0f);
    const auto sibling = mgfx::math::transformBoundingSphereUniform(local, translations[2], 0.5f);
    std::array<Item, 3> items{};
    items[0].bounds = mgfx::math::mergeBoundingSpheres(shifted, sibling);
    items[0].groupModel = scaleMatrix(0.5f, -0.25f, 2.0f);
    items[1].bounds = mgfx::math::mergeBoundingSpheres(shifted,
        mgfx::math::transformBoundingSphereUniform({vec3(0.0f), -1.0f}, vec3(0.0f), 0.0f));
    items[2].bounds = mgfx::math::transformBoundingSphereUniform(local, vec3(5.0f), 0.0f);
    checks.expect(mgfx::DrawQueue::assignGenericCullingIndices(items) == 1,
                  "compact invalid/point bounds entered generic culling");
    checks.expect(enclosesSphere(items[0].bounds, shifted) && enclosesSphere(items[0].bounds, sibling),
                  "compact aggregate lost a finite instance");
    checkSupportDirections(checks, items[0].worldBounds, shifted, items[0].groupModel);
    checkSupportDirections(checks, items[0].worldBounds, sibling, items[0].groupModel);
    checks.expect(!items[1].worldBoundsValid && items[1].cullingIndex == Item::kNoCullingIndex &&
                  !items[2].worldBoundsValid && items[2].cullingIndex == Item::kNoCullingIndex,
                  "compact fallback lost unavailable/point exclusion");
}

void checkRetainedWindThroughPlacement(Checks& checks) {
    // Adoption/full-instance submission already inflates these in scene space.
    // The shader applies the same wind after the later complete placement.
    const BoundingSphere local{vec3(0.0f, 1.5f, 0.0f), 0.5f};
    mat4 instanceA = scaleMatrix(0.5f, 0.5f, 0.5f);
    instanceA[3][0] = 0.75f;
    mat4 instanceB = scaleMatrix(-0.25f, 0.25f, 0.25f);
    instanceB[3] = mgfx::math::vec4(-0.75f, 0.5f, 0.0f, 1.0f);
    const auto a = mgfx::math::transformBoundingSphereWithWindSway(local, instanceA, true);
    const auto b = mgfx::math::transformBoundingSphereWithWindSway(local, instanceB, true);
    const auto aggregate = mgfx::math::mergeBoundingSpheres(a, b);
    std::array<mat4, 8> placements{
        mat4(1.0f), scaleMatrix(0.25f, 0.25f, 0.25f),
        scaleMatrix(-0.5f, 0.125f, 0.25f), scaleMatrix(0.0f, 0.0f, 0.0f),
        scaleMatrix(std::numeric_limits<float>::min(), std::numeric_limits<float>::min(),
                    std::numeric_limits<float>::min()),
        scaleMatrix(0.25f, 0.25f, 0.25f), scaleMatrix(2.0f, 2.0f, 2.0f),
        scaleMatrix(0.125f, 0.125f, 0.125f),
    };
    placements[5][1][0] = 0.125f;
    placements[7][3][0] = 1e8f;
    using Item = mgfx::DrawQueue::Item;
    for (const auto& placement : placements) {
        std::array<Item, 2> items{};
        for (auto& item : items) {
            item.bounds = aggregate;
            item.groupModel = placement;
        }
        items[0].boundsContainWorldWind = true;
        checks.expect(mgfx::DrawQueue::assignGenericCullingIndices(items) == 2,
                      "finite carried-wind fixture lost world-bound admission");
        checkSupportDirections(checks, items[0].worldBounds, local, placement * instanceA,
                               requiredWind(local, 6.0f));
        checkSupportDirections(checks, items[0].worldBounds, local, placement * instanceB,
                               requiredWind(local, 6.0f));
        checks.expect(items[0].worldBounds.center == items[1].worldBounds.center,
                      "wind-radius admission changed the placement of its center");
        if (placement == placements[0] || placement == placements[6]) {
            checks.expect(sameSphere(items[0].worldBounds, items[1].worldBounds),
                          "identity/expanding placement changed with carried-wind admission");
        }
        items[0].boundsContainWorldWind = false;
        mgfx::DrawQueue::assignGenericCullingIndices(items);
        checks.expect(sameSphere(items[0].worldBounds, items[1].worldBounds),
                      "removed wind provenance retained stale radius policy");
    }
    const BoundingSphere sentinel{vec3(8.0f), 4.0f};
    const AffineSphereTransform identity;
    for (const double floor : {-1.0, std::numeric_limits<double>::infinity(),
                               std::numeric_limits<double>::quiet_NaN(),
                               std::numeric_limits<double>::max()}) {
        BoundingSphere output = sentinel;
        checks.expect(!identity.tryTransform(aggregate, output, floor) && sameSphere(output, sentinel),
                      "invalid/unrepresentable radius floor violated affine failure atomicity");
    }
    BoundingSphere identityFloored{};
    checks.expect(identity.tryTransform(local, identityFloored, 2.0) &&
                  identityFloored.radius >= 2.0f * local.radius && identityFloored.center == local.center,
                  "identity fast path ignored an explicitly larger radius floor");
    std::array<Item, 2> invalid{};
    for (auto& item : invalid) {
        item.bounds = aggregate;
        item.boundsContainWorldWind = true;
    }
    invalid[0].bounds.radius = std::numeric_limits<float>::infinity();
    invalid[1].groupModel[0][3] = 0.25f;
    checks.expect(mgfx::DrawQueue::assignGenericCullingIndices(invalid) == 0,
                  "carried-wind flag bypassed source/map validation");
    for (const auto& item : invalid) {
        checks.expect(!item.worldBoundsValid && item.cullingIndex == Item::kNoCullingIndex,
                      "invalid carried-wind bounds lost direct fallback");
    }
}

void checkDiagonalPreparation(Checks& checks) {
    const BoundingSphere local{vec3(0.25f, -0.5f, 0.125f), 0.125f};
    for (const float scale : {-2.0f, 0.0f, std::numeric_limits<float>::denorm_min(),
                               std::numeric_limits<float>::min(), 2.0f,
                               std::numeric_limits<float>::max()}) {
        for (int axis = 0; axis < 3; ++axis) {
            mat4 model = scaleMatrix(0.25f, 0.5f, 1.0f);
            model[axis][axis] = scale;
            model[3] = mgfx::math::vec4(1e8f, -1e8f, 0.0f, 1.0f);
            checkSupportDirections(checks, mgfx::math::transformBoundingSphere(local, model), local, model);
        }
        const auto uniform = scaleMatrix(scale, scale, scale);
        checkSupportDirections(checks, mgfx::math::transformBoundingSphere(local, uniform), local, uniform);
    }
    // Only exact off-diagonal zero is eligible: even a small shear uses the
    // existing general policy. Exercise every off-diagonal lane independently.
    for (int column = 0; column < 3; ++column) {
        for (int row = 0; row < 3; ++row) {
            if (column == row) continue;
            mat4 model = scaleMatrix(-0.25f, 0.5f, 0.125f);
            model[column][row] = 0.125f;
            checkSupportDirections(checks, mgfx::math::transformBoundingSphere(local, model), local, model);
        }
    }
}

}  // namespace

int main() {
    Checks checks;
    checkAffineEnclosure(checks);
    checkAffineFailureAtomicity(checks);
    checkSphereUnions(checks);
    checkUnavailablePropagation(checks);
    checkWindArithmetic(checks);
    checkWorldWindCompensation(checks);
    checkCullingTrustBoundary(checks);
    checkCompactSourceBounds(checks);
    checkRetainedWindThroughPlacement(checks);
    checkDiagonalPreparation(checks);
    if (checks.failures != 0) {
        std::cerr << checks.failures << " of " << checks.count << " checks failed\n";
        return 1;
    }
    std::cout << "bounds numeric contract: OK (" << checks.count << " checks)\n";
    return 0;
}
