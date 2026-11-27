#pragma once

// ============================================================================
// ProceduralDojoConfig.h — Modular Sub-Part Configuration & Seeded Hash System
// ----------------------------------------------------------------------------
// Derived from a structural & connected-component decomposition of
// `assets/gltf/room01-complete.glb`:
//   1. HullBayModule          — Outer wall bays, alcove recesses & sloped roof
//   2. PortalArchStationModule— Transverse cantilevered arches + twin rib flanges
//   3. LouverGrilleModule     — Stacked horizontal slats (warm lower / cool upper)
//   4. WallConduitModule      — Longitudinal wall conduit rails & pipe clamps
//   5. WarningLightModule     — Per-bay lower red light tubes + mounting brackets
//   6. EndwallPortalModule    — Bulkhead wall, airlock collar & twin blast doors
//   7. FloorDeckModule        — Recessed deck plates, borders & corner tactical pads
//   8. LuminaireCassetteModule— Multi-row overhead ceiling luminaire cassettes
// ============================================================================

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "mgfx/math/Types.h"
#include "render/DojoSceneLayout.h"
#include "render/procedural/ProceduralDojoHash.h"

namespace mdojo::procedural {

enum class ArchProfileKind : std::uint8_t {
    SingleGirder = 0,   // Clean monolithic portal rib
    TwinFlange   = 1,   // room01-complete signature twin-flange station with central pocket
    SteppedTruss = 2,   // Heavy industrial stepped-haunch rib
    CyberTorii   = 3,   // Spaceship Zen shrine cantilevered double-lintel (Kasagi + Nuki) arch
};

enum class LouverPatternKind : std::uint8_t {
    DenseUniform    = 0, // room01-complete 18-slat uniform stack
    ClusteredTriad  = 1, // Grouped in 3-slat ventilation clusters
    AlternatingWide = 2, // Alternating wide/narrow acoustic baffles
    KumikoShojiGrid = 3, // Geometric Kumiko shoji waveguide lattice with vertical muntins
};

enum class ConduitProfileKind : std::uint8_t {
    TwinBoxRails      = 0, // room01-complete upper/lower rectangular conduit pair
    ChamferedPipeDuo  = 1, // Beveled hex/octagonal pipe pair with clamp collars
    TripleDataTrunk   = 2, // Three-rail heavy power/data trunking
};

enum class PortalDoorState : std::uint8_t {
    ClosedBlastDoors = 0, // room01-complete closed twin-leaf Door.001 with central seam
    PartedAirlock    = 1, // Partially parted blast doors revealing distant space
    OpenHangarPortal = 2, // Fully retracted blast doors
};

enum class FloorPadLayoutKind : std::uint8_t {
    ChamferedSquarePads = 0, // room01-complete 3.3m outer + 1.8m inner corner pads
    OctagonalTactical   = 1, // Octagonal side pads with central deck border
    SegmentedDeckStrips = 2, // Longitudinal deck strips with transverse expansion joints
    KareSansuiZenBasins = 3, // Recessed Kare-sansui raked Zen gravel basins with chamfered timber/bronze curbs
};

enum class LuminaireLayoutKind : std::uint8_t {
    TwinCassetteRows = 0, // room01-complete M1P0 (Mat.007) dual parallel cassette rows
    CentralSpineGrid = 1, // Wide central spine cassette with cross-ribs
    TriadBayPods     = 2, // Three compact high-output pods per bay
};

enum class BayArchetypeKind : std::uint8_t {
    StandardPanelBay   = 0, // Classic room01-complete recessed split/full wall panel bay
    SpecimenAlcoveBay  = 1, // Deep floor-to-shoulder alcove niche with specimen pedestal & light
    UtilityBulkheadBay = 2, // Industrial bulkhead bay with vertical riser pipes & inspection hatch
    ZenGardenBasinBay  = 3, // Sci-Fi Zen Dojo bay with raked Kare-sansui gravel basin & shoji screen
};

enum class BaySymmetryMode : std::uint8_t {
    BilateralAndLongitudinal = 0, // Port/starboard (+X/-X) + front/back (+Z/-Z) mirror symmetry
    BilateralOnly            = 1, // Port/starboard (+X/-X) symmetry, longitudinal progression
    AsymmetricStochastic     = 2, // Quasi-periodic + per-cell spatial hash (broken symmetry)
};

enum class ProceduralShadingMode : std::uint8_t {
    LitPbr         = 0, // Standard/High PBR with procedural normal + MRAO maps
    LeanBakedUnlit = 1, // Quest 3 Room01s 3-lobe directional vertex-baked unlit mode
};

enum class ProceduralPerformanceTier : std::uint8_t {
    Auto = 0, // Automatically coupled to active GraphicsProfile / GraphicsDetail
    Low  = 1, // Ultra-Lean Quest 3 90/120Hz / iGPU (LeanBakedUnlit, 64x64/0 tex, k=1 pass, 0 lights)
    Med  = 2, // Balanced Quest 3 72Hz Mobile High / Desktop Low (LitPbr, 128x128 tex, k=2 passes, <=6 lights)
    High = 3, // Showcase Desktop High / RTX (LitPbr + Anisotropy + Iridescence, 256x256 tex, k=3 passes, <=16 lights)
};

enum class ProceduralThemePreset : std::uint8_t {
    Auto         = 0, // Seed-driven theme selection
    Hangar       = 1, // Industrial Room01 orbital hangar (steel / cyan / crimson)
    ZenTemple    = 2, // Sci-Fi Spaceship Temple / Meditation Zen Dojo (hinoki wood / bronze / raked gravel / cyber-torii)
    BioSanctuary = 3, // Overgrown Solarpunk Bio-Garden Sanctuary (lush epiphytic flora / geodes / bioluminescence)
};

// Composable bitmask of the 8 Room01 architectural sub-parts so callers can
// synthesize the complete standalone room or selectively enable/replace parts.
namespace ProceduralRoomSubPart {
inline constexpr std::uint32_t HullBay           = 1u << 0u;
inline constexpr std::uint32_t PortalArchStation = 1u << 1u;
inline constexpr std::uint32_t LouverGrille      = 1u << 2u;
inline constexpr std::uint32_t WallConduit       = 1u << 3u;
inline constexpr std::uint32_t WarningLight      = 1u << 4u;
inline constexpr std::uint32_t EndwallPortal     = 1u << 5u;
inline constexpr std::uint32_t FloorDeck         = 1u << 6u;
inline constexpr std::uint32_t LuminaireCassette = 1u << 7u;
inline constexpr std::uint32_t All               = 0xFFu;
}  // namespace ProceduralRoomSubPart

struct ProceduralDojoSubSeeds {
    std::uint64_t hullSeed         = 0;
    std::uint64_t archSeed         = 0;
    std::uint64_t louverSeed       = 0;
    std::uint64_t conduitSeed      = 0;
    std::uint64_t warningLightSeed = 0;
    std::uint64_t portalSeed       = 0;
    std::uint64_t floorDeckSeed    = 0;
    std::uint64_t luminaireSeed    = 0;
    std::uint64_t textureSeed      = 0;

