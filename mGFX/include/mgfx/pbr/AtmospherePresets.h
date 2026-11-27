#pragma once
//
// mgfx/pbr/AtmospherePresets.h — named, intent-rich pbr::Atmosphere factories
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — what this header *is*
// ─────────────────────────────────────────────────────────────────────────────
//
// `Atmosphere` carries 16+ tunables (3 tints, world radiance, 3-channel
// celestial trio, aurora envelope, galactic-band geometry, vignette, pulse).
// Authoring one by hand at every call site turns scenes into walls of magic
// numbers — exactly the symptom that `MaterialPresets.h` solves on the
// material side. This header is the symmetric companion: a curated set of
// one-line factories that read as *intent*, not arithmetic:
//
//     engine.setAtmosphere(pbr::atmosphere::auroralNight());
//     engine.setAtmosphere(pbr::atmosphere::goldenHour());
//
// Each preset:
//   * sets only the fields that *intentionally* diverge from the
//     `Atmosphere{}` identity defaults (P1 sentinel discipline). Reading
//     a preset body answers "what makes this sky that sky?" by inspection.
//   * exercises a distinct combination of subsystems (gradient only,
//     gradient + stars, gradient + aurora, full Phase-4 night, off-Earth)
//     so the library doubles as a visual-test corpus for the IBL bake +
//     analytical-sky path.
//   * is provenance-commented one line above the body — sky tints come
//     from atmospheric optics references (Rayleigh blue at zenith,
//     Mie-driven warm horizon at low sun angles), aurora colour from
//     OII/N₂⁺ emission lines, galactic tint from observed Milky Way core.
//
// Adding a preset is a pure additive header diff — no CMake change, no
// shader change, no descriptor change, no `Atmosphere` struct change.
//
// ─────────────────────────────────────────────────────────────────────────────
// COMPOSITION WITH `TimeOfDayConfig`
// ─────────────────────────────────────────────────────────────────────────────
//
// `TimeOfDay.h` interpolates between four canonical day points (midnight /
// dawn / noon / dusk) using cosine ease per segment. Presets here are
// *standalone moments* — point evaluations, not segment endpoints. Two
// natural composition patterns:
//
//   1. Use a preset directly:    `engine.setAtmosphere(atmosphere::stormDusk())`
//   2. Bend `TimeOfDayConfig`:   `cfg.midnight = atmosphere::auroralNight()`
//      then drive the day with `evaluateTimeOfDay(cfg, t)`. Off-Earth
//      day cycles ("Mars 24.6h day", "Lunar 14-Earth-day day") follow the
//      same pattern with `alienAfternoon()` or `lunarSurface()` swapped in.
//
// ─────────────────────────────────────────────────────────────────────────────
// SAMPLING NOTES — what to expect from `sampleAtmosphere`
// ─────────────────────────────────────────────────────────────────────────────
//
// Every preset returned here is finite (no NaN, no inf) for every input
// direction. `sampleAtmosphere(preset, dir)` returns a non-negative linear
// sRGB radiance triple; the magnitude depends on `worldRadiance` * tint.
// Below-horizon directions (`dir.y <= 0`) intentionally drop the celestial
// augments — the planet's mass occludes the lower celestial hemisphere; see
// `Atmosphere.h::sampleAtmosphere` for the rationale and tests/test_celestial.cpp
// for the invariant.
//
// IBL coupling: every preset feeds `Engine_IBL.cpp::bakeEnvCubes` through
// the standard `pbr::sampleAtmosphere` integrator, so reflections on metals
// + glass + iridescent surfaces *automatically* pick up stars, aurora, and
// the galactic core wherever those fields are non-zero. A polished mirror
// sphere under `auroralNight()` reflects the aurora curtain through the
// existing IBL split-sum path with no shader work — that's the substrate
// design paying off.
//
// ─────────────────────────────────────────────────────────────────────────────
//
// References:
//   Bruneton & Neyret 2008 — analytical sky scattering (horizon-to-zenith ramp)
//   IES "Sky Brightness Distribution" tables — overcast / clear-sky luminance
//   NASA APOD archive — colour calibration for galactic-core radiance
//   Mars Pathfinder MET data 1997 — butterscotch sky tint, blue-around-sun
//   Apollo 11 surface photography — lunar sky absolute black + horizon contrast
//
#include "Atmosphere.h"
#include "../math/Types.h"

