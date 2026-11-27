#pragma once
//
// mgfx/pbr/Light.h — LightDescriptor, LightKind, LightSourceRegistry (16 slots)
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — what each light kind contributes to the BRDF
// ─────────────────────────────────────────────────────────────────────────────
//
// The BRDF expects, per fragment, a *direction toward the light* (L) and a
// *radiance arriving from that direction* (Li). Each LightKind is a recipe
// for producing those two quantities from per-light authoring values:
//
//   Directional    L = -dir              (parallel rays — sun, moon)
//                  Li = color × radiance
//
//   Point          L = normalize(P - x)  (radial)
//                  Li = (color × radiance) / fall(d)
//                  fall(d) = d^falloff (2.0 = physical inverse-square)
//
//   Spot           L = normalize(P - x)
//                  Li = pointFalloff × cone(angleTo(spotDir))
//                  cone() = smoothstep(outer..inner) on cos(angle)
//
//   AreaRect /     L = direction to closest point on the lit shape
//   AreaDisk       Li = lambertian-shaped "soft" arrival
//                  (sampled per fragment via a representative-point trick;
//                   exact integral lives in shaders/lib/area.glsl later)
//
// Sentinel discipline applies here too: a slot whose `kind == None` packs
// to a `kind` field that the shader skips with a uniform-control branch
// (which doesn't diverge — same value for all threads in a workgroup).
//
// We keep the registry size at **16 slots**, the same as the original
// engine. Why 16? Empirically it covers every preset in the JSON library
// (sun + key + fill + rim + 4×accent + 8 spare) without spilling into a
// secondary loop. If you need more lights, you want clustered/Forward+
// shading, not a bigger uniform array.
//
// ─────────────────────────────────────────────────────────────────────────────
//
// References:
//   glTF KHR_lights_punctual                — the directional/point/spot model
//   "Real Shading in Unreal Engine 4", Karis — area light approximations
//   docu/rendering-materials-lighting-explained.md (original)
//
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>

#include "../math/Types.h"

namespace mgfx::pbr {

// ─────────────────────────────────────────────────────────────────────────────
// LightKind — sentinel-style enum. Stored as `int` in the GPU UBO so the
// shader can do a single `if (kind != None) { ... }` per fragment.
// ─────────────────────────────────────────────────────────────────────────────
enum class LightKind : std::int32_t {
    None        = -1,  // slot empty / removed
    Directional = 0,
    Point       = 1,
    Spot        = 2,
    AreaRect    = 3,
    AreaDisk    = 4,
};

// ─────────────────────────────────────────────────────────────────────────────
// LightDescriptor — what callers author. Translated to GPULightBlock at pack
// time. Fields not relevant to a given kind are still kept at their
// no-op identity values so a runtime "convert from Point to Spot" doesn't
// pick up garbage from previously-unused fields.
// ─────────────────────────────────────────────────────────────────────────────
struct LightDescriptor {
    LightKind kind = LightKind::None;

    // For Directional: direction (does not need to be normalized).
    // For Point/Spot/Area: world-space position.
    math::vec3 positionOrDirection = math::vec3(0.0f, -1.0f, 0.0f);

    // Linear-space tint. Default white. Magnitude is intensity-ish; the
    // separate `radiance` scalar is what you adjust to push it into HDR.
    math::vec3 color    = math::vec3(1.0f);
    float       radiance = 1.0f;

    // Spot only: cone direction + half-angles (radians). inner < outer.
    math::vec3 spotDirection      = math::vec3(0.0f, -1.0f, 0.0f);
    float       innerConeRadians  = 0.1f;
    float       outerConeRadians  = 0.3f;

    // Point/Spot: range cutoff in metres (0 disables). Beyond this the
    // light contributes nothing — saves BRDF evals on distant fragments.
    float rangeMeters    = 0.0f;
    float falloffExponent = 2.0f;  // 2.0 = inverse-square; 1.0 = linear

