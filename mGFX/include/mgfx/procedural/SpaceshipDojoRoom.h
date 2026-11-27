#pragma once
//
// mgfx/procedural/SpaceshipDojoRoom.h — Parallel Procedural Spaceship Temple
// Meditation Zen Dojo & Garden Scene Generator + Algebraic Room Extension Ring.
//
// ─────────────────────────────────────────────────────────────────────────────
// ARCHITECTURAL OVERVIEW & MATHEMATICAL FOUNDATION
// ─────────────────────────────────────────────────────────────────────────────
//
// This module implements a standalone, zero-external-asset procedural
// geometry and PBR texture synthesis framework inspired by `room01-complete.glb`,
// organized into two clean mathematical layers:
//
// PART 1 — Base Spaceship Zen Dojo Room Generator (`generateBaseDojoRoom`)
//   Constructs a Graded Room State Space S = (G, V_anchor, Sigma_surface, K_keepout, L_light)
//   over a dihedral bay lattice G = Z_2^X x Z_2^Z x Z_{N_bay} (B bays along Z
//   with period ΔZ ≈ 20.327 m, subdivided into 2B half-bays, and bilateral
//   reflection symmetry M_x across X = 0):
//     1. Cosmic Exterior Backdrop (deep-space starfield & nebula viewport plane)
//     2. Outer Chamfered Hull Shell, Window-Arch Frames, Conduits & End Bulkheads
//     3. Paired Arched Traverse Structural Ribs (`ChamferedSciFiArch` or
//        Cantilevered `CyberTorii` double-lintel Kasagi + Nuki shrine portals)
//     4. Window Louver & Waveguide Arrays (`AnodizedSlantedBlades` or
//        `KumikoShojiGrid` hexagonal/diamond acoustic waveguide screens)
//     5. Double Sliding Bulkhead Portal Doors (recessed sci-fi geometric leaves)
//     6. Crimson Plasma Lateral Accent Light Housings & Portal Frame Strips
//     7. Elevated Tatami / Honed Basalt Walkway Deck & Alcove Borders
//     8. Recessed Kare-sansui Raked Zen Sand & Gravel Floor Basins with smooth-min
//        2D stone SDF phase modulation:
//          h(u) = A sin(k_rake d_SDF(u)) exp(-gamma d_SDF(u))
//               + (1 - exp(-gamma d_SDF(u))) A sin(k_rake u_x)
//     9. Overhead Shoji-Hex Skylight Diffuser Panels + Punctual Light Rig
//
// PART 2 — Algebraic Room Extension System (Semiring / Group / Subspace Module)
//   Formalizes procedural decoration as an operator semiring (D, +, *, I) acting
//   on `ProceduralRoomState` modulo the Keepout Ideal K_keepout:
//     * Graded Semantic Anchor Subspaces V_anchor = V^(1) (+) V^(2) (+) V^(3):
//       - Grade 1 (V^(1) Base Room): `ZenGardenBasin`, `CornerAlcove` (`alcove.specimen`),
//         `WalkwayBorder` (`botany.mount`), `RibPillarSurface` (`crystal.mount`),
//         `CeilingCanopy` (`conduit.vine`), `CenterSanctuary`, `GeodeFracture`.
//       - Grade 2 (V^(2) Macro-Substrate Child Anchors): `ChildEpiphyte`,
//         `ChildDruzy`, and general `DecorationSurface`.
//       - Grade 3 (V^(3) Micro-Detail Child Anchors): `ChildSpore`.
//     * Keepout Ideal (K_keepout): Signed distance d_K(p) < 0 inside the central
//       player combat/meditation corridor and airlock portals; all operator
//       outputs are quotiented by K_keepout so zero geometry encroaches on
//       navigation space.
//     * Prefix-Stable Feature Density (rho in [0.0, 2.0]):
//       Uses base-2 van der Corput + SplitMix64 low-discrepancy rank u_j in [0, 1)
//       per anchor stableId so increasing rho monotonically reveals features
//       without reshuffling or popping existing placements.
//
// ─────────────────────────────────────────────────────────────────────────────

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "mgfx/math/Types.h"
#include "mgfx/scene/Scene.h"

namespace mgfx::procedural {

// ─── Performance & Quality Tier ─────────────────────────────────────────────
// Controls geometric tessellation density, maximum iterative decoration grade
// pass count (Low: k=1, Medium: k=2, High: k=3), lighting budget, and
// procedural texture resolution.
enum class DojoPerformanceTier : std::uint8_t {
    Low    = 0,
    Medium = 1,
    High   = 2,
};

// Shading mode policy across performance tiers.
enum class DojoShadingMode : std::uint8_t {
    TierDefault    = 0, // Low -> LitPbr (or LeanBakedUnlit when requested), Med/High -> LitPbr
    LeanBakedUnlit = 1, // 3-lobe + cavity AO baked into vertex colors, unlit material flag
    LitPbr         = 2, // Full PBR + KHR extensions (Anisotropy, Iridescence, Clearcoat, Transmission)
};

// Bay archetype kinds selected by the Dihedral Symmetry Group + Golden-Ratio
// Quasi-Periodic Wave cocycle across longitudinal bays.
enum class BayArchetypeKind : std::uint8_t {
    StandardPanelBay   = 0,
    SpecimenAlcoveBay  = 1,
    ZenGardenBasinBay  = 2,
    UtilityBulkheadBay = 3,
};

// Symmetry orbit modes for bay archetype selection and architectural layout.
enum class BaySymmetryOrbitMode : std::uint8_t {
    BilateralAndLongitudinal = 0, // Z_2^X x Z_2^Z canonical orbit
    BilateralOnly            = 1, // Z_2^X bilateral reflection across X = 0
    AsymmetricStochastic     = 2, // Full stochastic cocycle per bay side
};

// Portal / traverse structural arch profile motif.
enum class ArchProfileKind : std::uint8_t {
    ChamferedSciFiArch = 0, // Canonical room01 chamfered C-channel traverse rib
    CyberTorii         = 1, // Cantilevered double-lintel (Kasagi + Nuki) shrine portal
};

// Window louver / acoustic screen motif.
enum class LouverPatternKind : std::uint8_t {
    AnodizedSlantedBlades = 0, // Canonical room01 slanted blue-steel louver blades
    KumikoShojiGrid       = 1, // Hexagonal/diamond Kumiko lattice + emissive shoji diffuser
};

// ─── Deterministic Hash & Low-Discrepancy Sequence Primitives ───────────────
struct DojoHash {
    // Canonical SplitMix64 bijective mixer.
    static constexpr std::uint64_t splitMix64(std::uint64_t x) noexcept {
        x += 0x9E3779B97F4A7C15ULL;
        x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
        return x ^ (x >> 31U);
    }

