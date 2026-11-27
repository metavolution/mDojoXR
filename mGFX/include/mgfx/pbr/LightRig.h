#pragma once
//
// mgfx/pbr/LightRig.h — named, intent-rich LightSourceRegistry factories
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — what a LightRig *is*
// ─────────────────────────────────────────────────────────────────────────────
//
// `LightRig` is the lighting analogue of `pbr::preset::` for materials: a
// one-call factory that returns a fully-populated `LightSourceRegistry` for a
// named photographic or environmental lighting scenario:
//
//     engine.setLights(pbr::rig::studioThreePoint());
//     engine.setLights(pbr::rig::daytimeSun(schedule.sunEmissionDir()));
//
// Each factory:
//   * returns a *complete* registry — ready to pass directly to setLights().
//     To layer scene-authored lights on top, merge afterward:
//
//         auto reg = pbr::rig::studioThreePoint();
//         reg.merge(scene.lights);    // scene lights fill remaining slots
//         engine.setLights(reg);
//
//   * exercises a distinct LightKind (or combination) so the library doubles
//     as a render-quality canary for each light path.
//
//   * carries provenance comments explaining the artistic or physical
//     rationale for each radiance/colour/cone choice.
//
// SLOT CONVENTION
// ───────────────
// For rigs with a Directional key light, that light occupies slot 0.
// Engine_Shadow.cpp's PSSM cascade fires automatically for any slot-0
// Directional light (it checks kind == Directional, NOT the castsShadow flag).
// Do NOT set castsShadow = true on a slot-0 Directional — that would also
// claim an atlas tile in assignShadowAtlasTiles, wasting one of the 4 atlas
// quadrants on a redundant shadow map alongside the PSSM cascade.
//
// For rigs with no Directional (candlelitRoom, warehouseSpots), slot 0 is a
// Point or Spot light. PSSM then returns identity matrices (no cascade shadow),
// which is correct — these rigs are interior/industrial, not sun-lit outdoor.
// Spot lights get per-spot atlas tiles when castsShadow = true.
//
// DIRECTION CONVENTION  (LightDescriptor::positionOrDirection for Directional)
// ───────────────────────────────────────────────────────────────────────────
// Stores the *emission direction* — the direction light rays travel from the
// source toward the scene. Light.cpp::packOne() negates it before upload, so
// the shader receives `L = −emissionDir = "toward the light"` as required by
// the Cook-Torrance BRDF (dot(N, L) must be positive for a lit fragment).
//
// Right-handed +Y-up convention: camera looks along −Z; +X is right.
// A sun overhead emitting straight down → emissionDir = (0, −1, 0).
//
// RADIANCE SCALE
// ──────────────
// The engine is HDR (RGBA16F offscreen, bloom-capable). Relative scale:
//   ≤0.1    deep night, moonlight, dim fill
//   0.1–1   interior ambient, candles, fill lights
//   1–4     key light, indoor floods
//   4–12    outdoor sun (bloom-eligible at default exposure)
// No physical-unit mapping — these are artistic scalars into the BRDF.
//
// ─────────────────────────────────────────────────────────────────────────────
//
// References:
//   Blain, "Complete Guide to Blender Graphics" §8 — three-point lighting
//   Filament documentation §8.4 — punctual light intensity, falloff model
//   glTF KHR_lights_punctual — directional/point/spot conventions
//   Reinhard & Devlin 2005 — luminance adaptation, artistic scale rationale
//   Planckian locus (CIE 1931) — candle (~1900 K) colour approximation
//

#include "Light.h"
#include "../math/Types.h"

#include <glm/geometric.hpp>   // glm::normalize