    // Area lights: orthonormal frame on the emitting shape + dimensions.
    math::vec3 rightVector = math::vec3(1.0f, 0.0f, 0.0f);
    math::vec3 upVector    = math::vec3(0.0f, 0.0f, 1.0f);
    float       width  = 1.0f;
    float       height = 1.0f;  // for Disk: width = diameter, height ignored

    // Bookkeeping. `isStatic` survives clearDynamic() calls — used for
    // scene-authored lights that outlive transient VFX glow lights.
    bool        isStatic = false;
    std::string label;

    // Phase 3.2: hint that the engine should claim a multi-light shadow
    // atlas tile for this light. The engine assigns tiles round-robin
    // across the registry; up to `kMaxShadowedLights` lights with this
    // flag get a tile (others silently fall through to "no shadow"). The
    // first directional light (slot 0) is normally cascaded instead — set
    // this flag explicitly if you want it to ALSO push into the atlas.
    // Note: in `merge()`, this flag is NOT automatically deduced or
    // mutated; callers must explicitly author `castsShadow = true` on the
    // descriptors they pass in if they want atlas shadow allocation.
    bool        castsShadow = false;
};

// A finite color and radiance can still overflow when multiplied. Keep the
// whole light dark in that case so no non-finite radiance reaches shaders.
[[nodiscard]] inline math::vec3 safeLightColorRadiance(const LightDescriptor& light) noexcept {
    const bool colorFinite = std::isfinite(light.color.x) && std::isfinite(light.color.y) &&
                             std::isfinite(light.color.z);
    const math::vec3 color = colorFinite ? light.color : math::vec3(0.0f);
    const float radiance = std::isfinite(light.radiance) ? std::max(0.0f, light.radiance) : 0.0f;
    const math::vec3 product = color * radiance;
    return std::isfinite(product.x) && std::isfinite(product.y) && std::isfinite(product.z)
        ? product : math::vec3(0.0f);
}

inline constexpr std::uint32_t kMaxActiveLights          = 4096;

// Sentinel float written into `GPULightBlock::areaUp.w` for a light that
// claims no atlas tile. mesh.frag treats `< 0.0` as "no shadow sampling".
inline constexpr float         kInvalidShadowAtlasIndexF = -1.0f;

// ─── Per-View: GPULight + LightsBlock ─────────────────────────────────────
// One light = 6 × vec4 = 96 bytes (canonical layout).
struct GPULightBlock {
    math::vec4 positionKind;    // xyz=pos(Pt/Spot)/dir(Dir), w=kind sentinel
                                 // (-1=None, 0=Dir, 1=Pt, 2=Spot, 3=Rect, 4=Disk)
    math::vec4 colorRadiance;   // rgb=color*radiance, a=falloffExp (mirrored in auxiliary.z)
    math::vec4 spotParams;      // xyz=spotDir, w=cos(innerCone)
    math::vec4 auxiliary;       // x=cos(outerCone), y=range, z=falloffExp, w=areaWidth
    math::vec4 areaRight;       // xyz=area right, w=areaHeight
    math::vec4 areaUp;          // xyz=area up,    w=shadowAtlasIndex (Phase 3.2)
                                 //   <0 = light casts no shadow / claims no tile
                                 //   0..kMaxShadowedLights-1 = atlas tile index
};
static_assert(sizeof(GPULightBlock) == 96, "GPULightBlock std140 drift");

struct LightsBlock {
    std::uint32_t activeCount;  // occupied slot span [0..activeCount); empty interior slots stay kind=-1
    std::uint32_t _pad0;
    std::uint32_t _pad1;
    std::uint32_t _pad2;
    GPULightBlock lights[kMaxActiveLights];
};
static_assert(sizeof(LightsBlock) == 16 + 96 * kMaxActiveLights,
              "LightsBlock std140 drift");

// ─────────────────────────────────────────────────────────────────────────────
// LightSourceRegistry — a fixed-capacity, slot-stable set of lights.
//
// "Slot-stable" means: once a descriptor is in slot i, it stays in slot i
// until removed. We never compact. The shader iterates every slot and
// trusts the `kind == None` sentinel to filter empties. Slot stability
// matters because shadow-map textures are addressed by slot index, and
// re-shuffling them would invalidate every shadow.
// ─────────────────────────────────────────────────────────────────────────────
inline constexpr std::size_t kMaxLightSlots = 4096;

// Registry capacity and GPU array dimension must agree; both are 16.
static_assert(kMaxLightSlots == kMaxActiveLights,
              "kMaxLightSlots / kMaxActiveLights mismatch — update one of them");

inline math::vec3 safeNormalizeLightVector(const math::vec3& v,
                                           const math::vec3& fallback) noexcept {
    const float lenSq = v.x * v.x + v.y * v.y + v.z * v.z;
    if (!(lenSq > 1e-8f) || !(lenSq < 1e30f)) {
        return fallback;
    }
    const float invLen = 1.0f / std::sqrt(lenSq);
    return math::vec3(v.x * invLen, v.y * invLen, v.z * invLen);
}

struct LightRegistrySnapshot {
    std::uint32_t activeCount = 0;
    std::uint32_t occupiedSlotSpan = 0;
    std::uint32_t capacity = static_cast<std::uint32_t>(kMaxLightSlots);
};

struct LightSourceRegistry {
    std::array<LightDescriptor, kMaxLightSlots> slots{};
    std::uint32_t activeCount = 0;  // updated on add/remove