    static constexpr ProceduralDojoSubSeeds fromMasterSeed(std::uint64_t masterSeed) noexcept {
        ProceduralDojoRng rng(masterSeed);
        return ProceduralDojoSubSeeds{
            .hullSeed         = rng.subSeed("subpart.hull-bay"),
            .archSeed         = rng.subSeed("subpart.portal-arch"),
            .louverSeed       = rng.subSeed("subpart.louver-grille"),
            .conduitSeed      = rng.subSeed("subpart.wall-conduit"),
            .warningLightSeed = rng.subSeed("subpart.warning-light"),
            .portalSeed       = rng.subSeed("subpart.endwall-portal"),
            .floorDeckSeed    = rng.subSeed("subpart.floor-deck"),
            .luminaireSeed    = rng.subSeed("subpart.luminaire-cassette"),
            .textureSeed      = rng.subSeed("subpart.pbr-textures"),
        };
    }
};

struct ProceduralDojoConfig {
    std::uint64_t seed = 42ULL;
    // Optional independent decoration variation; absence preserves each
    // caller's existing decoration seed policy.
    std::optional<std::uint64_t> decorationSeed;
    // Optional instance variation, independent of decoration prototypes/palette.
    std::optional<std::uint64_t> decorationPlacementSeed;
    std::string seedLabel = "room01-default";
    ProceduralDojoSubSeeds subSeeds = ProceduralDojoSubSeeds::fromMasterSeed(42ULL);

    // ── 1. Macro Hull & Bay Envelope ────────────────────────────────────────
    float halfWidth        = 7.50f;    // Interior half-width X [-halfWidth, +halfWidth]
    float floorY           = kDojoDeckY; // Shared dojo floor deck anchor (0.60m)
    float ceilingHeight    = 4.20f;    // Interior vertical clearance above floorY
    std::uint32_t bayCount = 6;        // Number of longitudinal bays (room01 has 6 bays / 3 stations)
    float bayLength        = 3.66f;    // Length per bay along Z (total ~22.0m)
    float forwardNudge     = -2.0f;    // Center of room along Z (matches deck nudge)

    // ── 2. Transverse Portal Arch Sub-Part (`Mat.002`) ──────────────────────
    ArchProfileKind archProfile = ArchProfileKind::TwinFlange;
    float ribWidth         = 0.18f;    // Axial width of each rib flange along Z
    float ribDepth         = 0.24f;    // Inward radial depth into the hall
    float twinFlangeGap    = 0.42f;    // Z-gap between twin rib flanges (houses louvers)
    float shoulderChamfer  = 0.72f;    // 45-degree upper shoulder haunch span