    // Hierarchical domain seed derivation: combines a parent seed with a
    // domain tag and index without collisions.
    static constexpr std::uint64_t deriveSeed(std::uint64_t parentSeed,
                                              std::uint64_t domainTag,
                                              std::uint64_t index = 0) noexcept {
        std::uint64_t h = splitMix64(parentSeed ^ (domainTag * 0xD6E8FEB86659FD93ULL));
        return splitMix64(h ^ (index * 0xA5A3564E27F8865BULL));
    }

    // Uniform float in [0, 1).
    static constexpr float uniform01(std::uint64_t seed) noexcept {
        const std::uint64_t bits = splitMix64(seed) >> 40U; // 24-bit mantissa
        return static_cast<float>(bits) * (1.0f / 16777216.0f);
    }

    // Uniform float in [minVal, maxVal).
    static constexpr float uniformRange(std::uint64_t seed, float minVal, float maxVal) noexcept {
        return minVal + (maxVal - minVal) * uniform01(seed);
    }

    // Base-2 van der Corput radical inverse in [0, 1) for prefix-stable density ordering.
    static constexpr float vanDerCorput2(std::uint32_t n) noexcept {
        n = (n << 16U) | (n >> 16U);
        n = ((n & 0x00FF00FFU) << 8U) | ((n & 0xFF00FF00U) >> 8U);
        n = ((n & 0x0F0F0F0FU) << 4U) | ((n & 0xF0F0F0F0U) >> 4U);
        n = ((n & 0x33333333U) << 2U) | ((n & 0xCCCCCCCCU) >> 2U);
        n = ((n & 0x55555555U) << 1U) | ((n & 0xAAAAAAAAU) >> 1U);
        return static_cast<float>(n >> 8U) * (1.0f / 16777216.0f);
    }

    // Cranley-Patterson rotated van der Corput rank u_j in [0, 1) per anchor stableId.
    // Guarantees monotonic prefix stability as featureDensity increases over [0, 2].
    static constexpr float prefixStableRank(std::uint64_t stableId, std::uint64_t seed) noexcept {
        const float vdc = vanDerCorput2(static_cast<std::uint32_t>(stableId & 0xFFFFFFFFULL));
        const float shift = uniform01(deriveSeed(seed, 0x52414E4BULL, stableId >> 32U));
        const float sum = vdc + shift;
        return sum >= 1.0f ? (sum - 1.0f) : sum;
    }

    // 2D / 3D integer lattice hash.
    static constexpr std::uint64_t lattice2D(std::int32_t ix, std::int32_t iy, std::uint64_t seed) noexcept {
        std::uint64_t ux = static_cast<std::uint64_t>(static_cast<std::uint32_t>(ix));
        std::uint64_t uy = static_cast<std::uint64_t>(static_cast<std::uint32_t>(iy));
        return splitMix64(seed ^ (ux * 0x85EBCA6B00000001ULL) ^ (uy * 0xC2B2AE3500000003ULL));
    }

    static constexpr std::uint64_t lattice3D(std::int32_t ix, std::int32_t iy, std::int32_t iz,
                                             std::uint64_t seed) noexcept {
        std::uint64_t ux = static_cast<std::uint64_t>(static_cast<std::uint32_t>(ix));
        std::uint64_t uy = static_cast<std::uint64_t>(static_cast<std::uint32_t>(iy));
        std::uint64_t uz = static_cast<std::uint64_t>(static_cast<std::uint32_t>(iz));
        return splitMix64(seed ^ (ux * 0x85EBCA6B00000001ULL)
                               ^ (uy * 0xC2B2AE3500000003ULL)
                               ^ (uz * 0x27D4EB2F165667C5ULL));
    }
};

// Continuous 2D/3D gradient, cellular Worley & golden-ratio quasi-periodic fields.
struct DojoNoise {
    // Golden-ratio quasi-periodic wave in [-1, 1] for aperiodic bay archetype selection.
    static float quasiPeriodicWave(float x, std::uint64_t seed) noexcept;

    // Seamless periodic 2D gradient noise over period [periodX, periodY].
    static float periodicGradient2D(float x, float y,
                                    std::int32_t periodX, std::int32_t periodY,
                                    std::uint64_t seed) noexcept;

    // Seamless periodic 2D FBM over [0, 1)^2 with integer base frequency.
    static float periodicFbm2D(float u, float v,
                               std::int32_t basePeriod,
                               std::int32_t octaves,
                               float lacunarity,
                               float gain,
                               std::uint64_t seed) noexcept;

    // Seamless periodic 2D Worley cellular noise returning (F1, F2, cellHash01).
    static math::vec3 periodicWorley2D(float u, float v,
                                       std::int32_t cellsPerAxis,
                                       std::uint64_t seed) noexcept;

    // Non-periodic 3D value/gradient noise for 3D vertex displacement & boulders.
    static float gradient3D(const math::vec3& p, std::uint64_t seed) noexcept;
    static float fbm3D(const math::vec3& p, std::int32_t octaves, std::uint64_t seed) noexcept;

