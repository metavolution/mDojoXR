#pragma once
//
// mgfx/procedural/SpaceshipDojoRoomHost.h — GPU Lifecycle Host, ISceneContributor
// Adapter, and Keepout-Aware Presentation Bridge for SpaceshipDojoRoom.
//
// ─────────────────────────────────────────────────────────────────────────────
// ARCHITECTURAL ROLE & SEPARATION OF CONCERNS
// ─────────────────────────────────────────────────────────────────────────────
//
// 1. `SpaceshipDojoRoom.h` (Layer 2 — `mgfx_scene`) is a 100% renderer-free,
//    pure CPU mathematical generator producing `ProceduralRoomState` and
//    `scene::Scene` with zero Vulkan or `Engine` dependencies.
//
// 2. `SpaceshipDojoRoomHost.h` (Layer 3 — `mgfx_vk`) bridges that pure
//    mathematical state into the live Vulkan renderer (`mgfx::Engine`,
//    `mgfx::Drawable`, `mgfx::scene::SceneHandle`, `mgfx::Camera`, and
//    `mgfx::scene::ISceneContributor`):
//      * Value-only semantic configuration (`DojoSanctuarySemanticConfig`)
//        that survives Vulkan/OpenCL device-island replacement.
//      * Non-blocking GPU retirement queue (`engine.tryRetireScene`) so live
//        seed, density (rho), or performance tier (Low/Medium/High) changes
//        never destroy in-flight descriptors or meshes.
//      * Sanctuary coordinate alignment mapping the room's longitudinal
//        `CenterSanctuary` spine (0, floorY, zMid) directly to any caller's
//        stage origin (e.g., `SculpturePresentationDirector`'s `y = -0.28m`).
//      * Keepout-Ideal (`KeepoutIdeal`) camera trajectory projection so
//        orbital, helical, and Catmull-Rom spline cameras never clip through
//        traverse structural ribs, Cyber-Torii lintels, or alcove monoliths.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "mgfx/Engine.h"
#include "mgfx/procedural/SpaceshipDojoRoom.h"
#include "mgfx/scene/ISceneContributor.h"
#include "mgfx/scene/SceneHandle.h"

namespace mgfx::procedural {

// Curated architectural sanctuary modes for presentation directors & demos.
enum class DojoSanctuaryPreset : std::uint8_t {
    None                   = 0, // Disabled: caller uses bare ground plane or external scene
    CanonicalRoom01        = 1, // Pure Part 1 base room matching room01-complete.glb
    ZenSanctuaryDojo       = 2, // Part 1 (Cyber-Torii + Kumiko-Shoji) + 3-pass Zen Sanctuary Semiring
    CrystalOvergrowth      = 3, // Part 1 + 3-pass recursive piezoelectric crystal & geode overgrowth
    CustomRecipe           = 4, // Caller-supplied DojoRoomRecipe
    MultiRoomTempleComplex = 5, // Part 3 4-room connected temple complex (Airlock -> Sanctuary -> Rotunda -> Arboretum)
    CruciformTempleComplex = 6, // Part 3 6-room branching cruciform/mandala complex with ±X lateral transept wings
};

[[nodiscard]] constexpr std::string_view name(DojoSanctuaryPreset preset) noexcept {
    switch (preset) {
        case DojoSanctuaryPreset::None:                   return "None";
        case DojoSanctuaryPreset::CanonicalRoom01:        return "CanonicalRoom01";
        case DojoSanctuaryPreset::ZenSanctuaryDojo:       return "ZenSanctuaryDojo";
        case DojoSanctuaryPreset::CrystalOvergrowth:      return "CrystalOvergrowth";
        case DojoSanctuaryPreset::CustomRecipe:           return "CustomRecipe";
        case DojoSanctuaryPreset::MultiRoomTempleComplex: return "MultiRoomTempleComplex";
        case DojoSanctuaryPreset::CruciformTempleComplex: return "CruciformTempleComplex";
    }
    return "None";
}

// Value-only semantic state describing the procedural sanctuary configuration.
// Deliberately contains no Vulkan handles, material slots, or transient buffers
// so presentation directors can snapshot/restore it across device resets.
struct DojoSanctuarySemanticConfig final {
    DojoSanctuaryPreset preset                   = DojoSanctuaryPreset::None;
    std::uint64_t       seed                     = 0xD010'50AC'E5E2'2026ULL;
    DojoPerformanceTier tier                     = DojoPerformanceTier::Medium;
    float               featureDensity           = 1.0f;
    bool                constrainCameraToKeepout = true;
    bool                mergeSanctuaryLights     = true;

