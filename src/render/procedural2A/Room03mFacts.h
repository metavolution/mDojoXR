#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace mdojo {
enum class Room03mCodeReplayMode { SeparateFrameScenes, SharedPanelScene };

struct Room03mCodeResidency {
    Room03mCodeReplayMode mode;
    // Count live native code-mesh owners, excluding architecture. Not CPU
    // triangles, active draw count, allocation bytes or measured performance.
    std::uint32_t residentCodeMeshes;
};

// Copy-only CPU generation and native admission facts; available with 2A off.
struct Room03mFacts {
    std::string uri, recipeSha256, modulesSha256, budgetSha256, layoutSha256;
    std::string outputSha256, animationSha256;
    std::vector<std::string> textureSha256;
    // CPU totals describe the original producer scenes, even when native meshes
    // are shared. expandedTriangles covers architecture and one frame. Native
    // replay items are pre-cull estimates, not measured GPU draws.
    std::uint64_t uniqueTriangles=0, expandedTriangles=0, instances=0, textureBytes=0;
    std::uint64_t transientBytes=0, work=0;
    std::uint32_t materials=0, codeFrameCount=0, architectureBatches=0, maxCodeBatches=0;
    std::uint32_t residentCodeBatches=0, activeReplayItems=0, replayItemLimit=0;
    double framesPerSecond=0;
    // Absence preserves legacy v1 facts without inventing a residency claim.
    // Current native presenters always supply this after complete adoption.
    std::optional<Room03mCodeResidency> codeResidency;
};

// Shared by the draw path and capture provenance; modular multiplication avoids
// overflow even for very large finite elapsed times.
[[nodiscard]] inline std::size_t room03mCodeFrame(
    double seconds, double framesPerSecond, std::size_t frameCount) noexcept {
    if (!std::isfinite(seconds) || seconds < 0 || !std::isfinite(framesPerSecond) ||
        framesPerSecond <= 0 || frameCount == 0) return 0;
    int exponent = 0;
    const double mantissa = std::frexp(framesPerSecond, &exponent);
    const long double modulus = static_cast<long double>(frameCount);
    long double position;
    if (exponent <= 0) {
        position = std::fmod(static_cast<long double>(seconds) * framesPerSecond, modulus);
    } else {
        position = std::fmod(static_cast<long double>(seconds) * mantissa, modulus);
        for (int bit = 0; bit < exponent; ++bit)
            position = std::fmod(position * 2, modulus);
    }
    position = std::floor(position);
    if (position >= static_cast<long double>(frameCount - 1)) return frameCount - 1;
    return static_cast<std::size_t>(position);
}
} // namespace mdojo
