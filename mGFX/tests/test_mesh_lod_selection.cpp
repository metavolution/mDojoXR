#include "mgfx/scene/MeshLodSelection.h"
#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>

// Measure the silhouette by projecting points, independently of the selector's
// tangent calculation. The vertical great circle contains both extrema.
static double sampledHeight(const mgfx::math::BoundingSphere& sphere, const mgfx::FrameView& view) {
    const auto inverseView = glm::inverse(view.view);
    const auto center = view.view * glm::vec4(sphere.center, 1.0f);
    double low = std::numeric_limits<double>::infinity();
    double high = -low;
    constexpr int samples = 16384;
    constexpr double tau = 6.2831853071795864769;
    for (int i = 0; i < samples; ++i) {
        const double angle = tau * i / samples;
        const glm::vec4 cameraPoint(center.x, center.y + sphere.radius * float(std::cos(angle)),
                                    center.z + sphere.radius * float(std::sin(angle)), 1.0f);
        const auto worldPoint = inverseView * cameraPoint;
        const auto clip = view.unjitteredProjection * view.view * worldPoint;
        const double ndcY = double(clip.y) / double(clip.w);
        low = std::min(low, ndcY);
        high = std::max(high, ndcY);
    }
    return (high - low) / 2.0;
}

int main() try {
    using namespace mgfx;
    const auto check=[](bool ok, const char* why) { if (!ok) throw std::runtime_error(why); };
    const std::array<float, 2> thresholds{10.0f, 20.0f};
    const scene::MeshLodPolicy policy{thresholds, 0.1f};
    check(scene::validMeshLodPolicy(policy), "valid policy rejected");
    const math::BoundingSphere sphere{math::vec3(0.0f), 1.0f};
    FrameViews family{};
    auto eye = [&](std::size_t i, float z) {
        family.views[i].eye = math::vec3(0, 0, z);
        family.views[i].view = glm::lookAt(family.views[i].eye, math::vec3(0), math::vec3(0, 1, 0));
        family.views[i].nearPlane = 0.1f;
    };
    check(scene::selectMeshLod(policy, sphere, family) == 0, "empty family must select fine");
    family.count=1; eye(0, 6);
    check(scene::selectMeshLod(policy, sphere, family) == 0, "near eye");
    eye(0, 13);
    check(scene::selectMeshLod(policy, sphere, family) == 1, "middle distance");
    eye(0, 26);
    check(scene::selectMeshLod(policy, sphere, family) == 2, "far distance");
    family.count=2; eye(1, 5);
    check(scene::selectMeshLod(policy, sphere, family) == 0, "finest eye must win");
    family.count=1; eye(0, 11.5f);
    check(scene::selectMeshLod(policy, sphere, family, 0) == 0, "coarsening hysteresis");
    eye(0, 12.1f);
    check(scene::selectMeshLod(policy, sphere, family, 0) == 1, "coarsening threshold");
    eye(0, 10.5f);
    check(scene::selectMeshLod(policy, sphere, family, 1) == 1, "refining hysteresis");
    eye(0, 9.8f);
    check(scene::selectMeshLod(policy, sphere, family, 1) == 0, "refining threshold");
    eye(0, 26);
    check(scene::selectMeshLod(policy, sphere, family, 0) == 2, "multiple transition jump");
    check(scene::selectMeshLod(policy, sphere, family, 3) == 0, "invalid accepted level");
    family.views[0].eye.x = std::numeric_limits<float>::quiet_NaN();
    check(scene::selectMeshLod(policy, sphere, family, 2) == 0, "invalid eye");
    eye(0, 26); family.views[0].view[3][2] += 5;
    check(scene::selectMeshLod(policy, sphere, family) == 0, "inconsistent eye/view");
    eye(0, 26); family.views[0].nearPlane = std::numeric_limits<float>::infinity();
    check(scene::selectMeshLod(policy, sphere, family) == 0, "invalid near plane");
    eye(0, 1.05f);
    check(scene::selectMeshLod(policy, sphere, family, 2) == 0, "near plane intersection");
    family.views[0].eye = math::vec3(100, 0, 0.05f);
    family.views[0].view = glm::lookAt(family.views[0].eye, family.views[0].eye + math::vec3(0, 0, -1), math::vec3(0, 1, 0));
    check(scene::selectMeshLod(policy, sphere, family, 2) == 0, "off-axis near-plane intersection");
    auto badSphere = sphere; badSphere.radius = std::numeric_limits<float>::infinity();
    check(scene::selectMeshLod(policy, badSphere, family) == 0, "invalid bounds");
    family.count=static_cast<std::uint32_t>(family.views.size()+1);
    check(scene::selectMeshLod(policy, sphere, family) == 0, "invalid view count");
    const std::array<float, 2> reversed{10, 10};
    check(!scene::validMeshLodPolicy({reversed, 0.1f}), "unordered thresholds");
    check(!scene::validMeshLodPolicy({thresholds, 1.0f}), "invalid hysteresis");

    FrameViews screen{};
    screen.count = 1;
    auto& camera = screen.views[0];
    camera.eye = math::vec3(0.0f);
    camera.view = glm::lookAt(camera.eye, math::vec3(0, 0, -1), math::vec3(0, 1, 0));
    camera.nearPlane = 0.1f;
    camera.unjitteredProjection = glm::perspective(glm::radians(90.0f), 1.0f, 0.1f, 100.0f);
    auto bracket = [&](const math::BoundingSphere& bounds, const char* message) {
        const float height = float(sampledHeight(bounds, screen.views[0]));
        check(std::isfinite(height) && height > 0.0f, "invalid sampled silhouette");
        const std::array<float, 1> lower{height * 0.85f};
        const std::array<float, 1> upper{height * 1.15f};
        check(scene::selectMeshLodByScreenHeight({lower}, bounds, screen) == 0, message);
        check(scene::selectMeshLodByScreenHeight({upper}, bounds, screen) == 1, message);
    };
    const math::BoundingSphere centered{math::vec3(0, 0, -10), 1.0f};
    const math::BoundingSphere offAxis{math::vec3(12, 0, -10), 1.0f};
    bracket(centered, "centered silhouette bracket");
    bracket(offAxis, "off-axis silhouette bracket");
    check(std::abs(sampledHeight(centered, camera) - sampledHeight(offAxis, camera)) < 1e-5,
          "horizontal displacement changed sampled height");
    const std::array<float, 1> axisThreshold{0.09f};
    check(scene::selectMeshLodByScreenHeight({axisThreshold}, centered, screen) == 0 &&
          scene::selectMeshLodByScreenHeight({axisThreshold}, offAxis, screen) == 0,
          "horizontal displacement changed level");
    const math::BoundingSphere vertical{math::vec3(4, 5, -10), 1.0f};
    bracket(vertical, "vertical offset silhouette bracket");

    camera.eye = math::vec3(3, -2, 5);
    camera.view = glm::lookAt(camera.eye, math::vec3(-1, 1, -3), math::vec3(0, 1, 0));
    const glm::vec4 worldCenter = glm::inverse(camera.view) * glm::vec4(7, 4, -10, 1);
    const math::BoundingSphere rotated{math::vec3(worldCenter), 1.0f};
    bracket(rotated, "rotated translated silhouette bracket");
    const double baseHeight = sampledHeight(rotated, camera);
    const auto baseProjection = camera.unjitteredProjection;
    for (int depthMode = 0; depthMode < 4; ++depthMode) {
        camera.unjitteredProjection = baseProjection;
        auto& p = camera.unjitteredProjection;
        p[1][1] = -p[1][1];
        p[2][0] = 0.3f;
        p[2][1] = -0.25f;
        if (depthMode == 1) { p[2][2] = 0.1f / 99.9f; p[3][2] = 10.0f / 99.9f; }
        if (depthMode == 2) { p[2][2] = -1.0f; p[3][2] = -0.1f; }
        if (depthMode == 3) { p[2][2] = 0.0f; p[3][2] = 0.1f; }
        check(std::abs(sampledHeight(rotated, camera) - baseHeight) < 1e-5,
              "projection offsets or depth changed sampled height");
        bracket(rotated, "asymmetric projection silhouette bracket");
    }

    camera.eye = math::vec3(0.0f);
    camera.view = glm::lookAt(camera.eye, math::vec3(0, 0, -1), math::vec3(0, 1, 0));
    camera.unjitteredProjection = glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
    const std::array<float, 1> bandThreshold{0.5f};
    const scene::MeshLodScreenPolicy band{bandThreshold, 0.1f};
    auto atDepth = [](float depth) { return math::BoundingSphere{math::vec3(0, 0, -depth), 1.0f}; };
    check(scene::selectMeshLodByScreenHeight(band, atDepth(3.7f), screen) == 1 &&
          scene::selectMeshLodByScreenHeight(band, atDepth(3.7f), screen, 0) == 0,
          "screen coarsening hysteresis");
    check(scene::selectMeshLodByScreenHeight(band, atDepth(3.4f), screen) == 0 &&
          scene::selectMeshLodByScreenHeight(band, atDepth(3.4f), screen, 1) == 1,
          "screen refining hysteresis");
    check(scene::selectMeshLodByScreenHeight(band, atDepth(4.0f), screen, 0) == 1 &&
          scene::selectMeshLodByScreenHeight(band, atDepth(3.3f), screen, 1) == 0,
          "screen hysteresis beyond band");
    std::optional<std::size_t> accepted = 1;
    check(scene::selectMeshLodByScreenHeight(band, atDepth(3.3f), screen, accepted) == 0 &&
          accepted == 1, "screen selection mutated accepted state");

    camera.unjitteredProjection = baseProjection;
    const std::array<float, 1> eyeThreshold{0.2f};
    screen.views[1] = screen.views[0];
    screen.views[1].eye = math::vec3(0, 0, -6);
    screen.views[1].view = glm::lookAt(screen.views[1].eye, math::vec3(0, 0, -7), math::vec3(0, 1, 0));
    check(scene::selectMeshLodByScreenHeight({eyeThreshold}, centered, screen) == 1,
          "unused eye affected selection");
    screen.count = 2;
    check(scene::selectMeshLodByScreenHeight({eyeThreshold}, centered, screen) == 0,
          "finest second eye");
    std::swap(screen.views[0], screen.views[1]);
    check(scene::selectMeshLodByScreenHeight({eyeThreshold}, centered, screen) == 0,
          "finest first eye");
    screen.count = 1;
    std::swap(screen.views[0], screen.views[1]);
    screen.views[1].view[0][0] = std::numeric_limits<float>::quiet_NaN();
    check(scene::selectMeshLodByScreenHeight({eyeThreshold}, centered, screen) == 1,
          "unused invalid eye affected selection");
    screen.count = 2;
    check(scene::selectMeshLodByScreenHeight({eyeThreshold}, centered, screen, 1) == 0,
          "invalid actual eye did not select fine");
    screen.views[1] = screen.views[0];
    check(scene::selectMeshLodByScreenHeight({eyeThreshold}, centered, screen) == 1,
          "two coarse eyes did not select coarse");
    screen.views[0].view[0][0] = std::numeric_limits<float>::quiet_NaN();
    check(scene::selectMeshLodByScreenHeight({eyeThreshold}, centered, screen, 1) == 0,
          "invalid first eye did not select fine");
    screen.views[0] = screen.views[1];
    screen.count = 1;
    const auto goodCamera = screen.views[0];
    auto invalid = [&](const char* message) {
        check(scene::selectMeshLodByScreenHeight({eyeThreshold}, centered, screen, 1) == 0, message);
        screen.views[0] = goodCamera;
    };
    check(scene::selectMeshLodByScreenHeight({eyeThreshold}, atDepth(1.1f), screen, 1) == 0,
          "screen near contact");
    screen.views[0].eye.x = std::numeric_limits<float>::quiet_NaN(); invalid("screen nonfinite eye");
    screen.views[0].view[0][0] = std::numeric_limits<float>::infinity(); invalid("screen nonfinite view");
    screen.views[0].view[0][0] = 2.0f; invalid("screen nonrigid view");
    screen.views[0].view[3][0] = 1.0f; invalid("screen inconsistent eye and view");
    screen.views[0].unjitteredProjection[1][1] = std::numeric_limits<float>::quiet_NaN(); invalid("screen nonfinite projection");
    screen.views[0].unjitteredProjection[0][1] = 0.1f; invalid("screen unsupported projection");
    screen.views[0].nearPlane = 0.2f; invalid("screen inconsistent near plane");

    const auto generatedPolicy = [&](std::span<const float> values, float low, float high) {
        check(!values.empty() && scene::validMeshLodScreenPolicy({values}),
              "generated thresholds are not a valid screen policy");
        for (float value : values)
            check(std::isfinite(value) && value >= low && value <= high,
                  "generated threshold escaped declared bounds");
    };
    const std::array<float, 3> errors{0.01f, 0.04f, 0.04f};
    const auto ordinary = scene::screenHeightsForPixelError(errors, 1.0f, 1000.0f);
    generatedPolicy(ordinary, 0.002f, 4.0f);
    check(ordinary.size() == 3 && std::abs(ordinary[0] - 0.2f) < 1e-6f &&
          std::abs(ordinary[1] - 0.05f) < 1e-6f && std::abs(ordinary[2] - 0.049f) < 1e-6f,
          "ordinary generated thresholds changed");
    const std::array<float, 3> repeated{1.0f, 1.0f, 1.0f};
    const auto atMinimum = scene::screenHeightsForPixelError(repeated, 1.0f, 1000.0f, 0.01f, 4.0f);
    check(atMinimum.size() == 1 && atMinimum.front() == 0.01f,
          "generated thresholds continued below minimum");
    generatedPolicy(atMinimum, 0.01f, 4.0f);
    const auto nearMinimum = scene::screenHeightsForPixelError(repeated, 100.0f, 1000.0f, 0.01f, 0.0101f);
    check(nearMinimum.size() == 2 && nearMinimum[0] == 0.0101f && nearMinimum[1] == 0.01f,
          "generated thresholds lost clamped boundary level");
    generatedPolicy(nearMinimum, 0.01f, 0.0101f);
    const float tiny = std::numeric_limits<float>::denorm_min();
    const auto subnormal = scene::screenHeightsForPixelError(repeated, 1.0f, 1000.0f, tiny, 2.0f * tiny);
    check(subnormal.size() == 2 && subnormal[0] == 2.0f * tiny && subnormal[1] == tiny,
          "generated thresholds lost representable float ordering");
    generatedPolicy(subnormal, tiny, 2.0f * tiny);
    const float infinity = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    check(scene::screenHeightsForPixelError(repeated, 1.0f, 1000.0f, 0.01f, infinity).empty() &&
          scene::screenHeightsForPixelError(repeated, 1.0f, 1000.0f, infinity, infinity).empty() &&
          scene::screenHeightsForPixelError(repeated, 1.0f, 1000.0f, nan, 4.0f).empty() &&
          scene::screenHeightsForPixelError(repeated, 1.0f, 1000.0f, 0.01f, nan).empty(),
          "generated thresholds accepted nonfinite bounds");
    check(scene::screenHeightsForPixelError(repeated, 1.0f, 1000.0f, 0.01f, 0.01f).empty() &&
          scene::screenHeightsForPixelError(repeated, 1.0f, 1000.0f, 0.0f, 4.0f).empty(),
          "generated thresholds accepted invalid interval");
#ifdef MGFX_LOD_TEST_ACCEPTANCE
    struct AcceptedTreeLods { std::optional<std::array<std::size_t, 6>> levels; };
    auto lodState = std::make_shared<AcceptedTreeLods>();
    const std::array<std::size_t, 6> candidates{1, 0, 1, 0, 1, 0};
#include "mesh_lod_commit.inc"
    commit(false);
    check(!lodState->levels, "rejected first candidate advanced state");
    commit(true);
    check(lodState->levels && *lodState->levels == candidates, "accepted candidate not settled");
    lodState->levels = std::array<std::size_t, 6>{};
    commit(false);
    check(*lodState->levels == std::array<std::size_t, 6>{}, "rejected candidate changed accepted state");
#endif
    std::cout << "mesh LOD selection checks passed\n";
    return 0;
} catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