    // Evaluates the Kare-sansui raked sand heightfield at UV in [0, 1)^2 modulated
    // by smooth-min 2D SDF distance d_SDF(u) around meditation stone centers:
    //   h(u) = A sin(k_rake d_SDF(u)) e^(-gamma d_SDF(u))
    //        + (1 - e^(-gamma d_SDF(u))) A sin(k_rake u_x)
    static float evaluateKaresansuiHeight(
        math::vec2 uv,
        const std::vector<math::vec3>& stoneCentersAndRadiiUV,
        float rakeFreq = 62.831853f,
        float decayGamma = 8.5f,
        float amplitude = 1.0f) noexcept;
};

// ─── Keepout Ideal K_keepout ────────────────────────────────────────────────
// Defines the protected central player combat/meditation corridor and airlock
// portal zones where d_K(p) < 0. Every decoration placement is quotiented by
// K_keepout so zero geometry ever encroaches on player navigation space.
struct KeepoutIdeal {
    float corridorHalfWidthX = 4.20f;  // Central meditation/walkway spine |x| < 4.20 m
    float portalCorridorHalfWidthX = 4.80f; // Airlock portal approach |x| < 4.80 m
    float portalMarginZ      = 3.50f;  // Clearance zone near zMin and zMax portals
    float zMin               = -5.08f;
    float zMax               = 57.54f;
    float floorY             = -2.15f;
    float ceilingY           = 8.50f;
    bool  forePortalOpen     = false;  // When true, portal aperture at zMin is open into an adjacent room
    bool  aftPortalOpen      = false;  // When true, portal aperture at zMax is open into an adjacent room
    bool  starboardPortalOpen = false; // When true, lateral +X portal aperture at zMid is open into a transept wing
    bool  portPortalOpen      = false; // When true, lateral -X portal aperture at zMid is open into a transept wing

    // Signed distance to the keepout volume:
    //   d_K(p) < 0  => inside keepout zone (forbidden for floor/corridor obstacles)
    //   d_K(p) >= 0 => outside keepout zone (permitted)
    float evaluateSdf(const math::vec3& p) const noexcept;

    bool isPermitted(const math::vec3& p, float objectRadius = 0.25f) const noexcept {
        return evaluateSdf(p) >= objectRadius;
    }
};

// ─── Procedural PBR Texture Bundle ──────────────────────────────────────────
// Stores raw RGBA8 pixel buffers for a procedural material so tests can
// inspect texels directly even when `registerInEmbeddedStore` is false.
struct ProceduralTextureBuffer {
    std::string                name;
    std::uint32_t              width  = 0;
    std::uint32_t              height = 0;
    bool                       sRGB   = true;
    scene::TextureSource::Role role   = scene::TextureSource::Role::Color;
    std::vector<std::uint8_t>  rgba;  // width * height * 4 bytes

    std::size_t byteSize() const noexcept { return rgba.size(); }
};

struct ProceduralMaterialTextures {
    std::string             materialName;
    ProceduralTextureBuffer baseColor;
    ProceduralTextureBuffer normal;
    ProceduralTextureBuffer metallicRoughness; // R = Occlusion, G = Roughness, B = Metallic
    ProceduralTextureBuffer emissive;          // optional (width==0 if unused)
};

// ─── Material Families ──────────────────────────────────────────────────────
enum class DojoMaterialKind : std::uint8_t {
    CosmicBackdrop       = 0,  // Mesh[0].Prim[0]: outer space starfield & nebula
    HullTitaniumPlate    = 1,  // Mesh[0].Prim[1]: dark metallic hull, ribs & bulkheads
    BulkheadDoorAlloy    = 2,  // Mesh[0].Prim[2]: precision sliding portal doors
    CrimsonPlasmaLight   = 3,  // Mesh[0].Prim[3]: red lateral conduit & portal lights
    BlueSteelLouver      = 4,  // Mesh[0].Prim[4]: anodized blue-steel / Kumiko waveguide louvers
    WalkwayTatamiStone   = 5,  // Mesh[0].Prim[5]: elevated walkway slabs & borders
    ZenRakedGravelBasin  = 6,  // Mesh[0].Prim[6]: karesansui raked gravel / koi basin
    OverheadSkylightHex  = 7,  // Mesh[1].Prim[0]: overhead shoji-hex ceiling panels
    // Part 2 Extension materials:
    PiezoelectricCrystal = 8,  // Faceted emissive/transmissive/iridescent kyber/quartz crystal
    CyberZenBambooFoliage = 9, // Biophilic bamboo stalks, fern rosettes, vines & spore tendrils
    MossBasaltZenStone   = 10, // Meditation boulders, geode shells & levitating monoliths
    HolographicMandala   = 11, // Floating golden/cyan sacred-geometry energy rings
};

// ─── Part 1: Base Spaceship Zen Dojo Room Parameters ────────────────────────
// Defaults reproduce the exact architectural proportions and 3-bay symmetry
// of `room01-complete.glb` (W = 30.50 m, H = 12.32 m, L = 62.60 m, 3 bays of
// 20.327 m), while allowing arbitrary seeded variations and Zen Temple motifs.
struct DojoRoomParams {
    std::uint64_t        seed              = 0xD010'50AC'E5E2'2026ULL;
    DojoPerformanceTier  tier              = DojoPerformanceTier::Medium;
    DojoShadingMode      shadingMode       = DojoShadingMode::TierDefault;

    // Dimension 1 of the 2D Orthogonal Matrix:
    // Global feature density rho in [0.0, 2.0]:
    //   0.2 = minimalist Zen emptiness (Ma)
    //   1.0 = balanced canonical temple-garden
    //   1.8 = lush overgrown bio-sanctuary
    // Uses prefix-stable van der Corput + SplitMix64 thresholds so increasing
    // featureDensity monotonically reveals features without popping/reshuffling.
    float                featureDensity    = 1.0f;

    // Architectural motif selectors:
    BaySymmetryOrbitMode symmetryOrbitMode = BaySymmetryOrbitMode::BilateralAndLongitudinal;
    ArchProfileKind      archProfile       = ArchProfileKind::ChamferedSciFiArch;
    LouverPatternKind    louverPattern     = LouverPatternKind::AnodizedSlantedBlades;