    [[nodiscard]] constexpr bool operator==(
        const DojoSanctuarySemanticConfig& other) const noexcept = default;
};

// Harmonic modulation signals coupling live mathematical sculpture / audio
// invariants to the sanctuary's emissive & kinetic elements.
struct DojoSanctuaryDynamicModulation final {
    float crimsonPlasmaPulse   = 1.0f; // Multiplier for lateral crimson plasma conduits
    float mandalaAngularPhase  = 0.0f; // Rotation angle (radians) for holographic mandalas
    float monolithHoverOffsetY = 0.0f; // Vertical diamagnetic hover offset (meters)
    float karesansuiWavePhase  = 0.0f; // Phase shift for raked gravel / water basin shimmer
};

//Builds a `DojoRoomRecipe` from a `DojoSanctuarySemanticConfig`.
[[nodiscard]] DojoRoomRecipe makeRecipeFromSemanticConfig(
    const DojoSanctuarySemanticConfig& config);

// Replays any `scene::SceneHandle` onto a `Drawable` using the canonical
// mGFX instanced / rigid-temporal / translucent dispatch contract.
void drawAdoptedSceneHandle(
    Drawable& d,
    const scene::SceneHandle& handle,
    const math::mat4& worldTransform = math::mat4(1.0f));

class SpaceshipDojoRoomHost final : public scene::ISceneContributor {
public:
    SpaceshipDojoRoomHost() = default;
    ~SpaceshipDojoRoomHost() override = default;

    SpaceshipDojoRoomHost(const SpaceshipDojoRoomHost&) = delete;
    SpaceshipDojoRoomHost& operator=(const SpaceshipDojoRoomHost&) = delete;
    SpaceshipDojoRoomHost(SpaceshipDojoRoomHost&&) noexcept = default;
    SpaceshipDojoRoomHost& operator=(SpaceshipDojoRoomHost&&) noexcept = default;

    // Applies a value-only semantic configuration on the owner thread outside
    // frame recording. If the configuration matches the active state and a
    // valid GPU handle is already adopted, this is a fast no-op (aside from
    // draining any previously queued retirement handles).
    bool configure(Engine& engine, const DojoSanctuarySemanticConfig& config);

    // Rebuilds the procedural room from an explicit `DojoRoomRecipe` and adopts
    // it into `engine`, queueing any previous `SceneHandle` for safe retirement.
    // Both room and complex rebuilds retain immutable cooked texture payloads
    // so later contributor snapshots can be adopted after encoded cleanup.
    // A preparation or adoption exception leaves the active scene unchanged.
    // The superseded handle is drained by a later rebuild, configure, or drain.
    bool rebuild(Engine& engine,
                 const DojoRoomRecipe& recipe,
                 const DojoSanctuarySemanticConfig& semanticTag = {
                     .preset = DojoSanctuaryPreset::CustomRecipe});

    // Rebuilds a multi-room Spaceship Temple Complex from a `DojoTempleComplexRecipe`
    // and adopts the unified scene into `engine` with per-room portal culling metadata.
    bool rebuildComplex(Engine& engine,
                        const DojoTempleComplexRecipe& complexRecipe,
                        const DojoSanctuarySemanticConfig& semanticTag = {
                            .preset = DojoSanctuaryPreset::MultiRoomTempleComplex});

    // Queues the active GPU handle (if any) for non-blocking retirement via
    // `Engine::tryRetireScene` and marks the host inactive.
    void retire(Engine& engine);

    // Attempts to retire any previously superseded `SceneHandle` instances
    // via `Engine::tryRetireScene`. Safe to call once per frame outside
    // frame recording.
    void drainRetiredHandles(Engine& engine);