namespace mgfx::pbr::rig {

// ─── studioThreePoint ─────────────────────────────────────────────────────
// Classic cinematography three-point setup: all Directional, no falloff.
// Designed for tight product or character shots with the camera at −Z.
//
// Slot 0 — Key   : upper-left-front (45° up, 45° left, Rembrandt position)
//                  Warm tungsten. Primary shadow caster.
// Slot 1 — Fill  : right side, low angle (1/3 key radiance)
//                  Cool-neutral. Opens shadow without competing with key.
// Slot 2 — Rim   : behind upper-right
//                  Cool blue. Separates subject; silhouette edge pop.
//
// Radiance ratio 2.5 : 0.8 : 1.5 follows the common "1 : 0.5 : 0.75 fill"
// recipe adjusted for the HDR tonemapper (Hejl/ACES expose a bit dark at
// exact 1:0.5 without HDR headroom).
inline LightSourceRegistry studioThreePoint() noexcept {
    // Key: conceptual source at (−1, +1, +1) → emission toward (+1, −1, −1)
    LightDescriptor key{};
    key.kind                = LightKind::Directional;
    key.positionOrDirection  = glm::normalize(math::vec3( 1.0f, -1.0f, -1.0f));
    key.color               = math::vec3(1.00f, 0.95f, 0.88f);  // warm tungsten
    key.radiance            = 2.5f;
    key.isStatic            = true;
    key.label               = "key_light";

    // Fill: source at (+1.5, +0.5, +1.0) → emission toward (−1.5, −0.5, −1.0)
    LightDescriptor fill{};
    fill.kind                = LightKind::Directional;
    fill.positionOrDirection  = glm::normalize(math::vec3(-1.5f, -0.5f, -1.0f));
    fill.color               = math::vec3(0.90f, 0.95f, 1.00f);  // cool-neutral
    fill.radiance            = 0.8f;
    fill.isStatic            = true;
    fill.label               = "fill_light";

    // Rim: source at (−0.5, +1.2, −1.5) → emission toward (+0.5, −1.2, +1.5)
    LightDescriptor rim{};
    rim.kind                = LightKind::Directional;
    rim.positionOrDirection  = glm::normalize(math::vec3( 0.5f, -1.2f,  1.5f));
    rim.color               = math::vec3(0.80f, 0.88f, 1.00f);  // cool blue edge
    rim.radiance            = 1.5f;
    rim.isStatic            = true;
    rim.label               = "rim_light";

    LightSourceRegistry      reg{};
    const LightDescriptor lights[] = { key, fill, rim };
    reg.merge(lights);
    return reg;
}

// ─── daytimeSun ───────────────────────────────────────────────────────────
// Single directional sun in slot 0. The PSSM cascade fires automatically
// for any slot-0 Directional — castsShadow is left false to avoid also
// claiming an atlas tile for the same light. The IBL irradiance cube
// provides the diffuse sky contribution — no fill-hack second light needed.
//
// `emissionDir` is the direction light rays travel (source → scene).
// Callers driving this from a SkySchedule pass the schedule's computed
// sun-emission direction directly:
//
//     engine.setLights(pbr::rig::daytimeSun(
//         glm::normalize(math::vec3(sinAz * cosEl, -sinEl, cosAz * cosEl))));
//
// Radiance 8.0 places the sun in HDR territory; bloom fires at default
// exposure on lit surfaces, matching outdoor over-exposure behaviour.
//
// The no-argument overload sets a plausible midday direction (slightly
// south-west, 50° elevation) for quick prototyping.
inline LightSourceRegistry daytimeSun(const math::vec3& emissionDir) noexcept {
    LightDescriptor sun{};
    sun.kind                = LightKind::Directional;
    sun.positionOrDirection  = glm::normalize(emissionDir);
    sun.color               = math::vec3(1.00f, 0.96f, 0.88f);  // warm noon white
    sun.radiance            = 8.0f;
    sun.castsShadow         = false;  // PSSM fires for slot-0 Directional automatically
    sun.isStatic            = false;  // direction varies with SkySchedule
    sun.label               = "sun";

    LightSourceRegistry      reg{};
    const LightDescriptor lights[] = { sun };
    reg.merge(lights);
    return reg;
}

// No-argument overload: fixed south-southwest direction, ~50° elevation.
// Pre-normalized to avoid a <cmath> dependency in the header.
// Conceptual source position: (+0.3, +0.8, +0.5) → emission toward (−0.3, −0.8, −0.5).
inline LightSourceRegistry daytimeSun() noexcept {
    return daytimeSun(glm::normalize(math::vec3(-0.30f, -0.80f, -0.50f)));
}

// ─── moonlitNight ─────────────────────────────────────────────────────────
// Faint directional moon in slot 0. Radiance 0.06 is roughly 1:130 of the
// daytime preset (moon : sun ≈ 1:400 000 physically; artistic scenes compress
// to ~1:100–200 for visual readability at reasonable exposure). The cool
// silver tint matches the ~4100 K correlated colour temperature of reflected
// sunlight off the lunar regolith.
//
// Night scenes are intentionally dark — emissive surfaces (windows, fire,
// neon) should supply the scene's readable luminance. The IBL irradiance cube
// carries a matching dark-blue sky ambient.
inline LightSourceRegistry moonlitNight() noexcept {
    // Moon low in the west: emission downward and slightly west.
    LightDescriptor moon{};
    moon.kind                = LightKind::Directional;
    moon.positionOrDirection  = glm::normalize(math::vec3( 0.30f, -1.00f, 0.20f));
    moon.color               = math::vec3(0.85f, 0.90f, 1.00f);  // cool silver
    moon.radiance            = 0.06f;
    moon.castsShadow         = false;  // PSSM fires for slot-0 Directional automatically
    moon.isStatic            = true;
    moon.label               = "moon";

    LightSourceRegistry      reg{};
    const LightDescriptor lights[] = { moon };
    reg.merge(lights);
    return reg;
}

// ─── candlelitRoom ────────────────────────────────────────────────────────
// Three warm Point lights at equilateral triangle positions in the XZ plane,
// centred on `center`. Models close-range candlelight or floor-standing
// practical lamps in a cozy interior.
//
// Colour (1.0, 0.50, 0.10): approximate spectral peak of a ~1900 K blackbody
// (planckian locus at 1900 K, normalised to the CIE red primary). Candle
// flames occupy the 600–700 nm peak — distinctly amber/orange, not yellow.
//
// Radiance 0.8, range 4 m, inverse-square falloff: surfaces further than ~2 m
// receive < 0.1 contribution — near-dark. Correct; walls and IBL provide
// the soft reflected fill that makes candlelit rooms look warm, not black.
inline LightSourceRegistry candlelitRoom(const math::vec3& center) noexcept {
    // Equilateral triangle in XZ, circumradius 1.5 m.
    const math::vec3 offsets[3] = {
        {  1.50f, 0.0f,  0.00f },
        { -0.75f, 0.0f,  1.30f },
        { -0.75f, 0.0f, -1.30f },
    };

    LightDescriptor candles[3];
    for (int i = 0; i < 3; ++i) {
        candles[i].kind                = LightKind::Point;
        candles[i].positionOrDirection  = center + offsets[i];
        candles[i].color               = math::vec3(1.0f, 0.50f, 0.10f);  // amber
        candles[i].radiance            = 0.8f;
        candles[i].rangeMeters         = 4.0f;
        candles[i].falloffExponent     = 2.0f;  // inverse-square
        candles[i].isStatic            = true;
        candles[i].label               = "candle";
    }

    LightSourceRegistry reg{};
    reg.merge(candles);
    return reg;
}

// ─── warehouseSpots ───────────────────────────────────────────────────────
// Four Spot lights in a 2×2 overhead grid pointing straight down (−Y).
// Models factory / warehouse / stage overhead flooding: hard-edged cones,
// high intensity, long range.
//
// Inner / outer cones 15° / 30°: clear penumbra ring between the saturated
// centre pool and the falloff fringe — characteristic of industrial reflector
// or Fresnel flood fixtures. Radiance 5.0 at 15 m range is glary up close
// (appropriate for a large industrial space where subjects move at distance).
//
// Colour (0.95, 0.95, 1.0) is "cool white" fluorescent / metal-halide,
// noticeably different from tungsten (warm) or noon sun (warm-neutral).
//
// `floorCenter` is the world position on the floor beneath the grid centre.
// `spacing` is the grid inter-light distance in metres (default 4 m).
// `height` is the fixture elevation above floorCenter.y in metres (default 6 m).
inline LightSourceRegistry warehouseSpots(const math::vec3& floorCenter,
                                           float spacing = 4.0f,
                                           float height  = 6.0f) noexcept {
    const float cx = floorCenter.x;
    const float cy = floorCenter.y + height;
    const float cz = floorCenter.z;
    const float s  = spacing * 0.5f;

    // 2×2 grid: NW, NE, SW, SE in the XZ plane
    const math::vec3 positions[4] = {
        { cx - s, cy, cz - s },
        { cx + s, cy, cz - s },
        { cx - s, cy, cz + s },
        { cx + s, cy, cz + s },
    };

    LightDescriptor spots[4];
    for (int i = 0; i < 4; ++i) {
        spots[i].kind                = LightKind::Spot;
        spots[i].positionOrDirection  = positions[i];
        spots[i].spotDirection       = math::vec3(0.0f, -1.0f, 0.0f);  // straight down
        spots[i].color               = math::vec3(0.95f, 0.95f, 1.00f);  // cool white
        spots[i].radiance            = 5.0f;
        spots[i].innerConeRadians    = math::radians(15.0f);
        spots[i].outerConeRadians    = math::radians(30.0f);
        spots[i].rangeMeters         = 15.0f;
        spots[i].falloffExponent     = 2.0f;
        spots[i].castsShadow         = true;  // atlas tile: per-spot perspective shadow map
        spots[i].isStatic            = true;
        spots[i].label               = "warehouse_spot";
    }

    LightSourceRegistry reg{};
    reg.merge(spots);
    return reg;
}

}  // namespace mgfx::pbr::rig