    // Macroscopic architectural dimensions (meters, Y-up world space).
    std::uint32_t        bayCount          = 3;       // 3 in room01-complete.glb (supports 1..12)
    float                bayLength         = 20.327f; // Z period per bay (m)
    float                entryMarginZ      = 5.08f;   // Z overhang before Bay 0 center (m)
    float                roomWidth         = 30.50f;  // X span [-15.25, +15.25] (m)
    float                walkwayWidth      = 24.36f;  // Interior walkway X span [-12.18, +12.18] (m)
    float                corridorKeepoutHalfWidth = 4.20f; // Keepout ideal half-width (m)
    float                floorY            = -2.15f;  // Main walkway deck elevation (m)
    float                basinFloorY       = -2.24f;  // Recessed zen garden basin elevation (m)
    float                ceilingY          = 10.01f;  // Ceiling skylight elevation (m)
    float                hullTopY          = 10.08f;  // Outer hull roof elevation (m)

    // Parametric architectural variation controls:
    float                archShoulderRatio = 0.62f;   // Arch curvature shoulder height ratio
    float                louverTiltRadians = 0.42f;   // Slant angle of upper window louvers
    float                gardenBasinRatio  = 0.72f;   // Fraction of half-bay occupied by recessed basin
    float                wearAndWeathering = 0.25f;   // Surface patina / roughness variation [0..1]
    float                seedVariation     = 0.20f;   // Magnitude of seed-driven architectural variation [0..1]

    // Portal door aperture & specialized room-module geometry controls:
    //   0.0 = closed double sliding bulkhead door leaves (canonical room01-complete.glb)
    //   1.0 = sliding door leaves retracted into lateral pockets, opening the ±Z or ±X portal
    float                foreDoorOpenRatio      = 0.0f; // Fore (-Z) portal door aperture at zStart in [0..1]
    float                aftDoorOpenRatio       = 0.0f; // Aft (+Z) portal door aperture at zEnd in [0..1]
    float                starboardDoorOpenRatio = 0.0f; // Starboard (+X) lateral portal aperture at zMid in [0..1]
    float                portDoorOpenRatio      = 0.0f; // Port (-X) lateral portal aperture at zMid in [0..1]
    bool                 includeRotundaDome     = false;// Adds octagonal vaulted dome & concentric oculus ring

    // Hybrid Instancing vs. Static Mesh Baking (Decision 1A):
    // When false (default), repetitive ribs, louvers, skylight panels, and
    // multi-instance decorations emit GPU-instanced `SceneObject` draws with
    // per-instance `scene::InstanceData`. When true, bakes all instances into
    // consolidated per-material static meshes.
    bool                 bakeInstancesToStaticMesh = false;

    // When true, stores generated RGBA8 textures in `EmbeddedImageStore` so
    // `Engine::adopt(scene)` uploads them directly with zero disk IO.
    bool                 registerTexturesInEmbeddedStore = true;
};

// ─── Part 2: Algebraic Room Extension Framework (Group / Subspace / Ring) ───

// Graded Surface Attachment Subspaces V_anchor = V^(1) (+) V^(2) (+) V^(3).
enum class RoomSubspaceKind : std::uint8_t {
    // Grade 1 (V^(1) — Base Room Architectural Subspaces):
    ZenGardenBasin    = 0, // `zen.basin`: Recessed karesansui gravel / water basins (Y ≈ -2.24 m)
    CornerAlcove      = 1, // `alcove.specimen`: Side meditation alcoves along X ≈ ±11.2 m
    WalkwayBorder     = 2, // `botany.mount`: Walkway divider strips & stepping borders (Y ≈ -2.15 m)
    RibPillarSurface  = 3, // `crystal.mount`: Inward-facing arched structural ribs
    CeilingCanopy     = 4, // `conduit.vine`: Overhead skylight & upper conduit bays (Y ≈ +9.8 m)
    CenterSanctuary   = 5, // `center.sanctuary`: Central longitudinal meditation spine
    GeodeFracture     = 6, // `geode.fracture`: Structural hull/alcove fracture pockets
    // Grade 2 (V^(2) — Macro-Substrate Child Subspaces):
    DecorationSurface = 7, // Generic secondary surface anchor on spawned decorations
    ChildEpiphyte     = 8, // `child.epiphyte`: Boulder ridge & vine trunk epiphyte mounts
    ChildDruzy        = 9, // `child.druzy`: Geode cavity & primary crystal druzy mounts
    // Grade 3 (V^(3) — Micro-Detail Child Subspaces):
    ChildSpore        = 10,// `child.spore`: Hanging spore tendril & crystal needle mounts
};

// Alias constants matching the mathematical subspace naming convention.
inline constexpr RoomSubspaceKind kSubspaceSpecimenAlcove = RoomSubspaceKind::CornerAlcove;
inline constexpr RoomSubspaceKind kSubspaceCrystalMount   = RoomSubspaceKind::RibPillarSurface;
inline constexpr RoomSubspaceKind kSubspaceBotanyMount    = RoomSubspaceKind::WalkwayBorder;
inline constexpr RoomSubspaceKind kSubspaceConduitVine    = RoomSubspaceKind::CeilingCanopy;

// An oriented surface anchor element in SE(3) belonging to a graded subspace.
struct SubspaceAnchor {
    RoomSubspaceKind kind        = RoomSubspaceKind::ZenGardenBasin;
    math::vec3       position    = math::vec3(0.0f);
    math::vec3       normal      = math::vec3(0.0f, 1.0f, 0.0f);
    math::vec3       tangent     = math::vec3(1.0f, 0.0f, 0.0f);
    math::vec2       patchExtent = math::vec2(1.0f, 1.0f); // local (tangent, bitangent) half-extents
    std::uint32_t    bayIndex    = 0;
    std::uint32_t    generation  = 0; // 0 = V^(1) base room, 1 = V^(2) Pass 1 child, 2 = V^(3) Pass 2 child
    std::uint64_t    stableId    = 0; // Prefix-stable anchor ID for van der Corput density ranking
    std::uint64_t    anchorSeed  = 0;