namespace mgfx::pbr::atmosphere {

// ─── Canonical anchor: the engine default ─────────────────────────────────
// `Atmosphere{}` is itself a fully-rendered cool dawn-like gradient. This
// alias is here so demos can write `atmosphere::engineDefault()` instead of
// the bare `Atmosphere{}` and make the choice explicit in diffs.
inline Atmosphere engineDefault() noexcept {
    return Atmosphere{};
}

// ─── Bright noon, clear sky — Rayleigh-dominant midday ────────────────────
// Pale, slightly desaturated horizon (the optical thickness at the horizon
// scatters out the deep blue), saturated zenith blue, and a warm dry-earth
// ground tint. `worldRadiance = 8` pushes solar saturation into the
// tonemap roll-off the way real outdoor scenes do — without that lift the
// sky looks "indoor pastel".
inline Atmosphere noonClear() noexcept {
    Atmosphere a;
    a.horizonTint   = math::vec3(0.78f, 0.84f, 0.92f);
    a.zenithTint    = math::vec3(0.20f, 0.42f, 0.85f);
    a.groundTint    = math::vec3(0.22f, 0.20f, 0.16f);
    a.worldRadiance = 8.0f;
    return a;
}

// ─── Golden hour — warm low sun + cool zenith ─────────────────────────────
// Long Mie-scattering path through the lower atmosphere reddens the
// horizon; the zenith stays in deep Rayleigh blue because the sun no
// longer scatters strongly back to it. The contrast is the visual
// signature. Slight vignette darkens the corners — golden-hour
// photographs are typically shot wide-open with a falloff.
inline Atmosphere goldenHour() noexcept {
    Atmosphere a;
    a.horizonTint   = math::vec3(1.00f, 0.62f, 0.30f);
    a.zenithTint    = math::vec3(0.10f, 0.20f, 0.55f);
    a.groundTint    = math::vec3(0.18f, 0.13f, 0.09f);
    a.worldRadiance = 5.5f;
    a.vignette      = 0.25f;
    return a;
}

// ─── Dusk — the moment stars begin to emerge ──────────────────────────────
// Civil twilight: violet zenith (longer Rayleigh path = deeper blue
// transitioning to violet through human cone response), pink-orange
// horizon, faint low-density starfield ramping in. Useful as the
// dawn/dusk endpoint of a `TimeOfDayConfig` that wants a gentler hand-off
// to night than the engine default.
inline Atmosphere dusk() noexcept {
    Atmosphere a;
    a.horizonTint    = math::vec3(0.95f, 0.55f, 0.45f);
    a.zenithTint     = math::vec3(0.18f, 0.10f, 0.30f);
    a.groundTint     = math::vec3(0.10f, 0.08f, 0.07f);
    a.worldRadiance  = 1.8f;
    a.starDensity    = 0.10f;     // earliest visibility — magnitude < ~3 stars
    a.starBrightness = 1.5f;
    return a;
}

// ─── Astral night — dense starfield + galactic core ───────────────────────
// Bortle-1 sky equivalent: very low light pollution, the Milky Way ridge
// is overhead and obvious. No moon (no extra ambient lift). Galactic band
// tilted along the engine default `galacticBandNormal`. The star pulse
// rate is non-zero so an animated `pulse` parameter (driven by the
// engine's per-frame breathing) twinkles the stars subtly.
inline Atmosphere astralNight() noexcept {
    Atmosphere a;
    a.horizonTint      = math::vec3(0.04f, 0.05f, 0.10f);
    a.zenithTint       = math::vec3(0.01f, 0.01f, 0.04f);
    a.groundTint       = math::vec3(0.01f, 0.01f, 0.02f);
    a.worldRadiance    = 0.30f;
    a.starDensity      = 0.65f;
    a.starBrightness   = 5.5f;
    a.starTwinkleRate  = 0.8f;
    a.galacticStrength = 0.85f;
    // galacticTint + galacticBandNormal stay at engine defaults
    return a;
}

// ─── Auroral night — high-latitude winter sky ─────────────────────────────
// Polar latitude (e.g. Tromsø, Yellowknife): the aurora curtain fills the
// upper sky, stars visible behind it, galaxy partially washed by aurora
// glow. Aurora tint is the canonical OII 558 nm "auroral green" with a
// hint of the higher-altitude N₂⁺ red. Ground tint slightly cool to read
// as snow/ice under aurora-lit ambient.
inline Atmosphere auroralNight() noexcept {
    Atmosphere a;
    a.horizonTint      = math::vec3(0.05f, 0.07f, 0.11f);
    a.zenithTint       = math::vec3(0.01f, 0.02f, 0.05f);
    a.groundTint       = math::vec3(0.10f, 0.12f, 0.18f);
    a.worldRadiance    = 0.45f;
    a.starDensity      = 0.40f;
    a.starBrightness   = 4.0f;
    a.starTwinkleRate  = 0.6f;
    a.auroraStrength   = 1.4f;
    a.auroraTint       = math::vec3(0.18f, 1.00f, 0.42f);  // green-dominant
    a.auroraBandWidth  = 0.30f;
    a.galacticStrength = 0.40f;                             // partly washed
    return a;
}

// ─── Overcast — uniform diffuse white sky ─────────────────────────────────
// Heavy stratus cover: the sky reads as a near-uniform low-saturation
// gray because the cloud deck scatters every wavelength roughly equally.
// IES-9 overcast luminance ratio ≈ 3:1 zenith:horizon (the inverse of
// clear sky); we reflect that with a slightly brighter zenith. No
// celestial — clouds occlude.
inline Atmosphere overcast() noexcept {
    Atmosphere a;
    a.horizonTint   = math::vec3(0.55f, 0.57f, 0.60f);
    a.zenithTint    = math::vec3(0.72f, 0.74f, 0.78f);
    a.groundTint    = math::vec3(0.20f, 0.20f, 0.21f);
    a.worldRadiance = 2.5f;
    return a;
}

// ─── Storm dusk — pre-storm dramatic sky ──────────────────────────────────
// Heavy clouds in front of low sun: the horizon catches direct light and
// stays warm-orange while the zenith goes nearly black under storm cell.
// Strong vignette completes the "looking out from shelter" composition.
// No celestial — the storm cell occludes any high-altitude phenomena.
inline Atmosphere stormDusk() noexcept {
    Atmosphere a;
    a.horizonTint   = math::vec3(0.78f, 0.40f, 0.18f);
    a.zenithTint    = math::vec3(0.06f, 0.06f, 0.08f);
    a.groundTint    = math::vec3(0.08f, 0.07f, 0.06f);
    a.worldRadiance = 1.2f;
    a.vignette      = 0.55f;
    return a;
}

// ─── Alien afternoon — dust-loaded sky over a different planet ────────────
// Mars-ish: high airborne dust shifts the sky to butterscotch/orange,
// with a paradoxical *cool* halo around the sun (fine dust forward-
// scatters short wavelengths). Ground tint deep iron-oxide red. No
// celestial during day — the sun's there. Useful for any "this is not
// Earth" beat in a sci-fi scene.
inline Atmosphere alienAfternoon() noexcept {
    Atmosphere a;
    a.horizonTint   = math::vec3(0.72f, 0.45f, 0.20f);
    a.zenithTint    = math::vec3(0.50f, 0.28f, 0.12f);
    a.groundTint    = math::vec3(0.32f, 0.10f, 0.06f);
    a.worldRadiance = 4.0f;
    return a;
}

// ─── Lunar surface — vacuum sky, sun-up but stars visible ─────────────────
// No atmosphere → black sky in every direction the sun isn't, with stars
// fully visible regardless of solar elevation. Apollo 11 photography
// reference. Galactic band visible because no Mie scattering attenuates
// it. Tilt the band slightly off-horizon for a more dramatic framing
// than Earth's ecliptic-aligned default.
inline Atmosphere lunarSurface() noexcept {
    Atmosphere a;
    a.horizonTint        = math::vec3(0.0f, 0.0f, 0.0f);
    a.zenithTint         = math::vec3(0.0f, 0.0f, 0.0f);
    a.groundTint         = math::vec3(0.18f, 0.16f, 0.14f);   // regolith
    a.worldRadiance      = 1.0f;                              // sun direct, sky dark
    a.starDensity        = 0.85f;
    a.starBrightness     = 8.0f;                              // no atmospheric extinction
    a.starTwinkleRate    = 0.0f;                              // no atmosphere → no twinkle
    a.galacticStrength   = 1.0f;
    a.galacticBandNormal = glm::normalize(math::vec3(0.30f, 0.55f, 0.78f));
    return a;
}

// ─── Deep space — interstellar void with galactic core ────────────────────
// Reference frame outside any planetary atmosphere. Pure black ambient,
// stars in every direction (no horizon occlusion in the host model
// because the engine's hemisphere-clip on celestials is a planetary-mass
// concession; for a true space scene the caller can either accept the
// asymmetric lower hemisphere or rotate the camera so that "down" never
// points at it). Galactic core is the dominant light source.
inline Atmosphere deepSpace() noexcept {
    Atmosphere a;
    a.horizonTint        = math::vec3(0.0f, 0.0f, 0.0f);
    a.zenithTint         = math::vec3(0.0f, 0.0f, 0.0f);
    a.groundTint         = math::vec3(0.0f, 0.0f, 0.0f);
    a.worldRadiance      = 0.0f;
    a.starDensity        = 0.95f;
    a.starBrightness     = 6.0f;
    a.starTwinkleRate    = 0.0f;
    a.galacticStrength   = 1.4f;
    a.galacticTint       = math::vec3(1.00f, 0.92f, 0.78f);  // warm core
    a.galacticBandNormal = glm::normalize(math::vec3(0.0f, 0.0f, 1.0f));
    return a;
}

// ─── Preset registry — table-driven iteration for tools and tests ─────────
// Each entry pairs a stable name with a factory pointer. Editor surfaces,
// preset-picker UIs, and the test harness iterate this table instead of
// hard-coding the preset list — adding a new preset above only requires
// appending one row here.
struct AtmospherePresetEntry {
    const char*  name;
    Atmosphere (*factory)() noexcept;
};

inline constexpr AtmospherePresetEntry kAtmospherePresets[] = {
    { "engineDefault",   &engineDefault   },
    { "noonClear",       &noonClear       },
    { "goldenHour",      &goldenHour      },
    { "dusk",            &dusk            },
    { "astralNight",     &astralNight     },
    { "auroralNight",    &auroralNight    },
    { "overcast",        &overcast        },
    { "stormDusk",       &stormDusk       },
    { "alienAfternoon",  &alienAfternoon  },
    { "lunarSurface",    &lunarSurface    },
    { "deepSpace",       &deepSpace       },
};

inline constexpr std::size_t kAtmospherePresetCount =
    sizeof(kAtmospherePresets) / sizeof(kAtmospherePresets[0]);

}  // namespace mgfx::pbr::atmosphere
