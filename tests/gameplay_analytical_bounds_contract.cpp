#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <utility>
#include <vector>

#include "render/AnalyticalBounds.h"
#include "mgfx/DrawQueue.h"

namespace {
using mgfx::math::BoundingSphere;
using mgfx::math::vec3;
struct Segment { vec3 a; vec3 b; float radius; };

bool enclosesEndpoint(const BoundingSphere& outer, const vec3& point, float radius) {
    const long double dx = static_cast<long double>(point.x) - outer.center.x;
    const long double dy = static_cast<long double>(point.y) - outer.center.y;
    const long double dz = static_cast<long double>(point.z) - outer.center.z;
    return std::hypot(dx, dy, dz) + std::max(0.0f, radius) <=
           static_cast<long double>(outer.radius);
}

bool checkBatch(const std::vector<Segment>& segments) {
    mdojo::AnalyticalBoundsAccumulator accumulator;
    for (const auto& segment : segments)
        accumulator.includeSegment(segment.a, segment.b, segment.radius);
    const auto bounds = accumulator.finish();
    if (!std::isfinite(bounds.radius) || bounds.radius <= 0.0f) return false;
    for (const auto& segment : segments) {
        if (!enclosesEndpoint(bounds, segment.a, segment.radius) ||
            !enclosesEndpoint(bounds, segment.b, segment.radius)) return false;
    }
    mgfx::DrawQueue::Item item{};
    item.bounds = bounds;
    mgfx::math::AffineSphereTransform transform(item.groupModel);
    mgfx::DrawQueue::prepareItemWorldBounds(item, transform);
    return item.worldBoundsValid && mgfx::DrawQueue::usesGenericCulling(item);
}

bool failsOpen(const mdojo::AnalyticalBoundsAccumulator& accumulator) {
    const auto bounds = accumulator.finish();
    mgfx::DrawQueue::Item item{};
    item.bounds = bounds;
    mgfx::math::AffineSphereTransform transform(item.groupModel);
    mgfx::DrawQueue::prepareItemWorldBounds(item, transform);
    return std::isinf(bounds.radius) && !item.worldBoundsValid &&
           item.worldBounds.radius == 0.0f && !mgfx::DrawQueue::usesGenericCulling(item);
}

} // namespace

int main() {
    const float max = std::numeric_limits<float>::max();
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const std::array<std::vector<Segment>, 5> cases{{
        {{vec3(0), vec3(0), 1.0f}},
        {{vec3(-3, 2, 1), vec3(4, -5, 2), 0.25f},
         {vec3(2, 3, -4), vec3(2, 3, -4), 0.75f}},
        {{vec3(1e8f, -1e8f, 0), vec3(1e8f + 16, -1e8f, 1), 0.125f}},
        {{vec3(max, 0, 0), vec3(max, 0, 0), 1.0f}},
        {{vec3(-1, 0, 0), vec3(1, 0, 0), -1.0f},
         {vec3(0, 2, 0), vec3(0, 2, 0), 0.0f}},
    }};
    for (const auto& batch : cases) {
        if (!checkBatch(batch)) {
            std::cerr << "finite analytical batch is not enclosed or admitted\n";
            return 1;
        }
    }
    mdojo::AnalyticalBoundsAccumulator sphere;
    sphere.includeSphere(vec3(3, -2, 5), 0.25f);
    const auto sphereBounds = sphere.finish();
    if (!std::isfinite(sphereBounds.radius) ||
        !enclosesEndpoint(sphereBounds, vec3(3, -2, 5), 0.25f)) return 1;
    mdojo::AnalyticalBoundsAccumulator empty;
    const auto emptyBounds = empty.finish();
    if (emptyBounds.center != vec3(0.0f) || emptyBounds.radius != 0.0f) return 1;
    for (float bad : {inf, -inf, nan}) {
        mdojo::AnalyticalBoundsAccumulator invalid;
        invalid.includeSphere(vec3(1), 0.5f);
        invalid.includeSegment(vec3(bad, 0, 0), vec3(0), 1.0f);
        if (!failsOpen(invalid)) return 1;
        mdojo::AnalyticalBoundsAccumulator invalidTip;
        invalidTip.includeSegment(vec3(0), vec3(0, bad, 0), 1.0f);
        if (!failsOpen(invalidTip)) return 1;
        mdojo::AnalyticalBoundsAccumulator invalidRadius;
        invalidRadius.includeSphere(vec3(0), bad);
        if (!failsOpen(invalidRadius)) return 1;
    }
    mdojo::AnalyticalBoundsAccumulator overflow;
    overflow.includeSegment(vec3(-max), vec3(max), 1.0f);
    if (!failsOpen(overflow)) return 1;
    std::cout << "gameplay analytical bounds contract: OK\n";
}