    // Orthonormal local-to-world frame [tangent, normal, bitangent, position].
    math::mat4 localToWorldMatrix(float uniformScale = 1.0f) const noexcept;
};

// Discrete Symmetry Groups acting on SE(3) within the room's coordinate frame.
enum class SymmetryGroupKind : std::uint8_t {
    Identity              = 0, // Trivial group {e} (1 element per orbit)
    BilateralX            = 1, // Reflection group Z_2 = {I, M_x} across X = 0 (2 elements)
    CyclicAroundAnchor    = 2, // Cyclic rotation group C_N around anchor normal (N elements)
    DihedralAroundAnchor  = 3, // Dihedral group D_N around anchor normal (2N elements)
    BayTranslationLattice = 4, // Longitudinal shift orbit across bays {T_{k·Δz}}
    GlideReflectionXZ     = 5, // Alternating X-reflection + half-bay Z-shift
};

struct SymmetryGroupSpec {
    SymmetryGroupKind kind        = SymmetryGroupKind::BilateralX;
    std::uint32_t     orderN      = 4;    // N for C_N or D_N (clamped to >= 1)
    float             orbitRadius = 0.0f; // Radial offset from anchor center in tangent plane
    float             phaseAngle  = 0.0f; // Angular phase offset in radians
};

// Concrete decoration generator kinds in the 3-Pass Room Extension Semiring:
//   * Pass 1 (D^(1) Macro Substrates): `CrystalCluster`, `CyberZenFlora`,
//     `ZenStoneAndLantern`, `HolographicMandala`, `TectonicGeodeCavity`,
//     `ZenAlcoveMonolith`
//   * Pass 2 (D^(2) Epiphytes & Druzy Linings): `EpiphyteFernRosette`,
//     `DruzyCrystalLining`
//   * Pass 3 (D^(3) Micro-Detail): `SporeTendrilAndNeedles`
enum class ExtensionKind : std::uint8_t {
    CrystalCluster         = 0, // Pass 1: Hexagonal/harmonic piezoelectric quartz/kyber crystal clusters
    CyberZenFlora          = 1, // Pass 1: Segmented bamboo groves, twisted bonsai, lotus & catenary vines
    ZenStoneAndLantern     = 2, // Pass 1: Metaball nurse boulders, meditation stones & ishidoro lanterns
    HolographicMandala     = 3, // Pass 1: Floating sacred-geometry rings / Hopf meditation halos
    TectonicGeodeCavity    = 4, // Pass 1: Fractured basalt/amethyst geode cavities (emits ChildDruzy)
    ZenAlcoveMonolith      = 5, // Pass 1: Levitating diamagnetic alcove monoliths + catenary energy filaments
    EpiphyteFernRosette    = 6, // Pass 2: Golden-angle phyllotaxis fern rosettes & bell-flowers on ChildEpiphyte
    DruzyCrystalLining     = 7, // Pass 2: Radial druzy crystal linings on ChildDruzy / DecorationSurface
    SporeTendrilAndNeedles = 8, // Pass 3: Hanging bioluminescent spore tendrils & satellite crystal needles
};

// An individual generator term D(s, G, S) in the Room Extension Algebra.
struct RoomExtensionOp {
    ExtensionKind     kind                 = ExtensionKind::CrystalCluster;
    RoomSubspaceKind  targetSubspace       = RoomSubspaceKind::ZenGardenBasin;
    SymmetryGroupSpec symmetry             = {SymmetryGroupKind::BilateralX, 4, 0.0f, 0.0f};
    std::uint64_t     seedOffset           = 0x1001ULL;
    float             density              = 0.65f; // [0..2] prefix-stable density multiplier
    float             scale                = 1.0f;  // Geometric scale multiplier
    float             SecondarySpawnWeight = 1.0f;  // Emits child anchors (V^(2) / V^(3)) for iterative passes
};

// A program in the Room Extension Semiring: a sequence of stages (sequential
// product `*`), where each stage is a parallel superposition (`+`) of operators.
struct RoomExtensionStage {
    std::vector<RoomExtensionOp> parallelOps;
};

struct RoomExtensionProgram {
    std::vector<RoomExtensionStage> stages;

    bool empty() const noexcept { return stages.empty(); }

    // Parallel superposition (additive semiring operation `A + B`): merges stages
    // side-by-side so operators run in parallel on the same generation anchors.
    friend RoomExtensionProgram operator+(const RoomExtensionProgram& a,
                                          const RoomExtensionProgram& b);

