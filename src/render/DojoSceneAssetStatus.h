#pragma once

// The desktop-preview scene owns the final adoption/fallback outcome after
// CPU asset readiness and mGFX adoption. This small read model lets the app
// report that outcome once without making startup policy a renderer authority.

#include "assets/DojoAssetAnalysis.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace mdojo {

enum class DojoRoomAssetState {
    Adopted,
    ProceduralRequested,
    MissingFallback,
    LoadFailedFallback,
    NonRenderableFallback,
    ProceduralFallback,
    GpuAdoptionFallback,
};

enum class DojoSaberAssetState {
    Adopted,
    MissingFallback,
    LoadFailedFallback,
    NonRenderableFallback,
    ProceduralFallback,
    GpuAdoptionFallback,
};

struct DojoSceneAssetStatus {
    DojoRoomAssetState room = DojoRoomAssetState::ProceduralFallback;
    DojoSaberAssetState saber = DojoSaberAssetState::ProceduralFallback;
    // Surface detail is presentation provenance only when this exact asset
    // reached GPU adoption. Fallbacks retain an unavailable detail state so
    // review cannot reinterpret CPU parser facts as rendered scene evidence.
    AssetSurfaceDetail roomSurfaceDetail = AssetSurfaceDetail::GeometryOnly;
    AssetSurfaceDetail saberSurfaceDetail = AssetSurfaceDetail::GeometryOnly;
    bool roomSurfaceDetailAvailable = false;
    bool saberSurfaceDetailAvailable = false;
    // The selected source path is represented as a deterministic local-review
    // token, never as raw user filesystem text. It is present for requested
    // assets even when they fall back, so a review can join it to preflight.
    uint64_t roomSourcePathFingerprint = 0;
    uint64_t saberSourcePathFingerprint = 0;
    bool roomSourcePathSelected = false;
    bool saberSourcePathSelected = false;
};

inline const char* dojoSceneSurfaceDetailName(bool available,
                                              AssetSurfaceDetail detail) noexcept {
    return available ? assetSurfaceDetailName(detail) : "not-available";
}

inline bool formatDojoSceneAssetSourcePathFingerprint(bool selected,
                                                       uint64_t fingerprint,
                                                       char* out,
                                                       std::size_t outSize) {
    if (out == nullptr || outSize == 0) return false;
    const int written = selected
        ? std::snprintf(out, outSize, "%016llx",
                        static_cast<unsigned long long>(fingerprint))
        : std::snprintf(out, outSize, "not-selected");
    return written >= 0 && static_cast<std::size_t>(written) < outSize;
}

inline DojoRoomAssetState dojoRoomFallbackState(AssetReadiness readiness,
                                                bool gpuAdoptionFailed) {
    if (gpuAdoptionFailed) return DojoRoomAssetState::GpuAdoptionFallback;
    switch (readiness) {
        case AssetReadiness::Missing: return DojoRoomAssetState::MissingFallback;
        case AssetReadiness::LoadFailed: return DojoRoomAssetState::LoadFailedFallback;
        case AssetReadiness::NonRenderable: return DojoRoomAssetState::NonRenderableFallback;
        case AssetReadiness::Renderable: return DojoRoomAssetState::ProceduralFallback;
    }
    return DojoRoomAssetState::ProceduralFallback;
}

inline DojoSaberAssetState dojoSaberFallbackState(AssetReadiness readiness,
                                                  bool gpuAdoptionFailed) {
    if (gpuAdoptionFailed) return DojoSaberAssetState::GpuAdoptionFallback;
    switch (readiness) {
        case AssetReadiness::Missing: return DojoSaberAssetState::MissingFallback;
        case AssetReadiness::LoadFailed: return DojoSaberAssetState::LoadFailedFallback;
        case AssetReadiness::NonRenderable: return DojoSaberAssetState::NonRenderableFallback;
        case AssetReadiness::Renderable: return DojoSaberAssetState::ProceduralFallback;
    }
    return DojoSaberAssetState::ProceduralFallback;
}

inline AssetFailureCode dojoRoomAssetFailureCode(DojoRoomAssetState state) noexcept {
    switch (state) {
        case DojoRoomAssetState::Adopted:
        case DojoRoomAssetState::ProceduralRequested:
            return AssetFailureCode::None;
        case DojoRoomAssetState::MissingFallback:
            return AssetFailureCode::SourceMissing;
        case DojoRoomAssetState::LoadFailedFallback:
            return AssetFailureCode::SourceLoadFailed;
        case DojoRoomAssetState::NonRenderableFallback:
            return AssetFailureCode::SourceNonRenderable;
        case DojoRoomAssetState::GpuAdoptionFallback:
            return AssetFailureCode::GpuAdoptionFailed;
        case DojoRoomAssetState::ProceduralFallback:
            return AssetFailureCode::RuntimeFallback;
    }
    return AssetFailureCode::RuntimeFallback;
}