    // ── 3. Louver Grille & Wall Panel Sub-Part (`Mat.006`) ──────────────────
    LouverPatternKind louverPattern = LouverPatternKind::DenseUniform;
    std::uint32_t louverSlatCount   = 16;   // Horizontal louver slats per vertical stack
    float louverWarmBandRatio       = 0.35f;// Lower fraction assigned to warm wood trim
    float panelRecess               = 0.08f;// Recess depth of wall infill panels
    float panelMargin               = 0.08f;// Margin around bay panels
    bool splitWallPanels            = true; // Horizontal dado split on recessed bay panels
    BaySymmetryMode baySymmetryMode = BaySymmetryMode::BilateralAndLongitudinal;
    bool allowBayArchetypeVariation = true; // Enables quasi-periodic SpecimenAlcove / ZenGardenBasin / UtilityBulkhead bays
    float alcoveBayProbability      = 0.26f;// Probability weight for SpecimenAlcoveBay
    float zenBasinBayProbability    = 0.22f;// Probability weight for ZenGardenBasinBay (Kare-sansui raked sand basin)
    float utilityBayProbability     = 0.16f;// Probability weight for UtilityBulkheadBay

    // ── 4. Longitudinal Wall Conduit Sub-Part (`Mat.002` rails) ─────────────
    ConduitProfileKind conduitProfile = ConduitProfileKind::TwinBoxRails;
    float conduitHeightLower = 1.45f;  // Lower conduit rail height above floorY
    float conduitHeightUpper = 1.72f;  // Upper conduit rail height above floorY
    float conduitRadius      = 0.06f;  // Cross-section half-thickness of conduit rail

    // ── 5. Lower Warning Light Sub-Part (`Red Lights.001`) ──────────────────
    float accentMarkerHeight = 0.48f;  // Height of lower warning light bar above floorY
    float accentMarkerLength = 2.10f;  // Length of warning tube per bay
    float bracketLength      = 0.36f;  // Mechanical mounting bracket length at tube ends
    bool portalVerticalLights = true;  // Vertical red warning strips flanking endwall portal

    // ── 6. Endwall Bulkhead & Blast Door Sub-Part (`Door.001`) ──────────────
    PortalDoorState portalState = PortalDoorState::ClosedBlastDoors;
    float doorHalfWidth      = 1.60f;  // Half-width of portal opening (3.2m total)
    float doorHeight         = 2.80f;  // Height of portal opening
    float portalFrameDepth   = 0.22f;  // Depth of chamfered airlock frame collar
    float doorPartingGap     = 0.12f;  // Central gap between left/right blast door leaves
    std::uint32_t doorLeafRibCount = 4;// Horizontal stiffener ribs per blast door leaf
    bool hasPortalVestibule  = true;   // Synthesize outer airlock vestibule chamber beyond doorway
    float portalVestibuleDepth = 1.65f;// Axial length of exterior airlock vestibule tunnel

    // ── 7. Floor Deck & Tactical Pad Sub-Part (`Mat.004` + `default.001`) ───
    FloorPadLayoutKind floorPadLayout = FloorPadLayoutKind::ChamferedSquarePads;
    bool hasFloorDeck        = true;
    bool hasExteriorBackdrop = true;
    float combatMatRadius    = 2.45f;  // Central sparring guide half-span
    float cornerPadSpan      = 1.25f;  // Span of port/starboard per-bay tactical pads

    // ── 8. Overhead Luminaire Cassette Sub-Part (`Top:Lights` / `Mat.007`) ──
    LuminaireLayoutKind luminaireLayout = LuminaireLayoutKind::TwinCassetteRows;
    std::uint32_t luminaireTrackCount = 2;
    float luminaireTrackSpacing = 2.85f; // Lateral X offset for twin cassette rows
    float luminaireWidth     = 1.10f;    // Width of each ceiling light cassette
    float luminaireLengthFrac = 0.72f;   // Fraction of bay length covered by each cassette
    std::uint32_t luminaireBaffleCount = 3; // Transverse anti-glare baffles per cassette
    bool enableCeilingOculus    = false;   // Recessed orbital observation skylight oculus coffer on central bays
    float ceilingOculusHeight   = 0.58f;   // Vertical depth of recessed overhead orbital oculus well
    bool enableZenSteppingStones = true;   // Synthesize Tobi-ishi stepping stones & cambered Zen bridges in Zen basins
    bool enableToriiShimenawa   = false;   // Tapered braided cyber-Shimenawa rope & glowing zigzag Shide on CyberTorii arches
    std::uint32_t shimenawaShideCount = 5u;// Number of geometric zigzag Shide streamers per Shimenawa span

    // ── Color Palette & PBR Factors ─────────────────────────────────────────
    mgfx::math::vec4 structuralColor    = {0.26f, 0.29f, 0.34f, 1.0f};
    float structuralMetallic            = 0.68f;
    float structuralRoughness           = 0.44f;
    float structuralAnisotropyStrength  = 0.42f;

