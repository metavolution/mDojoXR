#pragma once
//
// mgfx/scene/AssetCapabilityReport.h — claimed-vs-extracted feature audit.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// Each loader publishes two capability reports:
//
//   * `staticCapabilities()`   — "what this loader CAN extract from any file"
//   * `extractedCapabilities()` — "what this loader DID extract from THIS file"
//                                  (returned as part of FormatLoadOutcome)
//
// AssetCapabilityGate compares them and emits one LOG_WARN per (feature,
// asset) pair where:
//
//   gate-rule:  staticCapabilities.X = false   AND
//               extractedCapabilities.X = true
//
// i.e. the loader UNDER-CLAIMED a capability — the file proves the loader
// supports it, but the loader's static manifest says it doesn't. This is a
// drift signal: someone added an extractor but forgot to flip the static
// claim. The legacy code calls this the *under-claim direction*; the
// opposite direction (claim-but-fail-to-extract) is just normal "this
// asset doesn't use that feature" and we don't warn on it.
//
// Why a fixed bool table instead of a bitmask?
//   The table is small enough (~20 fields) that a struct of bools is
//   self-documenting at the call site (`r.hasNormalMaps = true;`) and
//   integrates with the FieldEntry constexpr table for one-line iteration.
//   A bitmask would save a few bytes but lose the named-field UX.
// ───────────────────────────────────────────────────────────────────────────

#include <cstddef>
#include <string_view>

namespace mgfx::scene {

// ─── The capability table ────────────────────────────────────────────────
// Order is *reference order*, not stability — adding a new bool is fine,
// but reordering breaks the FieldEntry table below (compile-time error if
// the offsets stop matching).
struct AssetCapabilityReport {
    // Geometry
    bool hasIndexedMeshes      = false;
    bool hasVertexNormals      = false;
    bool hasVertexTangents     = false;
    bool hasVertexUVs          = false;
    bool hasVertexColors       = false;   // glTF COLOR_0 / USD displayColor

    // Materials — PBR factors
    bool hasPBRMetallicRoughness = false;
    bool hasEmissive             = false;

    // Materials — texture slots
    bool hasBaseColorTexture          = false;
    bool hasMetallicRoughnessTexture  = false;
    bool hasNormalTexture             = false;
    bool hasOcclusionTexture          = false;
    bool hasEmissiveTexture           = false;

    // Materials — alpha & surface
    bool hasAlphaMaskCutoff   = false;
    bool hasAlphaBlend        = false;
    bool hasDoubleSided       = false;
    bool hasUnlit             = false;

    // Materials — KHR extensions
    bool hasIor               = false;
    bool hasTransmission      = false;
    bool hasClearcoat         = false;
    bool hasIridescence       = false;
    bool hasEmissiveStrength  = false;
    bool hasSpecular          = false;
    bool hasSheen             = false;
    bool hasAnisotropy        = false;
    bool hasVolume            = false;

    // Lights
    bool hasDirectionalLights = false;
    bool hasPointLights       = false;
    bool hasSpotLights        = false;
    bool hasAreaLights        = false;

    // Embedded data
    bool hasEmbeddedTextures  = false;     // GLB internal images / USDZ archive

    // Geometry instancing (EXT_mesh_gpu_instancing in glTF; UsdGeomPointInstancer
    // in USD — USD path is a future slice). At least one node carried per-
    // instance TRS arrays the loader translated into Scene::SceneObject's
    // instanceTransforms vector.
    bool hasGpuInstancing     = false;
};

// ─── Field reflection table ──────────────────────────────────────────────
// One entry per bool in AssetCapabilityReport. Used by AssetCapabilityGate
// to iterate fields without macros, and by future telemetry sinks to dump
// the report as a flat key/value list.
struct CapabilityFieldEntry {
    std::string_view name;                // human-readable
    bool AssetCapabilityReport::* field;  // member pointer
};

// Constexpr table — must be edited in lockstep with AssetCapabilityReport.
inline constexpr CapabilityFieldEntry kCapabilityFields[] = {
    {"hasIndexedMeshes",            &AssetCapabilityReport::hasIndexedMeshes},
    {"hasVertexNormals",            &AssetCapabilityReport::hasVertexNormals},
    {"hasVertexTangents",           &AssetCapabilityReport::hasVertexTangents},
    {"hasVertexUVs",                &AssetCapabilityReport::hasVertexUVs},
    {"hasVertexColors",             &AssetCapabilityReport::hasVertexColors},
    {"hasPBRMetallicRoughness",     &AssetCapabilityReport::hasPBRMetallicRoughness},
    {"hasEmissive",                 &AssetCapabilityReport::hasEmissive},
    {"hasBaseColorTexture",         &AssetCapabilityReport::hasBaseColorTexture},
    {"hasMetallicRoughnessTexture", &AssetCapabilityReport::hasMetallicRoughnessTexture},
    {"hasNormalTexture",            &AssetCapabilityReport::hasNormalTexture},
    {"hasOcclusionTexture",         &AssetCapabilityReport::hasOcclusionTexture},
    {"hasEmissiveTexture",          &AssetCapabilityReport::hasEmissiveTexture},
    {"hasAlphaMaskCutoff",          &AssetCapabilityReport::hasAlphaMaskCutoff},
    {"hasAlphaBlend",               &AssetCapabilityReport::hasAlphaBlend},
    {"hasDoubleSided",              &AssetCapabilityReport::hasDoubleSided},
    {"hasUnlit",                    &AssetCapabilityReport::hasUnlit},
    {"hasIor",                      &AssetCapabilityReport::hasIor},
    {"hasTransmission",             &AssetCapabilityReport::hasTransmission},
    {"hasClearcoat",                &AssetCapabilityReport::hasClearcoat},
    {"hasIridescence",              &AssetCapabilityReport::hasIridescence},
    {"hasEmissiveStrength",         &AssetCapabilityReport::hasEmissiveStrength},
    {"hasSpecular",                 &AssetCapabilityReport::hasSpecular},
    {"hasSheen",                    &AssetCapabilityReport::hasSheen},
    {"hasAnisotropy",               &AssetCapabilityReport::hasAnisotropy},
    {"hasVolume",                   &AssetCapabilityReport::hasVolume},
    {"hasDirectionalLights",        &AssetCapabilityReport::hasDirectionalLights},
    {"hasPointLights",              &AssetCapabilityReport::hasPointLights},
    {"hasSpotLights",               &AssetCapabilityReport::hasSpotLights},
    {"hasAreaLights",               &AssetCapabilityReport::hasAreaLights},
    {"hasEmbeddedTextures",         &AssetCapabilityReport::hasEmbeddedTextures},
    {"hasGpuInstancing",            &AssetCapabilityReport::hasGpuInstancing},
};

inline constexpr std::size_t kCapabilityFieldCount =
    sizeof(kCapabilityFields) / sizeof(kCapabilityFields[0]);

// ─── Gate ────────────────────────────────────────────────────────────────
// Iterate kCapabilityFields, find under-claims (extracted=true && static=false),
// emit one LOG_WARN per (feature, asset) via mgfx::log under tag "CAPABILITY".
// Returns the count of under-claims found (0 = clean).
//
// Contract: always called *exactly once* per asset load, by
// UniversalAssetLoader::finalizeValidatedResult after the loader returns.
struct AssetCapabilityGate {
    static std::size_t check(std::string_view loaderName,
                             std::string_view assetPath,
                             const AssetCapabilityReport& staticCaps,
                             const AssetCapabilityReport& extractedCaps);
};

}  // namespace mgfx::scene