    // Sequential/iterative composition (multiplicative monoid operation `A * B`):
    // appends `b`'s stages after `a`'s stages so `b` can grow on `a`'s spawned
    // child subspace anchors (`DecorationSurface`, `ChildEpiphyte`, `ChildDruzy`, `ChildSpore`).
    friend RoomExtensionProgram operator*(const RoomExtensionProgram& a,
                                          const RoomExtensionProgram& b);
};

// Convenience overloads so individual `RoomExtensionOp` values compose directly
// with `+` and `*` into `RoomExtensionProgram` expressions.
RoomExtensionProgram operator+(const RoomExtensionOp& a, const RoomExtensionOp& b);
RoomExtensionProgram operator+(const RoomExtensionProgram& a, const RoomExtensionOp& b);
RoomExtensionProgram operator*(const RoomExtensionOp& a, const RoomExtensionOp& b);
RoomExtensionProgram operator*(const RoomExtensionProgram& a, const RoomExtensionOp& b);

// Full recipe combining Part 1 (Base Room) and Part 2 (Extension Program).
struct DojoRoomRecipe {
    DojoRoomParams       baseRoom{};
    RoomExtensionProgram extensions{};
};

// ─── Telemetry, Provenance & Algebraic State ────────────────────────────────
struct DojoSubsystemStats {
    std::string   name;
    std::uint32_t objectCount   = 0;
    std::uint32_t vertexCount   = 0;
    std::uint32_t triangleCount = 0;
};

struct DojoRoomReport {
    std::uint64_t                   masterSeed             = 0;
    DojoPerformanceTier             tier                   = DojoPerformanceTier::Medium;
    std::uint32_t                   textureResolution      = 256;
    std::uint32_t                   maxDecorationPasses    = 2;
    std::size_t                     totalVertices          = 0;
    std::size_t                     totalTriangles         = 0;
    std::size_t                     totalObjects           = 0;
    std::size_t                     totalInstances         = 0;
    std::size_t                     totalMaterials         = 0;
    std::size_t                     totalTextures          = 0;
    std::size_t                     totalTextureBytes      = 0;
    std::size_t                     totalLights            = 0;
    std::size_t                     baseSubspaceAnchors    = 0;
    std::size_t                     spawnedSubspaceAnchors = 0;
    std::size_t                     keepoutRejectedCount   = 0;
    math::vec3                      worldBoundsMin         = math::vec3(0.0f);
    math::vec3                      worldBoundsMax         = math::vec3(0.0f);
    std::uint64_t                   deterministicDigest    = 0;
    std::vector<BayArchetypeKind>   bayArchetypes;
    std::vector<DojoSubsystemStats> subsystems;
};

// Mutable Graded Room State Space S = (G, V_anchor, Sigma_surface, K_keepout, L_light)
// supporting iterative `applyExtensionStage` calls.
struct ProceduralRoomState {
    DojoRoomParams                          params{};
    KeepoutIdeal                            keepout{};
    scene::Scene                            scene{};
    std::vector<SubspaceAnchor>             anchors;
    std::vector<math::vec4>                 placedObstacles; // (x, y, z, radius) for spatial + SDF collision
    std::vector<ProceduralMaterialTextures> synthesizedTextures;
    std::array<scene::MaterialIndex, 12>    materialIndices{};
    std::uint32_t                           currentGeneration = 0;
    DojoRoomReport                          report{};
};

// ─── Public API ─────────────────────────────────────────────────────────────

// Returns the procedural texture resolution for a tier.
constexpr std::uint32_t textureResolutionForTier(DojoPerformanceTier tier) noexcept {
    switch (tier) {
        case DojoPerformanceTier::Low:    return 128U;
        case DojoPerformanceTier::Medium: return 256U;
        case DojoPerformanceTier::High:   return 512U;
    }
    return 256U;
}

// Returns the maximum iterative decoration pass depth k for a performance tier
// (Low = 1, Medium = 2, High = 3).
constexpr std::uint32_t maxDecorationPassesForTier(DojoPerformanceTier tier) noexcept {
    switch (tier) {
        case DojoPerformanceTier::Low:    return 1U;
        case DojoPerformanceTier::Medium: return 2U;
        case DojoPerformanceTier::High:   return 3U;
    }
    return 2U;
}

// Synthesizes a Kare-sansui raked sand normal map whose wave phase is modulated
// by the smooth-min 2D SDF distance around placed meditation stones.
ProceduralTextureBuffer makeZenRakedSandNormalTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    const std::vector<math::vec3>& stoneCentersAndRadiiUV = {},
    float wearAndWeathering = 0.25f);

// Synthesizes a single procedural PBR material texture bundle (Albedo, Normal,
// Occlusion-Roughness-Metallic, Emissive) deterministically from (kind, seed, tier).
ProceduralMaterialTextures synthesizeDojoMaterialTextures(
    DojoMaterialKind kind,
    std::uint64_t seed,
    DojoPerformanceTier tier,
    float wearAndWeathering = 0.25f);

// Evaluates the dihedral bay archetype assignment for a bay index and side.
BayArchetypeKind evaluateBayArchetype(
    std::uint32_t bayIndex,
    std::int32_t sideSignX,
    const DojoRoomParams& params) noexcept;

// Part 1: Generates the base spaceship meditation dojo room (replicating and
// generalizing `room01-complete.glb` with all architectural subsystems,
// procedural PBR textures, punctual lights, KeepoutIdeal, and Grade-1 `SubspaceAnchor`s).
// Successful generators below transfer cleanup of embedded texture registrations
// to the caller, including through the Scene-only wrappers. Release them after
// all readers have acquired or finished with their inputs; destroying a Scene
// alone does not release its registrations. Failed generation releases its own.
ProceduralRoomState generateBaseDojoRoom(const DojoRoomParams& params = {});

// Part 2: Evaluates the symmetry group orbit of a single anchor under `spec`.
std::vector<math::mat4> evaluateSymmetryOrbit(
    const SubspaceAnchor& anchor,
    const SymmetryGroupSpec& spec,
    const DojoRoomParams& roomParams) noexcept;

// Part 2: Applies a single extension stage or a full multi-stage algebraic
// extension program to an existing `ProceduralRoomState` in-place, adding
// procedural decoration meshes/instances modulo `KeepoutIdeal` and registering
// new child anchors (`DecorationSurface`, `ChildEpiphyte`, `ChildDruzy`, `ChildSpore`)
// for subsequent stages.
void applyExtensionStage(ProceduralRoomState& state,
                         const RoomExtensionStage& stage);

void applyExtensionProgram(ProceduralRoomState& state,
                           const RoomExtensionProgram& program);

// End-to-end generator: builds Part 1 base room + applies Part 2 extension
// program + computes final bounds and deterministic FNV/SplitMix64 digest.
ProceduralRoomState generateSpaceshipDojoRoom(const DojoRoomRecipe& recipe = {});

// Convenience wrapper returning just the `mgfx::scene::Scene` ready for
// `mgfx::scene::validateScene(scene)` and `engine.adopt(scene)`.
scene::Scene generateSpaceshipDojoScene(const DojoRoomRecipe& recipe = {});

// Curated preset recipes for testing, demos, and variations:
//   1. `makeCanonicalRoom01Recipe`: Pure base room matching `room01-complete.glb`
//   2. `makeZenSanctuaryDojoRecipe`: Base room (with Cyber-Torii & Kumiko-Shoji motifs)
//      + 3-stage semiring composition (Pass 1 macro boulders/crystals/monoliths/vines
//      * Pass 2 epiphyte fern rosettes & druzy crystal linings
//      * Pass 3 hanging spore tendrils & crystal needles).
//   3. `makeCrystalOvergrowthRecipe`: Iterative 3-stage algebraic composition
//      (`(zenStones + geodeCavities) * (primaryCrystals + druzyLinings) * secondaryCrystalNeedles`)
//      demonstrating recursive decoration growth over child anchors.
DojoRoomRecipe makeCanonicalRoom01Recipe(
    std::uint64_t seed = 0xD010'50AC'E5E2'2026ULL,
    DojoPerformanceTier tier = DojoPerformanceTier::Medium);

