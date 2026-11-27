#include "mgfx/CameraFraming.h"
#include "mgfx/math/Projection.h"
#include "mgfx/pbr/ViewUniformPacker.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace mgfx;
using DVec = glm::dvec3;
constexpr double pi = 3.14159265358979323846;

void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

bool sameCamera(const Camera& a, const Camera& b) {
    return a.eye == b.eye && a.target == b.target && a.up == b.up &&
        a.fovYRad == b.fovYRad && a.znear == b.znear && a.zfar == b.zfar &&
        a.xrWorldFromTracking == b.xrWorldFromTracking;
}

bool sameCameraBits(const Camera& a, const Camera& b) {
    const auto same = [](float x, float y) {
        return std::bit_cast<std::uint32_t>(x) == std::bit_cast<std::uint32_t>(y);
    };
    for (int i = 0; i < 3; ++i) {
        if (!same(a.eye[i], b.eye[i]) || !same(a.target[i], b.target[i]) ||
            !same(a.up[i], b.up[i])) return false;
    }
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
        if (!same(a.xrWorldFromTracking[c][r], b.xrWorldFromTracking[c][r])) return false;
    return same(a.fovYRad, b.fovYRad) && same(a.znear, b.znear) && same(a.zfar, b.zfar);
}

double distance(const Camera& camera) {
    return glm::length(DVec(camera.eye) - DVec(camera.target));
}

// Double-precision geometric plane/support oracle, independent of the helper's
// distance formula. Projection is also exercised with the real Vulkan matrix.
void checkSphere(const Camera& camera, const math::BoundingSphere& sphere,
                 float aspect, float padding) {
    const DVec eye(camera.eye), center(sphere.center);
    const DVec forward = glm::normalize(DVec(camera.target) - eye);
    const DVec right = glm::normalize(glm::cross(forward, DVec(camera.up)));
    const DVec up = glm::cross(right, forward);
    const double ty = std::tan(double(camera.fovYRad) / 2.0);
    const double tx = ty * double(aspect);
    const std::array<DVec, 4> normals = {
        glm::normalize(forward * tx + right), glm::normalize(forward * tx - right),
        glm::normalize(forward * ty + up), glm::normalize(forward * ty - up)};
    const double radius = double(sphere.radius) * double(padding);
    const double tolerance = std::max(radius * 8e-5, 1e-7);
    for (const auto& normal : normals)
        require(glm::dot(center - eye, normal) + tolerance >= radius,
                "sphere crosses frustum plane");
    const double depth = glm::dot(center - eye, forward);
    require(double(camera.znear) > 0.0 && double(camera.znear) < depth - radius &&
            double(camera.zfar) > depth + radius && std::isfinite(camera.zfar),
            "near/far planes do not enclose padded sphere");

    const auto projection = math::perspectiveVk(camera.fovYRad, aspect, camera.znear, camera.zfar);
    const auto view = glm::lookAt(camera.eye, camera.target, camera.up);
    const auto resolved = pbr::resolveCameraViewMatrices(camera, aspect);
    require(resolved.eyePos == camera.eye && resolved.projectionClipPlanes.x == camera.znear &&
            resolved.projectionClipPlanes.y == camera.zfar, "resolver changed eye or fitted clip distances");
    // Allow tiny normalization differences while checking that resolver
    // fallbacks did not change the actual render transform.
    for (int column = 0; column < 4; ++column) for (int row = 0; row < 4; ++row) {
        require(resolved.projection[column][row] == projection[column][row], "resolver changed fitted projection");
        require(std::abs(resolved.view[column][row] - view[column][row]) <=
                1e-5f * std::max(1.0f, std::abs(view[column][row])),
                "resolver changed fitted view direction or up");
    }
    const auto inverse = glm::inverse(resolved.viewProjection);
    const auto product = resolved.viewProjection * resolved.invViewProjection;
    for (int column = 0; column < 4; ++column) for (int row = 0; row < 4; ++row) {
        require(std::isfinite(inverse[column][row]) && std::isfinite(resolved.invViewProjection[column][row]) &&
                std::abs(resolved.invViewProjection[column][row] - inverse[column][row]) <=
                    1e-5f * std::max(1.0f, std::abs(inverse[column][row])),
                "resolver lost the fitted inverse view projection");
        require(std::isfinite(product[column][row]) &&
                std::abs(product[column][row] - (column == row ? 1.0f : 0.0f)) < 0.03f,
                "resolved view projection and inverse do not compose to identity");
    }
    const auto clipPoint = [&](DVec point) {
        const auto clip = resolved.viewProjection * glm::vec4(glm::vec3(point), 1.0f);
        require(std::isfinite(clip.x) && std::isfinite(clip.y) && std::isfinite(clip.z) &&
                std::isfinite(clip.w) && clip.w > 0.0f, "invalid projected sphere point");
        const float eps = 0.0003f * clip.w + 1e-9f;
        require(std::abs(clip.x) <= clip.w + eps && std::abs(clip.y) <= clip.w + eps &&
                clip.z >= -eps && clip.z <= clip.w + eps, "sphere support point outside Vulkan clip volume");
    };
    for (const auto& normal : normals) clipPoint(center - radius * normal);
    clipPoint(center - radius * forward);
    clipPoint(center + radius * forward);
}