    mgfx::math::vec4 panelColor         = {0.34f, 0.44f, 0.54f, 1.0f};
    float panelMetallic                 = 0.42f;
    float panelRoughness                = 0.52f;

    mgfx::math::vec4 warmTrimColor      = {0.48f, 0.34f, 0.22f, 1.0f};
    float warmTrimMetallic              = 0.15f;
    float warmTrimRoughness             = 0.62f;

    mgfx::math::vec4 portalColor        = {0.20f, 0.24f, 0.30f, 1.0f};
    float portalMetallic                = 0.58f;
    float portalRoughness               = 0.48f;

    mgfx::math::vec4 floorDeckColor     = {0.16f, 0.20f, 0.25f, 1.0f};
    mgfx::math::vec4 floorBorderColor   = {0.42f, 0.45f, 0.50f, 1.0f};
    mgfx::math::vec4 floorGuideColor    = {0.22f, 0.48f, 0.54f, 1.0f};
    float floorMetallic                 = 0.32f;
    float floorRoughness                = 0.58f;

    mgfx::math::vec4 luminaireColor     = {0.88f, 0.94f, 1.00f, 1.0f};
    mgfx::math::vec3 luminaireEmission  = {2.20f, 2.50f, 3.00f};
    // Cold scene-build multiplier, independent of the selected theme palette.
    float luminaireEmissionScale        = 1.0f; // [0, 2]

    mgfx::math::vec4 accentColor        = {0.88f, 0.09f, 0.07f, 1.0f};
    mgfx::math::vec3 accentEmission     = {0.95f, 0.08f, 0.05f};
    // Cold scene-build multiplier; does not change the selected palette or add lights.
    float accentEmissionScale           = 1.0f; // [0, 2]

    // ── Procedural Textures, Sub-Part Composition, Density & Performance Tier ─
    std::uint32_t enabledSubParts             = ProceduralRoomSubPart::All;
    ProceduralShadingMode shadingMode         = ProceduralShadingMode::LitPbr;
    // Explicit URI choices survive later platform-tier resolution.
    std::optional<ProceduralShadingMode> shadingModeOverride;
    std::optional<bool> punctualLightsOverride;
    // Author-requested decoration cap; shared policy may only reduce tier budgets.
    // Absence preserves the existing tier default. Zero keeps geometry but no accents.
    std::optional<std::uint32_t> decorationLightBudget;
    // Optional ceiling on existing decoration layers. Zero omits the whole
    // optional layer; positive values can only reduce the selected tier depth.
    std::optional<std::uint32_t> decorationPassBudget;
    // Independent thinning of primary crystal mounts and botanical planters.
    // Fractions [0,1] retain authored intent across tier resolution; 1 is neutral.
    float crystalMountDensity = 1.0f;
    float planterMountDensity = 1.0f;
    std::optional<bool> portalVestibuleOverride;
    ProceduralPerformanceTier performanceTier = ProceduralPerformanceTier::Auto;
    ProceduralThemePreset themePreset         = ProceduralThemePreset::Auto;
    float featureDensity                      = 1.0f; // Continuous [0.0, 2.0] artistic feature density
    bool enableDynamicElements                = true; // Enables pranayama light breathing & monolith/foliage motion
    bool enableDynamicChroma                  = true; // Whole-batch tint; false preserves authored base colors.
    float animationIntensity                  = 1.0f; // [0.0, 2.0] dynamic motion/breathing amplitude
    float breathingPeriodSeconds              = 6.0f; // [4, 12] visual breathing cycle
    float breathingPhaseOffset                = 0.0f; // [0, 1] initial fraction of the visual cycle
    float breathingInhaleFraction             = 2.0f / 3.0f; // [0.25, 0.75] of the cycle
    float breathingHoldFraction               = 0.0f; // [0, 0.5] of the post-inhale interval
    float sanctuaryLagFraction                = 1.0f / 6.0f; // [0, 1] visual-cycle delay
    bool enableSanctuaryRipple                = true; // optional fast emissive modulation
    bool generateProceduralTextures           = true;
    bool synthesizePunctualLights             = true; // Populates scene.lights & scene.atmosphere
    std::uint32_t maxSynthesizedLights        = 12u;  // Punctual light cap for Part 1 room
    std::uint32_t textureResolution           = 128;  // 64/128/256 seamless PBR maps with full mip chain

    [[nodiscard]] constexpr bool isSubPartEnabled(std::uint32_t mask) const noexcept {
        return (enabledSubParts & mask) != 0u;
    }