DojoRoomRecipe makeZenSanctuaryDojoRecipe(
    std::uint64_t seed = 0xD010'50AC'E5E2'2026ULL,
    DojoPerformanceTier tier = DojoPerformanceTier::Medium,
    float featureDensity = 1.0f);

DojoRoomRecipe makeCrystalOvergrowthRecipe(
    std::uint64_t seed = 0xC295'7A10'9988'7766ULL,
    DojoPerformanceTier tier = DojoPerformanceTier::Medium,
    float featureDensity = 1.0f);

// ─── Part 3: Multi-Room Spaceship Temple Complex (Category of Rooms & Portals)
//
// Generalizes Part 1 from a single N-bay hall into a directed spatial graph /
// category C_temple whose objects are room modules (`TempleRoomModuleKind`) and
// whose morphisms are articulated bulkhead portal collars (`TemplePortalMorphism`)
// joining adjacent rooms at their ±Z bulkhead portal apertures:
//
//   EntryAirlock --> ZenSanctuaryHall --> OctagonalMeditationRotunda --> BioluminescentArboretum
//
// Supports:
//   * Single-pass shared material/texture synthesis across all rooms in the complex
//   * Per-room object index ranges (`firstObjectIndex`, `objectCount`) for O(1)
//     portal-frustum visibility gating
//   * Smooth-union multi-room `KeepoutIdeal` SDF (`evaluateComplexKeepoutSdf`)
//   * Guaranteed collision-free Catmull-Rom spline camera/navigation trajectory
//     (`sampleTempleComplexCatmullRomTrack`) traversing seamlessly through open portals.

enum class TempleRoomModuleKind : std::uint8_t {
    EntryAirlock               = 0, // Compact 1-bay arrival/decontamination airlock vestibule
    ZenSanctuaryHall           = 1, // 3-bay Cyber-Torii + Kumiko-Shoji Kare-sansui Zen garden hall
    OctagonalMeditationRotunda = 2, // Wide high-vaulted octagonal rotunda chamber with central oculus & mandala
    BioluminescentArboretum    = 3, // Lush 2-bay crystal-and-flora bio-dome conservatory
};

// Cardinal exit direction of a portal morphism from `fromNodeIndex` to `toNodeIndex`.
enum class TemplePortalDirection : std::uint8_t {
    AftPlusZ       = 0, // Longitudinal +Z exit (aft bulkhead of `fromNodeIndex` -> fore of `toNodeIndex`)
    ForeMinusZ     = 1, // Longitudinal -Z exit (fore bulkhead of `fromNodeIndex` -> aft of `toNodeIndex`)
    StarboardPlusX = 2, // Lateral +X transept branch off `fromNodeIndex`
    PortMinusX     = 3, // Lateral -X transept branch off `fromNodeIndex`
};

// Directed portal morphism P_{u -> v} joining room `fromNodeIndex` to room `toNodeIndex`
// along `direction`.
struct TemplePortalMorphism {
    std::uint32_t         fromNodeIndex     = 0;
    std::uint32_t         toNodeIndex       = 1;
    TemplePortalDirection direction         = TemplePortalDirection::AftPlusZ;
    float                 corridorLength    = 3.60f; // Articulated acoustic/airlock collar length (m)
    float                 openRatio         = 1.0f;  // Portal aperture openness in [0, 1] (0 = sealed, 1 = open)
    math::vec2            apertureHalfSize  = math::vec2(4.20f, 4.175f); // (halfWidth = 4.20m, halfHeightY = 4.175m)
    // Populated during `generateSpaceshipTempleComplex` layout:
    math::vec3            portalCenterWorld = math::vec3(0.0f);
    math::vec3            portalNormalWorld = math::vec3(0.0f, 0.0f, 1.0f);
    math::vec3            collarBoundsMin   = math::vec3(0.0f);
    math::vec3            collarBoundsMax   = math::vec3(0.0f);
    std::uint32_t         firstObjectIndex  = 0;
    std::uint32_t         objectCount       = 0;
};

struct TempleRoomNodeSpec {
    std::uint32_t        nodeId = 0;
    std::string          name;
    TempleRoomModuleKind kind   = TempleRoomModuleKind::ZenSanctuaryHall;
    DojoRoomRecipe       recipe{};
};

struct DojoTempleComplexRecipe {
    std::uint64_t                     seed           = 0xD010'50AC'E5E2'2026ULL;
    DojoPerformanceTier               tier           = DojoPerformanceTier::Medium;
    float                             featureDensity = 1.0f;
    std::vector<TempleRoomNodeSpec>   nodes;
    std::vector<TemplePortalMorphism> portals;
};

// Spatial placement, keepout volume, and scene object range for a single room
// node inside `ProceduralTempleComplexState`.
struct TempleRoomPlacedNode {
    std::uint32_t        nodeId            = 0;
    std::string          name;
    TempleRoomModuleKind kind              = TempleRoomModuleKind::ZenSanctuaryHall;
    math::vec3           worldOffset       = math::vec3(0.0f); // Translation from room-local to complex world space
    math::mat4           worldTransform    = math::mat4(1.0f);
    math::vec3           worldBoundsMin    = math::vec3(0.0f);
    math::vec3           worldBoundsMax    = math::vec3(0.0f);
    KeepoutIdeal         worldKeepout{};
    pbr::Atmosphere      atmosphere{};                        // Authored per-room atmospheric & celestial mood envelope
    std::uint32_t        firstObjectIndex  = 0; // Index into `mergedState.scene.objects`
    std::uint32_t        objectCount       = 0; // Number of `SceneObject`s belonging to this room
    std::size_t          vertexCount       = 0;
    std::size_t          triangleCount     = 0;
};

