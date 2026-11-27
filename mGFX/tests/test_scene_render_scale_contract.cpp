#include "mgfx/SceneExtentPolicy.h"
#include "mgfx/SceneRenderScaleAdvisor.h"
#include "mgfx/SceneTargetLifecycle.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void check(bool condition, const char* expression, int line) {
    if (!condition) {
        std::cerr << "line " << line << ": " << expression << '\n';
        std::exit(1);
    }
}
#define CHECK(expression) check((expression), #expression, __LINE__)

mgfx::SceneTargetShape shape(VkExtent2D extent) {
    mgfx::SceneTargetShape result;
    result.viewCount = 1;
    result.viewExtents[0] = extent;
    return result;
}

mgfx::PresentationExtentPlan plan(float scale, std::uint32_t w = 1920, std::uint32_t h = 1080) {
    mgfx::PresentationExtentRequest request;
    request.surfaceExtent = {w, h};
    request.sceneRenderScale = scale;
    return mgfx::resolvePresentationExtentPlan(request);
}

bool resolverAccepts(float scale) {
    try {
        (void)mgfx::resolveSceneExtent({1920, 1080}, scale);
        return true;
    } catch (const std::invalid_argument&) {
        return false;
    }
}

bool advisorAcceptsBound(float scale, bool minimum) {
    mgfx::SceneRenderScaleAdvisor::Config c;
    c.minScale = minimum ? scale : 0.25f;
    c.maxScale = minimum ? 1.0f : scale;
    c.scaleStep = 0.01f;
    try {
        mgfx::SceneRenderScaleAdvisor advisor(c);
        return true;
    } catch (const std::invalid_argument&) {
        return false;
    }
}

void testScaleValidation() {
    mgfx::SceneTargetLifecycle lifecycle;
    lifecycle.initialize(0.5f, shape({960, 540}), 1, {});
    for (float scale : {0.25f, 0.375f, 0.5f, 1.0f}) {
        CHECK(mgfx::validSceneRenderScale(scale));
        CHECK(plan(scale).valid());
        CHECK(lifecycle.requestRenderScale(scale));
        CHECK(resolverAccepts(scale));
        if (scale < 1.0f) CHECK(advisorAcceptsBound(scale, true));
        if (scale > 0.25f) CHECK(advisorAcceptsBound(scale, false));
    }
    CHECK(lifecycle.requestRenderScale(0.375f)); // pending request survives every rejection
    const std::array<float, 5> invalid = {
        std::nextafter(0.25f, 0.0f), std::nextafter(1.0f, 2.0f),
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()
    };
    for (float scale : invalid) {
        CHECK(!mgfx::validSceneRenderScale(scale));
        CHECK(plan(scale).error == mgfx::PresentationExtentError::InvalidRenderScale);
        CHECK(!lifecycle.requestRenderScale(scale));
        CHECK(lifecycle.requestedRenderScale() == 0.375f);
        CHECK(lifecycle.effectiveRenderScale() == 0.5f);
        CHECK(lifecycle.scaleRequestPending());
        CHECK(lifecycle.generation() == 1);
        CHECK(lifecycle.shape() == shape({960, 540}));
        CHECK(!resolverAccepts(scale));
        CHECK(!advisorAcceptsBound(scale, true));
        CHECK(!advisorAcceptsBound(scale, false));
    }
}

void testExtentSemantics() {
    for (auto output : {VkExtent2D{0, 1080}, VkExtent2D{1920, 0}, VkExtent2D{0, 0}}) {
        const auto result = mgfx::resolveSceneExtent(output, 0.25f);
        CHECK(result.width == 0 && result.height == 0);
        CHECK(!plan(0.25f, output.width, output.height).valid());
    }
    bool threw = false;
    try { (void)mgfx::resolveSceneExtent({0, 0}, 0.0f); }
    catch (const std::invalid_argument&) { threw = true; }
    CHECK(threw);
    const auto floor = mgfx::resolveSceneExtent({3, 3}, 0.5f);
    const auto nearest = plan(0.5f, 3, 3);
    CHECK(floor.width == 1 && floor.height == 1);
    CHECK(nearest.valid() && nearest.sceneExtents[0].width == 2 && nearest.sceneExtents[0].height == 2);
    const auto tiny = mgfx::resolveSceneExtent({1, 1}, 0.25f);
    CHECK(tiny.width == 1 && tiny.height == 1);
    const auto max = std::numeric_limits<std::uint32_t>::max();
    const auto full = mgfx::resolveSceneExtent({max, max - 1}, 1.0f);
    CHECK(full.width == max && full.height == max - 1);
    const auto half = mgfx::resolveSceneExtent({max, max - 1}, 0.5f);
    CHECK(half.width == max / 2 && half.height == (max - 1) / 2);
    const auto p = plan(1.0f, max, max - 1);
    CHECK(p.valid() && p.sceneExtents[0].width == max && p.sceneExtents[0].height == max - 1);
}

mgfx::RenderFrameGpuTelemetry sample(std::uint64_t serial, std::uint64_t generation) {
    mgfx::RenderFrameGpuTelemetry s;
    s.sampled = true;
    s.submissionSerial = serial;
    s.targetGeneration = generation;
    s.viewCount = 1;
    s.viewPixelCounts[0] = 1;
    s.graphMilliseconds = 20;
    return s;
}

void testAdvisorLifecycle() {
    mgfx::SceneRenderScaleAdvisor::Config c;
    c.targetMilliseconds = 10;
    c.minScale = 0.25f;
    c.maxScale = 1.0f;
    c.scaleStep = 0.125f;
    c.samplesPerWindow = 1;
    c.cooldownSamples = 0;
    mgfx::SceneRenderScaleAdvisor advisor(c);
    mgfx::SceneTargetLifecycle lifecycle;
    lifecycle.initialize(0.5f, shape({960, 540}), 1, {});
    auto advice = advisor.observe(sample(1, 1), lifecycle.generation(), lifecycle.effectiveRenderScale());
    CHECK(advice && *advice == 0.375f);
    CHECK(lifecycle.requestRenderScale(*advice));
    CHECK(lifecycle.scaleRequestPending());
    auto extent = mgfx::resolveSceneExtent({1920, 1080}, lifecycle.requestedRenderScale());
    CHECK(extent.width == 720 && extent.height == 405);
    lifecycle.publish(shape(extent), 2);
    CHECK(lifecycle.effectiveRenderScale() == 0.375f && !lifecycle.scaleRequestPending());
    CHECK(!advisor.observe(sample(2, 2), lifecycle.generation(), lifecycle.effectiveRenderScale()));
    advice = advisor.observe(sample(3, 2), lifecycle.generation(), lifecycle.effectiveRenderScale());
    CHECK(advice && *advice == 0.25f);
    CHECK(lifecycle.requestRenderScale(*advice));
    extent = mgfx::resolveSceneExtent({1920, 1080}, lifecycle.requestedRenderScale());
    CHECK(extent.width == 480 && extent.height == 270);
    lifecycle.publish(shape(extent), 3);
    CHECK(lifecycle.effectiveRenderScale() == 0.25f && !lifecycle.scaleRequestPending());
    CHECK(!advisor.observe(sample(4, 3), lifecycle.generation(), lifecycle.effectiveRenderScale()));
    CHECK(!advisor.observe(sample(5, 3), lifecycle.generation(), lifecycle.effectiveRenderScale()));
}
} // namespace

int main() {
    testScaleValidation();
    testExtentSemantics();
    testAdvisorLifecycle();
    std::cout << "scene render scale contract passed\n";
}