    // Applies an explicit theme preset (`Hangar`, `ZenTemple`, or `BioSanctuary`)
    // to the sub-part archetypes, bay probabilities, and material palette.
    void applyThemePreset(ProceduralThemePreset preset) {
        // Prepare the only allocating change before publishing any theme state.
        // A failed label allocation leaves the existing configuration intact.
        if (preset == ProceduralThemePreset::Hangar) {
            seedLabel = "hangar-" + seedLabel;
        }
        themePreset = preset;
        if (preset == ProceduralThemePreset::Hangar) {
            archProfile            = ArchProfileKind::TwinFlange;
            louverPattern          = LouverPatternKind::DenseUniform;
            floorPadLayout         = FloorPadLayoutKind::ChamferedSquarePads;
            enableCeilingOculus    = false;
            enableToriiShimenawa   = false;
            alcoveBayProbability   = 0.24f;
            zenBasinBayProbability = 0.08f;
            utilityBayProbability  = 0.24f;
        } else if (preset == ProceduralThemePreset::ZenTemple) {
            archProfile            = ArchProfileKind::CyberTorii;
            louverPattern          = LouverPatternKind::KumikoShojiGrid;
            floorPadLayout         = FloorPadLayoutKind::KareSansuiZenBasins;
            baySymmetryMode        = BaySymmetryMode::BilateralAndLongitudinal;
            enableCeilingOculus    = true;
            enableZenSteppingStones = true;
            enableToriiShimenawa   = true;
            alcoveBayProbability   = 0.30f;
            zenBasinBayProbability = 0.42f;
            utilityBayProbability  = 0.04f;
            louverWarmBandRatio    = 0.52f;
            structuralColor        = {0.22f, 0.24f, 0.28f, 1.0f};
            panelColor             = {0.30f, 0.36f, 0.40f, 1.0f};
            warmTrimColor          = {0.58f, 0.40f, 0.24f, 1.0f}; // Warm hinoki cedar / bronze
            floorGuideColor        = {0.28f, 0.56f, 0.52f, 1.0f}; // Jade-cyan Zen guide
            accentColor            = {0.92f, 0.64f, 0.16f, 1.0f}; // Temple lantern amber-gold
            accentEmission         = {1.45f, 0.96f, 0.22f};
            luminaireColor         = {0.96f, 0.95f, 0.90f, 1.0f};
            luminaireEmission      = {2.30f, 2.40f, 2.25f};
        } else if (preset == ProceduralThemePreset::BioSanctuary) {
            archProfile            = ArchProfileKind::CyberTorii;
            louverPattern          = LouverPatternKind::KumikoShojiGrid;
            floorPadLayout         = FloorPadLayoutKind::KareSansuiZenBasins;
            enableCeilingOculus    = true;
            enableZenSteppingStones = true;
            enableToriiShimenawa   = true;
            alcoveBayProbability   = 0.36f;
            zenBasinBayProbability = 0.34f;
            utilityBayProbability  = 0.06f;
            featureDensity         = std::max(featureDensity, 1.35f);
            structuralColor        = {0.19f, 0.23f, 0.25f, 1.0f};
            panelColor             = {0.24f, 0.33f, 0.34f, 1.0f};
            warmTrimColor          = {0.48f, 0.35f, 0.22f, 1.0f};
            accentColor            = {0.12f, 0.88f, 0.54f, 1.0f}; // Bioluminescent emerald-cyan
            accentEmission         = {0.18f, 1.55f, 0.82f};
        }
    }

    // Scales geometric tessellation, texture resolution, shading mode, and light
    // budgets to match the requested `Low / Med / High` hardware performance tier
    // without altering bay layout or anchor placement hashes.
    void applyPerformanceTier(ProceduralPerformanceTier tier) noexcept {
        performanceTier = tier;
        if (tier == ProceduralPerformanceTier::Low) {
            shadingMode                = ProceduralShadingMode::LeanBakedUnlit;
            generateProceduralTextures = false;
            textureResolution          = 64u;
            structuralAnisotropyStrength = 0.0f;
            synthesizePunctualLights   = false;
            maxSynthesizedLights       = 0u;
            louverSlatCount            = std::min(louverSlatCount, 8u);
            doorLeafRibCount           = std::min(doorLeafRibCount, 2u);
            luminaireBaffleCount       = std::min(luminaireBaffleCount, 2u);
            hasPortalVestibule         = false;
            enableToriiShimenawa       = false;
            shimenawaShideCount        = 0u;
        } else if (tier == ProceduralPerformanceTier::Med) {
            shadingMode                = ProceduralShadingMode::LitPbr;
            generateProceduralTextures = true;
            textureResolution          = 128u;
            // Promote primary hull/arch surfaces (85% of screen area) to CorePbr on Med tier
            structuralAnisotropyStrength = 0.0f;
            synthesizePunctualLights   = true;
            maxSynthesizedLights       = 4u;
            louverSlatCount            = std::clamp(louverSlatCount, 10u, 16u);
            doorLeafRibCount           = std::clamp(doorLeafRibCount, 3u, 4u);
            luminaireBaffleCount       = std::clamp(luminaireBaffleCount, 2u, 3u);
            shimenawaShideCount        = std::min(shimenawaShideCount, 4u);
        } else if (tier == ProceduralPerformanceTier::High) {
            shadingMode                = ProceduralShadingMode::LitPbr;
            generateProceduralTextures = true;
            textureResolution          = 256u;
            structuralAnisotropyStrength = std::max(structuralAnisotropyStrength, 0.42f);
            synthesizePunctualLights   = true;
            maxSynthesizedLights       = 12u;
            louverSlatCount            = std::max(louverSlatCount, 16u);
            doorLeafRibCount           = std::max(doorLeafRibCount, 4u);
            luminaireBaffleCount       = std::max(luminaireBaffleCount, 4u);
            hasPortalVestibule         = true;
            shimenawaShideCount        = std::max(shimenawaShideCount, 5u);
        }
        // Honor explicit room choices without exceeding the Low-tier budget.
        if (portalVestibuleOverride) {
            hasPortalVestibule = *portalVestibuleOverride &&
                tier != ProceduralPerformanceTier::Low;
        }
    }