    // Returns the high-water slot span [0 .. occupiedSpan()), i.e. 1 + the
    // highest slot index whose kind != LightKind::None, or 0 when all slots
    // are empty. Shaders iterate `0 .. inLights.activeCount` and skip slots
    // where `kind < 0`, so `occupiedSpan()` / `occupiedSlotSpan()` is both the
    // exact shader loop bound and the minimal prefix length needed for CPU
    // packing and SSBO upload.
    [[nodiscard]] std::uint32_t occupiedSpan() const noexcept;
    [[nodiscard]] std::uint32_t occupiedSlotSpan() const noexcept;

    [[nodiscard]] LightRegistrySnapshot snapshot() const noexcept;

    // Pack one slot using the same authority as pack(), useful for incremental
    // host-buffer updates when only the active prefix needs writing.
    [[nodiscard]] static GPULightBlock packSlot(const LightDescriptor& d) noexcept;

    // Pack all slots into GPULightBlock records ready for the GPU UBO.
    // The Engine overwrites GPULightBlock::areaUp.w with the shadow-atlas
    // tile index after calling assignShadowAtlasTiles(); every other field
    // is authoritative here — there is no secondary translation step.
    std::array<GPULightBlock, kMaxLightSlots> pack() const;
    // Same packing authority, writing into caller-owned persistent storage.
    void packInto(std::span<GPULightBlock, kMaxLightSlots> out) const;
    // Pack only the prefix [0 .. min(spanCount, out.size(), kMaxLightSlots)).
    void packSpanInto(std::span<GPULightBlock> out,
                      std::uint32_t spanCount) const noexcept;

    // Append `src` lights into the first available `kind == None` slots,
    // preserving slot-stability for already-occupied slots. Stops silently
    // when all 16 slots are claimed; returns the number actually inserted.
    //
    // Canonical use after `engine.adopt(scene)`:
    //
    //     pbr::LightSourceRegistry reg{};
    //     // ... seed any caller-authored slots here ...
    //     reg.merge(handle.lights);
    //     engine.setLights(reg);
    //
    // The directly-compatible signature lets `SceneHandle::lights`
    // (`std::vector<LightDescriptor>`) be passed without translation.
    std::uint32_t merge(std::span<const LightDescriptor> src) noexcept;
};

}  // namespace mgfx::pbr
