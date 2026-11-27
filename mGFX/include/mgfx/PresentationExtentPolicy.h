#pragma once

#include "mgfx/PresentationResourceKey.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace mgfx {

inline constexpr std::uint32_t kMaxPresentationViews =
    PresentationResourceKey::kMaxViews;

// Presentation cadence, visual feature quality, and internal scene resolution
// are intentionally independent controls. This small value-only policy turns
// host/presentation geometry into one coherent *per-view* offscreen shape before
// any Vulkan resource is touched.
struct PresentationExtent {
    std::uint32_t width = 0;
    std::uint32_t height = 0;

    [[nodiscard]] constexpr bool valid() const noexcept {
        return width > 0 && height > 0;
    }

    friend constexpr bool operator==(PresentationExtent,
                                     PresentationExtent) noexcept = default;
};

enum class PresentationLayout : std::uint8_t {
    DesktopMono,
    DesktopSideBySide,
    XR,
};

enum class PresentationExtentError : std::uint8_t {
    None,
    InvalidSurfaceExtent,
    InvalidViewCount,
    InvalidViewExtent,
    InvalidRenderScale,
};

struct PresentationExtentRequest {
    PresentationLayout layout = PresentationLayout::DesktopMono;
    PresentationExtent surfaceExtent{};
    std::uint32_t viewCount = 1;
    std::array<PresentationExtent, kMaxPresentationViews> nativeViewExtents{};
    float sceneRenderScale = 1.0f;
};

struct PresentationExtentPlan {
    static constexpr std::uint32_t kMaxViews = kMaxPresentationViews;
    static constexpr float kMinSceneRenderScale = 0.25f;
    static constexpr float kMaxSceneRenderScale = 1.0f;

    PresentationLayout layout = PresentationLayout::DesktopMono;
    std::uint32_t viewCount = 0;
    float sceneRenderScale = 1.0f;
    std::array<PresentationExtent, kMaxViews> outputExtents{};
    // Internal raster extents are view-local.  Mono has one active entry,
    // desktop SBS has one extent per half, and XR preserves each runtime-
    // recommended eye extent before applying the independent render scale.
    // Presentation composition may still target a different output rectangle.
    std::array<PresentationExtent, kMaxViews> sceneExtents{};
    PresentationExtentError error = PresentationExtentError::None;

    [[nodiscard]] constexpr bool valid() const noexcept {
        if (error != PresentationExtentError::None || viewCount == 0 ||
            viewCount > kMaxViews) {
            return false;
        }
        for (std::uint32_t view = 0; view < viewCount; ++view) {
            if (!outputExtents[view].valid() || !sceneExtents[view].valid()) {
                return false;
            }
        }
        return true;
    }
};

// One range contract for scene-scale requests, planning and resource allocation.
[[nodiscard]] inline bool validSceneRenderScale(float scale) noexcept {
    return std::isfinite(scale) &&
           scale >= PresentationExtentPlan::kMinSceneRenderScale &&
           scale <= PresentationExtentPlan::kMaxSceneRenderScale;
}

[[nodiscard]] inline bool presentationAspectsCompatible(
    PresentationExtent a,
    PresentationExtent b) noexcept {
    if (!a.valid() || !b.valid()) return false;

    // Compare cross-products instead of dividing. This is used only when a
    // failed candidate asks whether the previously published extent for the
    // *same view* can be retained temporarily. Small (<0.5%) recommendation
    // rounding is harmless; larger aspect drift must not be hidden by stretching.
    const double lhs = static_cast<double>(a.width) * b.height;
    const double rhs = static_cast<double>(b.width) * a.height;
    const double denom = std::max(lhs, rhs);
    return denom > 0.0 && std::abs(lhs - rhs) / denom <= 0.005;
}

[[nodiscard]] inline PresentationExtent scalePresentationExtent(
    PresentationExtent extent,
    float scale) noexcept {
    if (!extent.valid() || !std::isfinite(scale) || scale <= 0.0f) return {};
    const auto scaled = [scale](std::uint32_t value) {
        return std::max<std::uint32_t>(
            1u, static_cast<std::uint32_t>(std::lround(static_cast<double>(value) * scale)));
    };
    return {scaled(extent.width), scaled(extent.height)};
}

[[nodiscard]] inline PresentationExtentPlan resolvePresentationExtentPlan(
    const PresentationExtentRequest& request) noexcept {
    PresentationExtentPlan plan{};
    plan.layout = request.layout;
    plan.sceneRenderScale = request.sceneRenderScale;

    if (!validSceneRenderScale(request.sceneRenderScale)) {
        plan.error = PresentationExtentError::InvalidRenderScale;
        return plan;
    }

    switch (request.layout) {
        case PresentationLayout::DesktopMono:
            if (!request.surfaceExtent.valid()) {
                plan.error = PresentationExtentError::InvalidSurfaceExtent;
                return plan;
            }
            plan.viewCount = 1;
            plan.outputExtents[0] = request.surfaceExtent;
            plan.sceneExtents[0] =
                scalePresentationExtent(request.surfaceExtent, request.sceneRenderScale);
            break;

        case PresentationLayout::DesktopSideBySide: {
            if (!request.surfaceExtent.valid() || request.surfaceExtent.width < 2) {
                plan.error = PresentationExtentError::InvalidSurfaceExtent;
                return plan;
            }
            plan.viewCount = 2;
            const std::uint32_t leftWidth = request.surfaceExtent.width / 2;
            const std::uint32_t rightWidth = request.surfaceExtent.width - leftWidth;
            plan.outputExtents[0] = {leftWidth, request.surfaceExtent.height};
            plan.outputExtents[1] = {rightWidth, request.surfaceExtent.height};
            // Each half owns exactly its own raster grid.  Odd desktop widths
            // therefore no longer force both eyes to allocate the larger half.
            for (std::uint32_t view = 0; view < plan.viewCount; ++view) {
                plan.sceneExtents[view] = scalePresentationExtent(
                    plan.outputExtents[view], request.sceneRenderScale);
            }
            break;
        }

        case PresentationLayout::XR:
            if (request.viewCount == 0 ||
                request.viewCount > PresentationExtentPlan::kMaxViews) {
                plan.error = PresentationExtentError::InvalidViewCount;
                return plan;
            }
            plan.viewCount = request.viewCount;
            for (std::uint32_t view = 0; view < plan.viewCount; ++view) {
                const PresentationExtent current = request.nativeViewExtents[view];
                if (!current.valid()) {
                    plan.error = PresentationExtentError::InvalidViewExtent;
                    return plan;
                }
                plan.outputExtents[view] = current;
                plan.sceneExtents[view] =
                    scalePresentationExtent(current, request.sceneRenderScale);
            }
            break;
    }

    for (std::uint32_t view = 0; view < plan.viewCount; ++view) {
        if (!plan.sceneExtents[view].valid()) {
            plan.error = PresentationExtentError::InvalidViewExtent;
            break;
        }
    }
    return plan;
}

} // namespace mgfx