    // ── Derived Spatial Properties ──────────────────────────────────────────
    [[nodiscard]] float totalLength() const noexcept {
        return static_cast<float>(bayCount) * bayLength;
    }

    [[nodiscard]] float minZ() const noexcept {
        return forwardNudge - 0.5f * totalLength();
    }

    [[nodiscard]] float maxZ() const noexcept {
        return forwardNudge + 0.5f * totalLength();
    }

    [[nodiscard]] float ceilingY() const noexcept {
        return floorY + ceilingHeight;
    }

    [[nodiscard]] DojoRoomEnvelope toEnvelope() const noexcept {
        DojoRoomEnvelope env;
        env.floorY   = floorY;
        env.ceilingY = ceilingY();
        env.halfX    = halfWidth;
        env.halfZ    = 0.5f * totalLength();
        env.forwardZ = forwardNudge;
        return env;
    }

    // Deterministically resolves the modular archetype for bay `bayIndex` on
    // wall `sideSign` (-1 = port, +1 = starboard) using a quasi-periodic carrier
    // wave modulated by `spatialHash2D` and governed by `baySymmetryMode`.
    [[nodiscard]] BayArchetypeKind resolveBayArchetype(
        std::uint32_t bayIndex,
        int sideSign) const noexcept {
        if (!allowBayArchetypeVariation || bayCount == 0u) {
            return BayArchetypeKind::StandardPanelBay;
        }
        const std::uint32_t clampedBay = std::min(bayIndex, bayCount - 1u);
        std::uint32_t canonBay = clampedBay;
        int canonSide = 0;

        if (baySymmetryMode == BaySymmetryMode::BilateralAndLongitudinal) {
            canonBay  = std::min(clampedBay, bayCount - 1u - clampedBay);
            canonSide = 0;
        } else if (baySymmetryMode == BaySymmetryMode::BilateralOnly) {
            canonBay  = clampedBay;
            canonSide = 0;
        } else {
            canonBay  = clampedBay;
            canonSide = (sideSign < 0) ? 0 : 1;
        }

        ProceduralDojoRng cellRng(ProceduralDojoRng::spatialHash2D(
            static_cast<int>(canonBay), canonSide, subSeeds.hullSeed ^ 0x6A09E667F3BCC908ULL));
        const float waveBias = 0.08f * math_field::quasiPeriodicWave(
            static_cast<float>(canonBay) + 0.5f, 0.45f,
            static_cast<float>(subSeeds.hullSeed & 0xFFu) * 0.05f,
            static_cast<float>((subSeeds.hullSeed >> 8u) & 0xFFu) * 0.05f);
        const float u = std::clamp(cellRng.nextFloat01() + waveBias, 0.0f, 1.0f);

        if (u < alcoveBayProbability) {
            return BayArchetypeKind::SpecimenAlcoveBay;
        }
        if (u < alcoveBayProbability + zenBasinBayProbability) {
            return BayArchetypeKind::ZenGardenBasinBay;
        }
        if (u < alcoveBayProbability + zenBasinBayProbability + utilityBayProbability) {
            return BayArchetypeKind::UtilityBulkheadBay;
        }
        return BayArchetypeKind::StandardPanelBay;
    }