    [[nodiscard]] bool hasAdoptedScene() const noexcept {
        return m_active && (!m_activeHandle.objects.empty() || !m_activeHandle.meshes.empty());
    }

    [[nodiscard]] bool isMultiRoomComplex() const noexcept {
        return m_isComplex && !m_complexState.placedRooms.empty();
    }

    [[nodiscard]] const ProceduralTempleComplexState& complexState() const noexcept {
        return m_complexState;
    }

    [[nodiscard]] const DojoSanctuarySemanticConfig& semanticConfig() const noexcept {
        return m_semanticConfig;
    }

    [[nodiscard]] const ProceduralRoomState& roomState() const noexcept {
        return m_state;
    }

    [[nodiscard]] const DojoRoomReport& report() const noexcept {
        return m_state.report;
    }

    [[nodiscard]] const scene::SceneHandle& sceneHandle() const noexcept {
        return m_activeHandle;
    }

    [[nodiscard]] std::size_t pendingRetirementCount() const noexcept {
        return m_pendingRetirement.size();
    }

    // Computes the world-space transform that aligns the procedural room's
    // longitudinal `CenterSanctuary` floor midpoint `(0, floorY, zMid)` with
    // `targetFloorOrigin` (e.g. `(0.0f, -0.28f, 0.0f)` in SculpturePresentationDirector).
    [[nodiscard]] math::mat4 sanctuaryAlignmentTransform(
        const math::vec3& targetFloorOrigin = math::vec3(0.0f, -0.28f, 0.0f),
        float uniformScale = 1.0f) const noexcept;

    // Issues resident opaque batches and dynamic draws using worldTransform.
    // Individual resident ranges retain source visibility/modulation identity;
    // external resident draws do not currently provide rigid temporal history.
    void draw(Drawable& d, const math::mat4& worldTransform = math::mat4(1.0f)) const;

    // Issues all room draws aligned so the room's `CenterSanctuary` floor
    // coincides with `targetFloorOrigin`.
    void drawAlignedToFloorOrigin(
        Drawable& d,
        const math::vec3& targetFloorOrigin = math::vec3(0.0f, -0.28f, 0.0f),
        float uniformScale = 1.0f) const;

    // Portal-aware visibility-gated draw: when `isMultiRoomComplex()` is true,
    // evaluates `evaluateTempleComplexVisibility` in room/complex space and only
    // submits `SceneObject` ranges belonging to visible rooms and open portal collars.
    // Returns the number of rooms submitted.
    std::size_t drawPortalCulled(
        Drawable& d,
        const Camera& camera,
        float aspect = 1.7777778f,
        const math::mat4& worldTransform = math::mat4(1.0f)) const;

    std::size_t drawAlignedPortalCulled(
        Drawable& d,
        const Camera& camera,
        float aspect = 1.7777778f,
        const math::vec3& targetFloorOrigin = math::vec3(0.0f, -0.28f, 0.0f),
        float uniformScale = 1.0f) const;

    // Samples a world-aligned, collision-free Catmull-Rom spline camera track
    // traversing through all rooms and open portals in the active complex or room.
    [[nodiscard]] std::vector<math::vec3> sampleCameraTrackWorld(
        const math::vec3& targetFloorOrigin = math::vec3(0.0f, -0.28f, 0.0f),
        float uniformScale = 1.0f,
        std::size_t samplesPerRoom = 16) const noexcept;

    // Merges the room's procedural punctual lights (transformed by `worldTransform`)
    // into `ioRegistry`, returning the number of lights merged.
    std::uint32_t mergeSanctuaryLights(
        pbr::LightSourceRegistry& ioRegistry,
        const math::mat4& worldTransform = math::mat4(1.0f)) const noexcept;

    // Smoothly constrains a camera's eye position to stay within the room's
    // navigable interior corridor (`KeepoutIdeal` & hull clearance) so orbital,
    // helical, and spline cameras do not clip into ribs or alcove monoliths.
    [[nodiscard]] Camera constrainCameraToKeepout(
        const Camera& camera,
        const math::vec3& targetFloorOrigin = math::vec3(0.0f, -0.28f, 0.0f),
        float uniformScale = 1.0f,
        float safetyRadius = 0.45f) const noexcept;

