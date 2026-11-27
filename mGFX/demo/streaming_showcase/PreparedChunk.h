#pragma once

#include <atomic>
#include <expected>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "ReplayBounds.h"
#include "mgfx/scene/EmbeddedSceneSourcesGuard.h"
#include "mgfx/scene/SceneGeometryBounds.h"
#include "mgfx/scene/UniversalAssetLoader.h"
#include "mgfx/scene/asset_inspect/AutoFit.h"

namespace streaming_showcase {

enum class PreparationPhase { Queued, Loading, Fitting, Ready, Failed };

struct PreparationProgress {
    // Observation only: the future remains the authority for result handoff.
    std::atomic<PreparationPhase> phase{PreparationPhase::Queued};
};

constexpr const char* preparationPhaseName(PreparationPhase phase) noexcept {
    switch (phase) {
        case PreparationPhase::Queued: return "Queued";
        case PreparationPhase::Loading: return "Loading";
        case PreparationPhase::Fitting: return "Fitting";
        case PreparationPhase::Ready: return "Ready";
        case PreparationPhase::Failed: return "Failed";
    }
    return "Unknown";
}

// The guard refers to outcome.scene, so this object remains at a stable
// address until adoption takes over cleanup or the result is discarded.
struct PreparedChunk {
    mgfx::scene::FormatLoadOutcome outcome;
    mgfx::scene::EmbeddedSceneSourcesGuard sources{outcome.scene};
    std::optional<ReplayBounds> replayBounds;
    std::expected<mgfx::math::mat4, mgfx::scene::asset_inspect::AutoFitError> fit =
        std::unexpected(mgfx::scene::asset_inspect::AutoFitError::EmptyGeometry);
};

inline std::string preparationFailureMessage(const PreparedChunk& prepared) {
    if (prepared.outcome.success) {
        if (prepared.fit) return {};
        return mgfx::scene::asset_inspect::autoFitErrorMessage(prepared.fit.error());
    }
    for (const auto& diagnostic : prepared.outcome.diagnostics) {
        if (diagnostic.severity == mgfx::scene::LoadDiagnostic::Severity::Error &&
            !diagnostic.message.empty()) return diagnostic.message;
    }
    for (const auto& diagnostic : prepared.outcome.diagnostics) {
        if (!diagnostic.message.empty()) return diagnostic.message;
    }
    return "asset load failed";
}

inline const char* replayBoundsMeasurementError(mgfx::scene::SceneGeometryBoundsError error) noexcept {
    using Error = mgfx::scene::SceneGeometryBoundsError;
    switch (error) {
        case Error::InvalidMeshReference: return "invalid mesh reference";
        case Error::InvalidTransform: return "invalid transform";
        case Error::NonfinitePosition: return "nonfinite position";
        case Error::UnrepresentableBounds: return "unrepresentable bounds";
        case Error::WorkLimitExceeded: return "transformed-vertex work limit exceeded";
    }
    return "unknown scene geometry error";
}

inline std::unique_ptr<PreparedChunk> prepareChunk(
    mgfx::scene::UniversalAssetLoader& loader, std::string_view path,
    std::string_view label, const mgfx::math::vec3& position,
    PreparationProgress* progress = nullptr, bool replayBoundsEnabled = false) {
    const auto report = [progress](PreparationPhase phase) noexcept {
        if (progress) progress->phase.store(phase, std::memory_order_relaxed);
    };
    report(PreparationPhase::Loading);
    try {
        auto prepared = std::make_unique<PreparedChunk>();
        prepared->outcome = loader.loadAsset(path);
        if (prepared->outcome.success) {
            report(PreparationPhase::Fitting);
            const auto result = mgfx::scene::asset_inspect::tryComputeAutoFit(prepared->outcome.scene, label, 1.0f);
            if (result) prepared->fit = mgfx::scene::asset_inspect::autoFitMatrix(*result, position);
            else prepared->fit = std::unexpected(result.error());
            if (replayBoundsEnabled && prepared->fit) {
                const auto measured = mgfx::scene::measureSceneGeometryBounds(prepared->outcome.scene, *prepared->fit);
                if (!measured) {
                    throw std::runtime_error(std::string("failed to measure replay bounds: ") +
                                             replayBoundsMeasurementError(measured.error()));
                }
                if (!*measured) throw std::runtime_error("failed to measure replay bounds: empty geometry");
                ReplayBounds bounds;
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    bounds.minimum[axis] = (**measured).minimum[axis];
                    bounds.maximum[axis] = (**measured).maximum[axis];
                }
                prepared->replayBounds = bounds;
            }
        }
        report(prepared->outcome.success && prepared->fit ? PreparationPhase::Ready : PreparationPhase::Failed);
        return prepared;
    } catch (...) {
        report(PreparationPhase::Failed);
        throw;
    }
}

} // namespace streaming_showcase