void validCases() {
    struct Case { math::vec3 eye, target, up, center; float radius, aspect, fov, padding; };
    const std::array cases{
        Case{{0, 0, 5}, {0, 0, 0}, {0, 1, 0}, {0, 0, 0}, 1.0f, 1.0f, 0.9f, 1.0f},
        Case{{5, 3, 4}, {1, 0, 0}, {0, 1, 0}, {8, -3, 2}, 2.0f, 0.4f, 1.1f, 1.0f},
        Case{{-3, 7, -4}, {0, 0, 0}, {0, 1, 0}, {-5, 2, 9}, 0.25f, 2.6f, 0.45f, 1.2f},
        Case{{4, 2, 7}, {-1, 0, 1}, {0, 0.7f, 0.2f}, {10000, -2000, 3000}, 5.0f, 1.7f, 1.8f, 1.1f},
        Case{{-2, 1, 8}, {0, 0, 0}, {0, 1, 0}, {-1, 2, -3}, 0.01f, 0.7f, 1.4f, 1.05f},
        Case{{0, 5, 1}, {0, 0, 0}, {1, 0, 0}, {4, 6, -2}, 100.0f, 3.0f, 2.2f, 1.0f},
    };
    for (const auto& c : cases) {
        Camera input;
        input.eye = c.eye; input.target = c.target; input.up = c.up; input.fovYRad = c.fov;
        input.znear = 0.3f; input.zfar = 15.0f;
        input.xrWorldFromTracking[3] = math::vec4(7, -4, 2, 1);
        const Camera original = input;
        const math::BoundingSphere sphere{c.center, c.radius};
        const auto result = fitCameraToSphere(input, sphere, c.aspect, c.padding);
        require(result.has_value(), "valid framing case rejected");
        require(sameCamera(input, original), "input camera mutated");
        require(result->target == c.center && result->up == input.up && result->fovYRad == input.fovYRad &&
                result->xrWorldFromTracking == input.xrWorldFromTracking,
                "camera orientation, field of view or tracking transform changed");
        const auto oldDirection = glm::normalize(DVec(input.eye) - DVec(input.target));
        const auto newDirection = glm::normalize(DVec(result->eye) - DVec(result->target));
        require(glm::dot(oldDirection, newDirection) > 0.999999, "view direction changed");
        const double halfY = double(c.fov) / 2.0;
        const double limiting = std::min(halfY, std::atan(std::tan(halfY) * double(c.aspect)));
        const double ideal = double(c.radius) * double(c.padding) / std::sin(limiting);
        require(distance(*result) >= ideal * (1.0 - 2e-6) && distance(*result) < ideal * 1.001,
                "framing distance disagrees with geometric optimum");
        checkSphere(*result, sphere, c.aspect, c.padding);
    }

    Camera camera;
    camera.eye = {0, 0, 10}; camera.target = {0, 0, 0};
    const math::BoundingSphere sphere{{0, 0, 0}, 1};
    const auto narrow = fitCameraToSphere(camera, sphere, 0.4f, 1.0f);
    const auto square = fitCameraToSphere(camera, sphere, 1.0f, 1.0f);
    const auto wide = fitCameraToSphere(camera, sphere, 2.0f, 1.0f);
    const auto padded = fitCameraToSphere(camera, sphere, 0.4f, 1.2f);
    require(narrow && square && wide && padded, "monotonicity fixture rejected");
    const auto defaultPadding = fitCameraToSphere(camera, sphere, 0.4f);
    const auto explicitPadding = fitCameraToSphere(camera, sphere, 0.4f, 1.1f);
    require(defaultPadding && explicitPadding && sameCamera(*defaultPadding, *explicitPadding),
            "default padding differs from 1.1");
    require(distance(*narrow) > distance(*square) &&
            std::abs(distance(*wide) - distance(*square)) < distance(*square) * 1e-5 &&
            distance(*padded) > distance(*narrow), "aspect or padding monotonicity broken");
    // Move inward substantially; the horizontal plane must now cut the sphere.
    const DVec forward = glm::normalize(DVec(narrow->target) - DVec(narrow->eye));
    const DVec right = glm::normalize(glm::cross(forward, DVec(narrow->up)));
    const double tx = std::tan(double(narrow->fovYRad) / 2.0) * 0.4;
    const DVec planeNormal = glm::normalize(forward * tx + right);
    const DVec reducedEye = DVec(narrow->target) - forward * (distance(*narrow) * 0.9);
    require(glm::dot(DVec(sphere.center) - reducedEye, planeNormal) < sphere.radius,
            "portrait negative control did not violate horizontal plane");

    // The engine's desktop resolver has a minimum view length, near plane and
    // clip span. A tiny bound must remain visible after those policies apply.
    camera.eye = {2, 1, 3};
    const math::BoundingSphere tiny{{0, 0, 0}, 1e-8f};
    const auto small = fitCameraToSphere(camera, tiny, 0.7f, 1.0f);
    require(small.has_value(), "tiny finite sphere rejected");
    const auto viewVector = small->target - small->eye;
    require(glm::dot(viewVector, viewVector) > 1e-8f && small->znear >= 1e-4f &&
            small->zfar >= small->znear + 1e-2f, "tiny frame violates resolver floors");
    checkSphere(*small, tiny, 0.7f, 1.0f);
}