    // Evaluates the spatially blended `pbr::Atmosphere` at the camera's world
    // eye position across the active room or multi-room temple complex, including
    // smooth C^1 interpolation across open portal thresholds and subtle breathing
    // pulse modulation from `m_dynamicModulation`.
    [[nodiscard]] pbr::Atmosphere evaluateAtmosphereForCamera(
        const Camera& camera,
        const math::vec3& targetFloorOrigin = math::vec3(0.0f, -0.28f, 0.0f),
        float uniformScale = 1.0f) const noexcept;

    // Evaluates harmonic modulation parameters driven by time and optional
    // sculpture/audio resonance energy in [0, 1].
    [[nodiscard]] static DojoSanctuaryDynamicModulation evaluateDynamicModulation(
        float timeSeconds,
        float resonanceEnergy = 0.0f) noexcept;

    // Updates or sets the active kinetic & emissive modulation state applied
    // during `draw` / `drawPortalCulled` without re-uploading any GPU buffers.
    void setDynamicModulation(const DojoSanctuaryDynamicModulation& mod) noexcept {
        m_dynamicModulation = mod;
    }

    void updateDynamicModulation(float timeSeconds, float resonanceEnergy = 0.0f) noexcept {
        m_dynamicModulation = evaluateDynamicModulation(timeSeconds, resonanceEnergy);
    }

    [[nodiscard]] const DojoSanctuaryDynamicModulation& dynamicModulation() const noexcept {
        return m_dynamicModulation;
    }

    // ─── mgfx::scene::ISceneContributor Interface ───────────────────────────
    [[nodiscard]] std::string_view contributorName() const noexcept override {
        return "mgfx::procedural::SpaceshipDojoRoomHost";
    }

    [[nodiscard]] bool isContributorActive() const noexcept override {
        return m_active && !m_state.scene.objects.empty();
    }

    [[nodiscard]] math::BoundingSphere boundingSphere() const noexcept override;
    void getBoundingAABB(math::vec3& outMin, math::vec3& outMax) const noexcept override;
    void contribute(scene::Scene& scene, const math::mat4& rootTransform = math::mat4(1.0f)) override;
    [[nodiscard]] std::span<const math::vec3> instanceVelocities() const noexcept override {
        return m_instanceVelocities;
    }

private:
    enum class SanctuaryObjectRole : std::uint8_t {
        StaticArchitecture   = 0,
        CrimsonPlasmaAccent  = 1,
        HolographicMandala   = 2,
        LevitatingMonolith   = 3,
        PiezoelectricCrystal = 4,
    };

    static std::vector<SanctuaryObjectRole> classifySceneObjects(ProceduralRoomState& state);
    void drawPresentedObject(Drawable& d, std::size_t objectIndex,
                             const math::mat4& worldTransform) const;
    void validateReplacement(Engine& engine) const;
    void reserveRetirementSlot();
    void publishCandidate(ProceduralRoomState&& state,
                          ProceduralTempleComplexState&& complexState,
                          std::vector<SanctuaryObjectRole>&& roles,
                          std::vector<math::vec3>&& velocities,
                          DojoSanctuarySemanticConfig semanticConfig,
                          bool isComplex,
                          scene::SceneHandle&& handle) noexcept;

    DojoSanctuarySemanticConfig      m_semanticConfig{};
    DojoSanctuaryDynamicModulation   m_dynamicModulation{};
    ProceduralRoomState              m_state{};
    ProceduralTempleComplexState     m_complexState{};
    scene::SceneHandle               m_activeHandle{};
    std::vector<SanctuaryObjectRole> m_objectRoles;
    std::vector<scene::SceneHandle>  m_pendingRetirement;
    std::vector<math::vec3>          m_instanceVelocities;
    bool                             m_isComplex = false;
    bool                             m_active = false;
};

} // namespace mgfx::procedural