inline AssetFailureCode dojoSaberAssetFailureCode(DojoSaberAssetState state) noexcept {
    switch (state) {
        case DojoSaberAssetState::Adopted:
            return AssetFailureCode::None;
        case DojoSaberAssetState::MissingFallback:
            return AssetFailureCode::SourceMissing;
        case DojoSaberAssetState::LoadFailedFallback:
            return AssetFailureCode::SourceLoadFailed;
        case DojoSaberAssetState::NonRenderableFallback:
            return AssetFailureCode::SourceNonRenderable;
        case DojoSaberAssetState::GpuAdoptionFallback:
            return AssetFailureCode::GpuAdoptionFailed;
        case DojoSaberAssetState::ProceduralFallback:
            return AssetFailureCode::RuntimeFallback;
    }
    return AssetFailureCode::RuntimeFallback;
}

inline DojoSceneAssetStatus resolveDojoSceneAssetStatus(bool roomAssetRequested,
                                                        bool roomAssetAdopted,
                                                        AssetReadiness roomCpuReadiness,
                                                        bool roomGpuAdoptionFailed,
                                                        bool saberAssetAdopted,
                                                        AssetReadiness saberCpuReadiness,
                                                        bool saberGpuAdoptionFailed) {
    return {
        .room = !roomAssetRequested
            ? DojoRoomAssetState::ProceduralRequested
            : (roomAssetAdopted ? DojoRoomAssetState::Adopted
                                : dojoRoomFallbackState(roomCpuReadiness, roomGpuAdoptionFailed)),
        .saber = saberAssetAdopted ? DojoSaberAssetState::Adopted
                                   : dojoSaberFallbackState(saberCpuReadiness,
                                                            saberGpuAdoptionFailed),
    };
}

inline const char* dojoRoomAssetStateName(DojoRoomAssetState state) {
    switch (state) {
        case DojoRoomAssetState::Adopted: return "adopted";
        case DojoRoomAssetState::ProceduralRequested: return "procedural-requested";
        case DojoRoomAssetState::MissingFallback: return "missing-fallback";
        case DojoRoomAssetState::LoadFailedFallback: return "load-failed-fallback";
        case DojoRoomAssetState::NonRenderableFallback: return "non-renderable-fallback";
        case DojoRoomAssetState::ProceduralFallback: return "procedural-fallback";
        case DojoRoomAssetState::GpuAdoptionFallback: return "gpu-adoption-fallback";
    }
    return "unknown";
}

inline const char* dojoSaberAssetStateName(DojoSaberAssetState state) {
    switch (state) {
        case DojoSaberAssetState::Adopted: return "adopted";
        case DojoSaberAssetState::MissingFallback: return "missing-fallback";
        case DojoSaberAssetState::LoadFailedFallback: return "load-failed-fallback";
        case DojoSaberAssetState::NonRenderableFallback: return "non-renderable-fallback";
        case DojoSaberAssetState::ProceduralFallback: return "procedural-fallback";
        case DojoSaberAssetState::GpuAdoptionFallback: return "gpu-adoption-fallback";
    }
    return "unknown";
}

// HUD vocabulary is intentionally shorter than durable/context vocabulary:
// fixed overlays must name every fallback without truncation.
inline const char* dojoRoomAssetDisplayName(DojoRoomAssetState state) {
    switch (state) {
        case DojoRoomAssetState::Adopted: return "GLTF";
        case DojoRoomAssetState::ProceduralRequested: return "PROC";
        case DojoRoomAssetState::MissingFallback: return "MISSING";
        case DojoRoomAssetState::LoadFailedFallback: return "LOAD FAIL";
        case DojoRoomAssetState::NonRenderableFallback: return "INVALID";
        case DojoRoomAssetState::ProceduralFallback: return "PROC FALLBACK";
        case DojoRoomAssetState::GpuAdoptionFallback: return "GPU FAIL";
    }
    return "UNKNOWN";
}

inline const char* dojoSaberAssetDisplayName(DojoSaberAssetState state) {
    switch (state) {
        case DojoSaberAssetState::Adopted: return "GLTF";
        case DojoSaberAssetState::MissingFallback: return "MISSING";
        case DojoSaberAssetState::LoadFailedFallback: return "LOAD FAIL";
        case DojoSaberAssetState::NonRenderableFallback: return "INVALID";
        case DojoSaberAssetState::ProceduralFallback: return "PROC FALLBACK";
        case DojoSaberAssetState::GpuAdoptionFallback: return "GPU FAIL";
    }
    return "UNKNOWN";
}

// A requested procedural room is intentional desktop-preview configuration,
// not an adoption fault. Every other non-adopted state is a fallback an
// operator should be able to distinguish from authored content.
inline bool dojoSceneAssetStatusHasFallback(const DojoSceneAssetStatus& status) {
    const bool roomFallback = status.room != DojoRoomAssetState::Adopted &&
                              status.room != DojoRoomAssetState::ProceduralRequested;
    return roomFallback || status.saber != DojoSaberAssetState::Adopted;
}

// Fixed-buffer presentation summary of the immutable startup result. Returning
// false prevents truncated provenance from reaching the optional HUD.
inline bool formatDojoSceneAssetStatus(const DojoSceneAssetStatus& status,
                                       char* out, std::size_t outSize) {
    if (out == nullptr || outSize == 0) return false;
    const int written = std::snprintf(out, outSize, "SCENE ROOM:%s SABER:%s",
                                      dojoRoomAssetDisplayName(status.room),
                                      dojoSaberAssetDisplayName(status.saber));
    return written >= 0 && static_cast<std::size_t>(written) < outSize;
}

}  // namespace mdojo