void invalidCases() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    Camera base;
    base.eye = {0, 0, 5}; base.target = {0, 0, 0};
    const math::BoundingSphere sphere{{0, 0, 0}, 1};
    const auto reject = [](Camera camera, math::BoundingSphere bound, float aspect, float padding) {
        const Camera input = camera;
        require(!fitCameraToSphere(camera, bound, aspect, padding), "invalid input was accepted");
        require(sameCameraBits(input, camera), "invalid input mutated");
    };
    for (float value : {0.0f, -1.0f, inf, nan}) reject(base, sphere, value, 1.0f);
    for (float value : {0.0f, -1.0f, 0.99f, inf, nan}) reject(base, sphere, 1.0f, value);
    for (float value : {0.0f, -1.0f, inf, nan}) {
        auto bad = sphere; bad.radius = value; reject(base, bad, 1.0f, 1.0f);
    }
    for (float value : {0.0f, -1.0f, float(pi), inf, nan}) {
        auto bad = base; bad.fovYRad = value; reject(bad, sphere, 1.0f, 1.0f);
    }
    for (float degrees : {0.1f, 179.9f}) {
        auto bad = base; bad.fovYRad = math::radians(degrees); reject(bad, sphere, 1.0f, 1.0f);
    }
    reject(base, sphere, 1e-5f, 1.0f);
    for (float value : {nan, inf, -inf}) {
        auto bad = base; bad.eye.x = value; reject(bad, sphere, 1.0f, 1.0f);
        bad = base; bad.target.y = value; reject(bad, sphere, 1.0f, 1.0f);
        bad = base; bad.up.z = value; reject(bad, sphere, 1.0f, 1.0f);
        auto bound = sphere; bound.center.z = value; reject(base, bound, 1.0f, 1.0f);
    }
    auto bad = base; bad.eye = bad.target; reject(bad, sphere, 1.0f, 1.0f);
    bad = base; bad.up = {0, 0, 0}; reject(bad, sphere, 1.0f, 1.0f);
    bad = base; bad.up = {0, 0, 1}; reject(bad, sphere, 1.0f, 1.0f);
    bad = base; bad.up = {0, 0, -1}; reject(bad, sphere, 1.0f, 1.0f);
    reject(base, {{1e30f, 1e30f, 1e30f}, 0.001f}, 1.0f, 1.0f);
    reject(base, {{0, 0, 0}, 1e30f}, 1.0f, 1.0f);
    // Each scalar and view-length squared is finite, yet a large lateral
    // translation overflows the float view-projection product. The resolver
    // would otherwise replace that product with identity.
    auto overflow = base;
    overflow.eye = {1e38f, 0, 5}; overflow.target = {1e38f, 0, 0};
    const auto unchecked = math::perspectiveVk(overflow.fovYRad, 0.3f, 0.1f, 100.0f) *
        glm::lookAt(overflow.eye, overflow.target, overflow.up);
    require(!std::isfinite(unchecked[3][0]) &&
            std::isfinite(glm::dot(overflow.eye - overflow.target, overflow.eye - overflow.target)),
            "extreme-matrix negative control did not overflow");
    reject(base, {{1e38f, 0, 0}, 1.0f}, 0.3f, 1.0f);
    // Wide-FOV/extreme-aspect yields a finite but effectively singular
    // view-projection that the renderer's inverse policy replaces by identity.
    auto extremeAspect = base;
    extremeAspect.fovYRad = math::radians(179.0f);
    const auto singular = math::perspectiveVk(extremeAspect.fovYRad, 1e9f, 1e-4f, 0.0101f) *
        glm::lookAt(math::vec3(0, 0, 0.000101f), math::vec3(0), math::vec3(0, 1, 0));
    require(pbr::isMat4Finite(singular) && std::abs(glm::determinant(singular)) < 1e-12f,
            "extreme-aspect negative control is not finite and below the inverse threshold");
    reject(extremeAspect, {{0, 0, 0}, 1e-8f}, 1e9f, 1.0f);
    // Existing clip distances are intentionally replaced; XR navigation is retained.
    auto staleClip = base;
    staleClip.znear = nan; staleClip.zfar = inf;
    staleClip.xrWorldFromTracking[1][2] = 37.0f;
    const auto reframed = fitCameraToSphere(staleClip, sphere, 1.0f);
    require(reframed && std::isfinite(reframed->znear) && std::isfinite(reframed->zfar) &&
            reframed->xrWorldFromTracking == staleClip.xrWorldFromTracking,
            "stale clips were not replaced while preserving XR transform");
}
}

int main() {
    try {
        validCases();
        invalidCases();
        std::cout << "camera framing: projection, plane support, preservation and invalid cases passed\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