    // ── Hierarchical Seeded Generation ──────────────────────────────────────
    [[nodiscard]] static ProceduralDojoConfig generate(
        std::uint64_t masterSeed,
        const ProceduralDojoSubSeeds* overrideSubSeeds = nullptr) {
        ProceduralDojoConfig cfg;
        cfg.seed = masterSeed;
        cfg.subSeeds = overrideSubSeeds
            ? *overrideSubSeeds
            : ProceduralDojoSubSeeds::fromMasterSeed(masterSeed);

        // 1. Hull & Macro Envelope RNG
        {
            ProceduralDojoRng hullRng(cfg.subSeeds.hullSeed);
            cfg.halfWidth     = hullRng.nextFloat(6.60f, 8.60f);
            cfg.ceilingHeight = hullRng.nextFloat(4.00f, 5.10f);
            cfg.bayCount      = static_cast<std::uint32_t>(hullRng.nextInt(4, 8));
            cfg.bayLength     = hullRng.nextFloat(3.20f, 4.20f);
            cfg.forwardNudge  = -2.0f;
            cfg.panelRecess   = hullRng.nextFloat(0.06f, 0.13f);
            cfg.panelMargin   = hullRng.nextFloat(0.06f, 0.12f);
            cfg.splitWallPanels = hullRng.nextBool(0.65f);
            cfg.baySymmetryMode = static_cast<BaySymmetryMode>(hullRng.nextInt(0, 2));
            cfg.alcoveBayProbability   = hullRng.nextFloat(0.18f, 0.32f);
            cfg.zenBasinBayProbability = hullRng.nextFloat(0.16f, 0.30f);
            cfg.utilityBayProbability  = hullRng.nextFloat(0.10f, 0.20f);
        }

        // 2. Transverse Portal Arch RNG
        {
            ProceduralDojoRng archRng(cfg.subSeeds.archSeed);
            cfg.archProfile     = static_cast<ArchProfileKind>(archRng.nextInt(0, 3));
            cfg.ribWidth        = archRng.nextFloat(0.14f, 0.22f);
            cfg.ribDepth        = archRng.nextFloat(0.18f, 0.30f);
            cfg.twinFlangeGap   = archRng.nextFloat(0.32f, 0.52f);
            cfg.shoulderChamfer = archRng.nextFloat(0.55f, 0.90f);
        }

        // 3. Louver Grille RNG
        {
            ProceduralDojoRng louverRng(cfg.subSeeds.louverSeed);
            cfg.louverPattern       = static_cast<LouverPatternKind>(louverRng.nextInt(0, 3));
            cfg.louverSlatCount     = static_cast<std::uint32_t>(louverRng.nextInt(10, 22));
            cfg.louverWarmBandRatio = louverRng.nextFloat(0.28f, 0.48f);
        }

        // 4. Wall Conduit RNG
        {
            ProceduralDojoRng conduitRng(cfg.subSeeds.conduitSeed);
            cfg.conduitProfile     = static_cast<ConduitProfileKind>(conduitRng.nextInt(0, 2));
            cfg.conduitHeightLower = conduitRng.nextFloat(1.25f, 1.55f);
            cfg.conduitHeightUpper = cfg.conduitHeightLower + conduitRng.nextFloat(0.22f, 0.36f);
            cfg.conduitRadius      = conduitRng.nextFloat(0.045f, 0.075f);
        }

        // 5. Lower Warning Lights RNG
        {
            ProceduralDojoRng warnRng(cfg.subSeeds.warningLightSeed);
            cfg.accentMarkerHeight   = warnRng.nextFloat(0.38f, 0.68f);
            cfg.accentMarkerLength   = cfg.bayLength * warnRng.nextFloat(0.48f, 0.66f);
            cfg.bracketLength        = warnRng.nextFloat(0.28f, 0.44f);
            cfg.portalVerticalLights = warnRng.nextBool(0.80f);
        }

        // 6. Endwall Portal & Blast Doors RNG
        {
            ProceduralDojoRng portalRng(cfg.subSeeds.portalSeed);
            cfg.portalState      = static_cast<PortalDoorState>(portalRng.nextInt(0, 2));
            cfg.doorHalfWidth    = portalRng.nextFloat(1.40f, 1.85f);
            cfg.doorHeight       = portalRng.nextFloat(2.55f, 3.15f);
            cfg.portalFrameDepth = portalRng.nextFloat(0.16f, 0.28f);
            cfg.doorPartingGap   = (cfg.portalState == PortalDoorState::ClosedBlastDoors)
                ? 0.06f
                : (cfg.portalState == PortalDoorState::PartedAirlock
                    ? portalRng.nextFloat(0.45f, 0.90f)
                    : cfg.doorHalfWidth * 1.85f);
            cfg.doorLeafRibCount = static_cast<std::uint32_t>(portalRng.nextInt(3, 6));
            cfg.portalVestibuleDepth = portalRng.nextFloat(1.35f, 2.20f);
        }

        // 7. Floor Deck & Tactical Pads RNG
        {
            ProceduralDojoRng deckRng(cfg.subSeeds.floorDeckSeed);
            cfg.floorPadLayout = static_cast<FloorPadLayoutKind>(deckRng.nextInt(0, 3));
            cfg.cornerPadSpan  = deckRng.nextFloat(1.05f, 1.45f);
            cfg.combatMatRadius = deckRng.nextFloat(2.20f, 2.65f);
        }

        // 8. Overhead Luminaire Cassettes RNG
        {
            ProceduralDojoRng lumRng(cfg.subSeeds.luminaireSeed);
            cfg.luminaireLayout       = static_cast<LuminaireLayoutKind>(lumRng.nextInt(0, 2));
            cfg.luminaireTrackCount   = (cfg.luminaireLayout == LuminaireLayoutKind::CentralSpineGrid) ? 1u : 2u;
            cfg.luminaireTrackSpacing = cfg.halfWidth * lumRng.nextFloat(0.34f, 0.46f);
            cfg.luminaireWidth        = lumRng.nextFloat(0.85f, 1.35f);
            cfg.luminaireLengthFrac   = lumRng.nextFloat(0.62f, 0.80f);
            cfg.luminaireBaffleCount  = static_cast<std::uint32_t>(lumRng.nextInt(2, 5));
            cfg.enableCeilingOculus   = lumRng.nextBool(0.55f);
            cfg.ceilingOculusHeight   = lumRng.nextFloat(0.45f, 0.72f);
        }

        // 9. Theme & Material Palette RNG
        {
            ProceduralDojoRng themeRng(masterSeed ^ 0x517cc1b727220a95ULL);
            const int themeVariant = themeRng.nextInt(0, 3);
            if (themeVariant == 0) {
                cfg.seedLabel        = "room01-steel-cyan-crimson";
                cfg.structuralColor  = {0.25f, 0.28f, 0.34f, 1.0f};
                cfg.panelColor       = {0.34f, 0.45f, 0.56f, 1.0f};
                cfg.warmTrimColor    = {0.48f, 0.34f, 0.22f, 1.0f};
                cfg.accentColor      = {0.88f, 0.09f, 0.07f, 1.0f};
                cfg.accentEmission   = {0.95f, 0.08f, 0.05f};
                cfg.luminaireColor   = {0.86f, 0.93f, 1.00f, 1.0f};
                cfg.luminaireEmission = {2.20f, 2.50f, 3.00f};
            } else if (themeVariant == 1) {
                cfg.seedLabel        = "stealth-titanium-amber";
                cfg.structuralColor  = {0.17f, 0.19f, 0.23f, 1.0f};
                cfg.panelColor       = {0.23f, 0.27f, 0.32f, 1.0f};
                cfg.warmTrimColor    = {0.52f, 0.38f, 0.20f, 1.0f};
                cfg.accentColor      = {0.95f, 0.62f, 0.10f, 1.0f};
                cfg.accentEmission   = {1.70f, 1.10f, 0.18f};
                cfg.luminaireColor   = {1.00f, 0.95f, 0.85f, 1.0f};
                cfg.luminaireEmission = {2.80f, 2.60f, 2.10f};
            } else if (themeVariant == 2) {
                cfg.seedLabel        = "orbital-ceramic-cobalt";
                cfg.structuralColor  = {0.50f, 0.54f, 0.58f, 1.0f};
                cfg.panelColor       = {0.34f, 0.40f, 0.48f, 1.0f};
                cfg.warmTrimColor    = {0.56f, 0.40f, 0.26f, 1.0f};
                cfg.accentColor      = {0.06f, 0.74f, 0.96f, 1.0f};
                cfg.accentEmission   = {0.10f, 1.45f, 2.10f};
                cfg.luminaireColor   = {0.90f, 0.96f, 1.00f, 1.0f};
                cfg.luminaireEmission = {2.40f, 2.75f, 3.15f};
            } else {
                cfg.seedLabel        = "foundry-graphite-emerald";
                cfg.structuralColor  = {0.20f, 0.23f, 0.26f, 1.0f};
                cfg.panelColor       = {0.26f, 0.32f, 0.34f, 1.0f};
                cfg.warmTrimColor    = {0.44f, 0.32f, 0.22f, 1.0f};
                cfg.accentColor      = {0.10f, 0.86f, 0.42f, 1.0f};
                cfg.accentEmission   = {0.14f, 1.55f, 0.58f};
                cfg.luminaireColor   = {0.88f, 0.96f, 0.92f, 1.0f};
                cfg.luminaireEmission = {2.20f, 2.60f, 2.40f};
            }

            cfg.structuralColor = mgfx::math::vec4(
                themeRng.jitterColor(mgfx::math::vec3(cfg.structuralColor), 0.025f), 1.0f);
            cfg.panelColor = mgfx::math::vec4(
                themeRng.jitterColor(mgfx::math::vec3(cfg.panelColor), 0.025f), 1.0f);
        }

        return cfg;
    }

    [[nodiscard]] static ProceduralDojoConfig generate(std::string_view seedStr) {
        ProceduralDojoConfig cfg = generate(ProceduralDojoRng::hashString64(seedStr));
        cfg.seedLabel = std::string(seedStr);
        return cfg;
    }
};

}  // namespace mdojo::procedural