struct ProceduralTempleComplexState {
    DojoTempleComplexRecipe           recipe{};
    ProceduralRoomState               mergedState{}; // Unified scene + shared 12 procedural material/texture slots
    std::vector<TempleRoomPlacedNode> placedRooms;
    std::vector<TemplePortalMorphism> portals;
};

// Returns the authored atmospheric & celestial mood envelope for a specific
// `TempleRoomModuleKind` (EntryAirlock, ZenSanctuaryHall, OctagonalMeditationRotunda,
// or BioluminescentArboretum).
[[nodiscard]] pbr::Atmosphere makeTempleRoomAtmosphere(
    TempleRoomModuleKind kind) noexcept;

// Evaluates the spatially blended `pbr::Atmosphere` at `worldPos` inside `complex`,
// smoothly interpolating (`pbr::blendAtmosphere` with C^1 smoothstep) between
// connected room atmospheres across open (`openRatio > 0.05f`) portal collars.
[[nodiscard]] pbr::Atmosphere evaluateTempleComplexAtmosphere(
    const ProceduralTempleComplexState& complex,
    const math::vec3& worldPos) noexcept;

// Builds a `DojoRoomRecipe` tailored to a specific `TempleRoomModuleKind`.
DojoRoomRecipe makeTempleRoomModuleRecipe(
    TempleRoomModuleKind kind,
    std::uint64_t seed = 0xD010'50AC'E5E2'2026ULL,
    DojoPerformanceTier tier = DojoPerformanceTier::Medium,
    float featureDensity = 1.0f,
    float foreDoorOpenRatio = 1.0f,
    float aftDoorOpenRatio = 1.0f);

// Builds the canonical 4-room Spaceship Temple Complex recipe:
//   Node 0: `EntryAirlock`               (1 bay,  fore closed, aft open)
//   Node 1: `ZenSanctuaryHall`           (3 bays, fore open,   aft open)
//   Node 2: `OctagonalMeditationRotunda` (2 bays, fore open,   aft open, vaulted rotunda dome + oculus)
//   Node 3: `BioluminescentArboretum`    (2 bays, fore open,   aft closed, crystal/flora overgrowth)
DojoTempleComplexRecipe makeCanonicalTempleComplexRecipe(
    std::uint64_t seed = 0xD010'50AC'E5E2'2026ULL,
    DojoPerformanceTier tier = DojoPerformanceTier::Medium,
    float featureDensity = 1.0f);

// Builds a 6-room branching Cruciform / Mandala Spaceship Temple Complex recipe:
//   Main Longitudinal Spine (+Z):
//     Node 0: `EntryAirlock`
//     Node 1: `ZenSanctuaryHall`
//     Node 2: `OctagonalMeditationRotunda` (central hub)
//     Node 3: `BioluminescentArboretum`
//   Lateral Transept Wings branching off `OctagonalMeditationRotunda` (Node 2):
//     Node 4: `StarboardCrystalReliquary` (`StarboardPlusX` portal from Node 2)
//     Node 5: `PortZenPavilion`           (`PortMinusX` portal from Node 2)
DojoTempleComplexRecipe makeCruciformTempleComplexRecipe(
    std::uint64_t seed = 0xD010'50AC'E5E2'2026ULL,
    DojoPerformanceTier tier = DojoPerformanceTier::Medium,
    float featureDensity = 1.0f);

// Generates the complete multi-room Spaceship Temple Complex, sharing the 12
// procedural PBR material/texture bundles across all connected rooms and
// synthesizing articulated inter-room portal collar geometry at each morphism.
ProceduralTempleComplexState generateSpaceshipTempleComplex(
    const DojoTempleComplexRecipe& recipe = {});

// Convenience wrapper returning the unified `mgfx::scene::Scene` for the complex.
scene::Scene generateSpaceshipTempleComplexScene(
    const DojoTempleComplexRecipe& recipe = {});

// Evaluates the global smooth-union `KeepoutIdeal` signed distance field across
// all placed rooms and open portal collars in `complex`:
//   d_K(worldPos) < 0  => inside navigable keepout spine / open portal corridor
//   d_K(worldPos) >= 0 => outside keepout corridor
float evaluateComplexKeepoutSdf(
    const ProceduralTempleComplexState& complex,
    const math::vec3& worldPos) noexcept;

// Finds the index of the placed room node that contains `worldPos` (or the
// nearest room along Z if `worldPos` is inside an inter-room portal collar).
std::size_t findContainingTempleRoomIndex(
    const ProceduralTempleComplexState& complex,
    const math::vec3& worldPos) noexcept;

// Portal-aware visibility gating: returns a boolean mask of length
// `complex.placedRooms.size()` indicating which rooms are visible from
// `(cameraEye, cameraForward)` either directly (camera's current room) or
// through a chain of open (`openRatio > 0.05f`) portal apertures whose
// projected screen-space bounding boxes intersect the view frustum.
std::vector<bool> evaluateTempleComplexVisibility(
    const ProceduralTempleComplexState& complex,
    const math::vec3& cameraEye,
    const math::vec3& cameraForward,
    float fovYRadians = 1.04719755f, // 60 deg
    float aspect = 1.7777778f) noexcept;

// Convenience query testing whether `targetRoomIndex` is visible from the camera
// through the portal graph.
bool isTempleRoomVisibleThroughPortals(
    const ProceduralTempleComplexState& complex,
    std::size_t targetRoomIndex,
    const math::vec3& cameraEye,
    const math::vec3& cameraForward,
    float fovYRadians = 1.04719755f,
    float aspect = 1.7777778f) noexcept;

// Samples a C^1-continuous, collision-free Catmull-Rom spline trajectory
// traversing from the `EntryAirlock` through every open portal and room module
// in `complex`, guaranteed to stay strictly inside the navigable `KeepoutIdeal`
// spine (`evaluateComplexKeepoutSdf(p) < 0`) and away from all placed obstacles.
std::vector<math::vec3> sampleTempleComplexCatmullRomTrack(
    const ProceduralTempleComplexState& complex,
    std::size_t samplesPerRoom = 16) noexcept;

} // namespace mgfx::procedural
