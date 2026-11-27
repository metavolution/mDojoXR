#include "mgfx/procedural/SpaceshipDojoRoomHost.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/Drawable.h"
#include "mgfx/scene/AssetValidation.h"
#include "mgfx/scene/EmbeddedSceneSourcesGuard.h"
#include "mgfx/scene/SceneDraw.h"
#include "mgfx/scene/TextureDecode.h"
#include "mgfx/scene/TextureMipChain.h"
#include "mgfx/scene/TexturePayload.h"
#include "mgfx/vk/AsyncUploader.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/FrameLoop.h"
#include "../scene/TexturePreparationWorkspace.h"
#include "../scene_adopt/MaterialClassifier.h"
#include "../scene_adopt/ScenePayloadAdmission.h"

namespace mgfx::procedural {

DojoRoomRecipe makeRecipeFromSemanticConfig(const DojoSanctuarySemanticConfig& config) {
    switch (config.preset) {
        case DojoSanctuaryPreset::None:
        case DojoSanctuaryPreset::CanonicalRoom01: {
            DojoRoomRecipe r = makeCanonicalRoom01Recipe(config.seed, config.tier);
            r.baseRoom.featureDensity = config.featureDensity;
            return r;
        }
        case DojoSanctuaryPreset::ZenSanctuaryDojo:
        case DojoSanctuaryPreset::CustomRecipe:
        case DojoSanctuaryPreset::MultiRoomTempleComplex:
        case DojoSanctuaryPreset::CruciformTempleComplex:
            return makeZenSanctuaryDojoRecipe(config.seed, config.tier, config.featureDensity);
        case DojoSanctuaryPreset::CrystalOvergrowth:
            return makeCrystalOvergrowthRecipe(config.seed, config.tier, config.featureDensity);
    }
    return makeZenSanctuaryDojoRecipe(config.seed, config.tier, config.featureDensity);
}

namespace {

// Cook before adoption consumes embedded registrations. The resulting payloads
// are shared by retained scenes and later contributor snapshots.
void prepareRetainedSceneTextures(scene::Scene& source, Engine& engine) {
    scene::EmbeddedSceneSourcesGuard sourcesGuard(source);
    if (scene::validateScene(source).hasErrors())
        throw std::invalid_argument("Engine::adopt: invalid scene provided");

    const auto& cfg = engine.config();
    const auto dimension = std::min(cfg.maxTextureDimension,
        engine.context().device().properties().limits.maxImageDimension2D);
    if (dimension == 0)
        throw std::runtime_error("Engine::adopt: device has no supported texture dimension");
    const scene::TextureDecodeLimits limits{cfg.maxDecodedTextureBytes, dimension};
    auto admission = scene_adopt::admitScenePayload(
        source, cfg.quality.refractionEnabled, cfg.maxSceneAdoptionPayloadBytes, limits);
    const auto encodings = scene_adopt::selectSceneNormalMipEncodings(source, cfg.adoptNormalMeanMips);

    for (std::size_t i = 0; i < source.textures.size(); ++i) {
        auto& texture = source.textures[i];
        if (texture.preparedPayload) continue;
        if (!texture.verifiedContentSha256.empty())
            throw std::invalid_argument("Engine::adopt: verified texture content requires an immutable prepared payload");
        auto& admitted = admission.textureInputs[i];
        const auto probe = admitted.probe;
        const auto footprint = scene::detail::rgba8MipFootprint(
            probe.width, probe.height, texture.mip != scene::TextureSource::MipFilter::Disabled);
        constexpr std::size_t metadataPerLevel = sizeof(scene::TextureMipSlice) +
            sizeof(vk::ImageUploadRegion) + sizeof(VkBufferImageCopy);
        if (footprint.levels > std::numeric_limits<std::size_t>::max() / metadataPerLevel)
            throw std::overflow_error("texture preparation workspace overflow");
        const auto metadata = std::size_t(footprint.levels) * metadataPerLevel;
        const auto meanScratch = footprint.levels > 1u &&
            encodings[i] == scene::TextureNormalEncoding::Rgba8Mean
                ? scene::normalMeanScratchBytes(probe.width, probe.height) : 0u;
        const auto workspace = scene::detail::checkedWorkspaceAdd(
            scene::detail::checkedWorkspaceAdd(
                scene::detail::checkedWorkspaceAdd(footprint.baseBytes, footprint.chainBytes), metadata),
            meanScratch);
        if (footprint.baseBytes > cfg.maxConcurrentDecodedTextureBytes ||
            workspace > cfg.maxTexturePreparationWorkspaceBytes)
            throw scene::TextureDecodeCapacityError("texture exceeds concurrent preparation budget");

        const scene::TextureDecodeLimits admittedLimits{
            std::min(limits.maxDecodedBytes, footprint.baseBytes),
            std::min(limits.maxDimension, std::max(probe.width, probe.height))};
        auto input = std::move(admitted.input);
        const auto decoded = input.decode(admittedLimits);
        if (decoded.ok && (decoded.width != probe.width || decoded.height != probe.height))
            throw scene::TextureDecodeCapacityError("texture extent changed after admission probe");
        texture.preparedPayload = std::make_shared<const scene::TexturePayload>(
            scene::TexturePayload::fromDecodedRgba8(decoded, texture, encodings[i]));
    }
    // Aliased source URIs stay registered until every slot has been cooked.
    sourcesGuard.release();
    for (auto& texture : source.textures)
        if (texture.uri.starts_with("embedded://")) texture.uri.clear();
}

bool hasSceneOwnership(const scene::SceneHandle& handle) noexcept {
    return handle.m_matLib || !handle.materials.empty() || !handle.meshes.empty()
        || !handle.objects.empty() || !handle.staticOpaqueBatches.empty()
        || handle.staticInstanceBuffer || handle.jointPalette
        || (handle.textures && !handle.textures->empty());
}

math::vec3 computeSanctuaryAnchorCenter(
    bool isComplex,
    const ProceduralTempleComplexState& complexState,
    const ProceduralRoomState& roomState) noexcept {
    if (isComplex && !complexState.placedRooms.empty()) {
        // Align to the ZenSanctuaryHall (Node 1) or the midpoint of the first sanctuary module
        const std::size_t focusIdx = (complexState.placedRooms.size() > 1U) ? 1U : 0U;
        const auto& room = complexState.placedRooms[focusIdx];
        const float zMid = 0.5f * (room.worldKeepout.zMin + room.worldKeepout.zMax);
        return math::vec3(0.0f, room.worldKeepout.floorY, zMid);
    }
    const auto& p = roomState.params;
    const float zStart = -p.entryMarginZ;
    const float zEnd   = static_cast<float>(p.bayCount) * p.bayLength - p.entryMarginZ;
    const float zMid   = 0.5f * (zStart + zEnd);
    return math::vec3(0.0f, p.floorY, zMid);
}

} // namespace

void drawAdoptedSceneHandle(
    Drawable& d,
    const scene::SceneHandle& handle,
    const math::mat4& worldTransform) {
    scene::drawSceneHandle(d, handle, worldTransform);
}

void SpaceshipDojoRoomHost::drainRetiredHandles(Engine& engine) {
    for (std::size_t i = 0U; i < m_pendingRetirement.size();) {
        if (engine.tryRetireScene(m_pendingRetirement[i])) {
            // Remove each consumed handle immediately, so an exception from a
            // later retirement cannot leave moved-from entries in the queue.
            m_pendingRetirement.erase(m_pendingRetirement.begin() + i);
        } else {
            ++i;
        }
    }
}

void SpaceshipDojoRoomHost::retire(Engine& engine) {
    if (hasSceneOwnership(m_activeHandle)) {
        validateReplacement(engine);
        reserveRetirementSlot();
        m_pendingRetirement.push_back(std::move(m_activeHandle));
    }
    m_isComplex = false;
    m_active = false;
    m_semanticConfig.preset = DojoSanctuaryPreset::None;
    drainRetiredHandles(engine);
}

bool SpaceshipDojoRoomHost::configure(
    Engine& engine,
    const DojoSanctuarySemanticConfig& config) {
    validateReplacement(engine);
    drainRetiredHandles(engine);

    if (config.preset == DojoSanctuaryPreset::None) {
        retire(engine);
        m_semanticConfig = config;
        return false;
    }

    if (m_active && m_semanticConfig == config && hasAdoptedScene()) {
        return true;
    }

    if (config.preset == DojoSanctuaryPreset::MultiRoomTempleComplex) {
        const DojoTempleComplexRecipe complexRecipe = makeCanonicalTempleComplexRecipe(
            config.seed, config.tier, config.featureDensity);
        return rebuildComplex(engine, complexRecipe, config);
    }

    if (config.preset == DojoSanctuaryPreset::CruciformTempleComplex) {
        const DojoTempleComplexRecipe cruciformRecipe = makeCruciformTempleComplexRecipe(
            config.seed, config.tier, config.featureDensity);
        return rebuildComplex(engine, cruciformRecipe, config);
    }

    const DojoRoomRecipe recipe = makeRecipeFromSemanticConfig(config);
    return rebuild(engine, recipe, config);
}

std::vector<SpaceshipDojoRoomHost::SanctuaryObjectRole>
SpaceshipDojoRoomHost::classifySceneObjects(ProceduralRoomState& state) {
    const std::size_t n = state.scene.objects.size();
    std::vector<SanctuaryObjectRole> roles(n, SanctuaryObjectRole::StaticArchitecture);

    for (std::size_t i = 0; i < n; ++i) {
        auto& obj = state.scene.objects[i];
        // Portal visibility and modulation address source objects separately.
        // Keep each object's resident batches addressable without re-uploading.
        obj.preserveIndividualReplay = true;
        const auto matIdx = obj.material;
        if (matIdx == static_cast<scene::MaterialIndex>(DojoMaterialKind::CrimsonPlasmaLight)) {
            roles[i] = SanctuaryObjectRole::CrimsonPlasmaAccent;
        } else if (matIdx == static_cast<scene::MaterialIndex>(DojoMaterialKind::HolographicMandala)) {
            roles[i] = SanctuaryObjectRole::HolographicMandala;
        } else if (matIdx == static_cast<scene::MaterialIndex>(DojoMaterialKind::PiezoelectricCrystal)) {
            roles[i] = SanctuaryObjectRole::PiezoelectricCrystal;
        } else if (matIdx == static_cast<scene::MaterialIndex>(DojoMaterialKind::MossBasaltZenStone)) {
            // Distinguish levitating alcove monoliths from floor boulders via mesh name
            if (obj.mesh >= 0 && static_cast<std::size_t>(obj.mesh) < state.scene.meshes.size()) {
                const std::string& meshName = state.scene.meshes[static_cast<std::size_t>(obj.mesh)].name;
                if (meshName.find("Monolith") != std::string::npos) {
                    roles[i] = SanctuaryObjectRole::LevitatingMonolith;
                }
            }
        }
    }
    return roles;
}

void SpaceshipDojoRoomHost::validateReplacement(Engine& engine) const {
    if (engine.frameLoop().frameActive()) {
        throw std::logic_error("scene replacement must run outside frame recording");
    }
    const auto validateOwner = [&engine](const scene::SceneHandle& handle) {
        if (hasSceneOwnership(handle) && handle.m_matLib != engine.materials()) {
            throw std::invalid_argument("scene retirement requires this Engine's adopted scene");
        }
    };
    validateOwner(m_activeHandle);
    for (const auto& handle : m_pendingRetirement) validateOwner(handle);
}

void SpaceshipDojoRoomHost::reserveRetirementSlot() {
    if (m_pendingRetirement.size() == m_pendingRetirement.max_size()) {
        throw std::length_error("scene retirement queue is full");
    }
    m_pendingRetirement.reserve(m_pendingRetirement.size() + 1U);
}

void SpaceshipDojoRoomHost::publishCandidate(
    ProceduralRoomState&& state,
    ProceduralTempleComplexState&& complexState,
    std::vector<SanctuaryObjectRole>&& roles,
    std::vector<math::vec3>&& velocities,
    DojoSanctuarySemanticConfig semanticConfig,
    bool isComplex,
    scene::SceneHandle&& handle) noexcept {
    static_assert(std::is_nothrow_move_assignable_v<ProceduralRoomState>);
    static_assert(std::is_nothrow_move_assignable_v<ProceduralTempleComplexState>);
    static_assert(std::is_nothrow_move_assignable_v<std::vector<SanctuaryObjectRole>>);
    static_assert(std::is_nothrow_move_assignable_v<std::vector<math::vec3>>);
    static_assert(std::is_nothrow_copy_constructible_v<DojoSanctuarySemanticConfig>);
    static_assert(std::is_nothrow_copy_assignable_v<DojoSanctuarySemanticConfig>);
    static_assert(std::is_nothrow_move_constructible_v<scene::SceneHandle>);
    static_assert(std::is_nothrow_move_assignable_v<scene::SceneHandle>);

    // Callers reserve this slot before adoption. No allocation or retirement
    // call may interrupt publication after the candidate has been adopted.
    if (hasSceneOwnership(m_activeHandle)) {
        m_pendingRetirement.push_back(std::move(m_activeHandle));
    }
    m_state = std::move(state);
    m_complexState = std::move(complexState);
    m_objectRoles = std::move(roles);
    m_instanceVelocities = std::move(velocities);
    m_semanticConfig = semanticConfig;
    m_isComplex = isComplex;
    m_active = !handle.objects.empty();
    m_activeHandle = std::move(handle);
}

bool SpaceshipDojoRoomHost::rebuild(
    Engine& engine,
    const DojoRoomRecipe& recipe,
    const DojoSanctuarySemanticConfig& semanticTag) {
    validateReplacement(engine);
    drainRetiredHandles(engine);
    auto state = generateSpaceshipDojoRoom(recipe);
    prepareRetainedSceneTextures(state.scene, engine);
    ProceduralTempleComplexState complexState{};
    auto roles = classifySceneObjects(state);
    auto semanticConfig = semanticTag;
    if (semanticConfig.preset == DojoSanctuaryPreset::None) {
        semanticConfig.preset = DojoSanctuaryPreset::CustomRecipe;
    }
    semanticConfig.seed = recipe.baseRoom.seed;
    semanticConfig.tier = recipe.baseRoom.tier;
    semanticConfig.featureDensity = recipe.baseRoom.featureDensity;
    std::vector<math::vec3> velocities(state.report.totalInstances, math::vec3(0.0f));
    if (hasSceneOwnership(m_activeHandle)) {
        reserveRetirementSlot();
    }
    auto handle = engine.adopt(state.scene);
    publishCandidate(std::move(state), std::move(complexState), std::move(roles),
                     std::move(velocities), semanticConfig, false, std::move(handle));
    return m_active;
}

bool SpaceshipDojoRoomHost::rebuildComplex(
    Engine& engine,
    const DojoTempleComplexRecipe& complexRecipe,
    const DojoSanctuarySemanticConfig& semanticTag) {
    validateReplacement(engine);
    drainRetiredHandles(engine);
    auto complexState = generateSpaceshipTempleComplex(complexRecipe);
    prepareRetainedSceneTextures(complexState.mergedState.scene, engine);
    auto state = complexState.mergedState;
    auto roles = classifySceneObjects(state);
    auto semanticConfig = semanticTag;
    if (semanticConfig.preset == DojoSanctuaryPreset::None) {
        semanticConfig.preset = DojoSanctuaryPreset::MultiRoomTempleComplex;
    }
    semanticConfig.seed = complexState.recipe.seed;
    semanticConfig.tier = complexState.recipe.tier;
    semanticConfig.featureDensity = complexState.recipe.featureDensity;
    std::vector<math::vec3> velocities(state.report.totalInstances, math::vec3(0.0f));
    if (hasSceneOwnership(m_activeHandle)) {
        reserveRetirementSlot();
    }
    auto handle = engine.adopt(state.scene);
    publishCandidate(std::move(state), std::move(complexState), std::move(roles),
                     std::move(velocities), semanticConfig, true, std::move(handle));
    return m_active;
}

math::mat4 SpaceshipDojoRoomHost::sanctuaryAlignmentTransform(
    const math::vec3& targetFloorOrigin,
    float uniformScale) const noexcept {
    const float safeScale = std::max(uniformScale, 1e-4f);
    const math::vec3 roomSanctuaryCenter =
        computeSanctuaryAnchorCenter(m_isComplex, m_complexState, m_state);

    math::mat4 M(1.0f);
    M = glm::translate(M, targetFloorOrigin);
    M = glm::scale(M, math::vec3(safeScale));
    M = glm::translate(M, -roomSanctuaryCenter);
    return M;
}

void SpaceshipDojoRoomHost::drawPresentedObject(
    Drawable& d,
    std::size_t objectIndex,
    const math::mat4& worldTransform) const {
    const auto sourceIndex = m_activeHandle.objects[objectIndex].sourceObjectIndex;
    const SanctuaryObjectRole role = (sourceIndex < m_objectRoles.size())
        ? m_objectRoles[sourceIndex]
        : SanctuaryObjectRole::StaticArchitecture;
    math::mat4 placement = worldTransform;
    math::vec4 tint(1.0f);

    // Presentation policy is shared by full and portal-selected replay. The
    // canonical scene helper alone decides static/dynamic/skinned submission;
    // resident records already contain the authored object transform and tint.
    switch (role) {
        case SanctuaryObjectRole::CrimsonPlasmaAccent: {
            const float pulse = m_dynamicModulation.crimsonPlasmaPulse;
            tint = math::vec4(pulse, pulse, pulse, 1.0f);
            break;
        }
        case SanctuaryObjectRole::HolographicMandala:
            if (std::abs(m_dynamicModulation.mandalaAngularPhase) > 1e-5f)
                placement = glm::rotate(worldTransform, m_dynamicModulation.mandalaAngularPhase,
                                        math::vec3(0.0f, 1.0f, 0.0f));
            break;
        case SanctuaryObjectRole::LevitatingMonolith:
            if (std::abs(m_dynamicModulation.monolithHoverOffsetY) > 1e-5f)
                placement = glm::translate(worldTransform,
                    math::vec3(0.0f, m_dynamicModulation.monolithHoverOffsetY, 0.0f));
            break;
        case SanctuaryObjectRole::PiezoelectricCrystal: {
            const float shimmer = 1.0f + 0.12f * std::sin(m_dynamicModulation.karesansuiWavePhase * 2.0f);
            tint = math::vec4(shimmer, shimmer, shimmer, 1.0f);
            break;
        }
        case SanctuaryObjectRole::StaticArchitecture:
            break;
    }
    (void)scene::drawSceneObject(d, m_activeHandle, objectIndex, placement, tint);
}

void SpaceshipDojoRoomHost::draw(
    Drawable& d,
    const math::mat4& worldTransform) const {
    if (!hasAdoptedScene()) return;
    for (std::size_t i = 0; i < m_activeHandle.objects.size(); ++i) {
        drawPresentedObject(d, i, worldTransform);
    }
}

void SpaceshipDojoRoomHost::drawAlignedToFloorOrigin(
    Drawable& d,
    const math::vec3& targetFloorOrigin,
    float uniformScale) const {
    if (!hasAdoptedScene()) return;
    draw(d, sanctuaryAlignmentTransform(targetFloorOrigin, uniformScale));
}

std::size_t SpaceshipDojoRoomHost::drawPortalCulled(
    Drawable& d,
    const Camera& camera,
    float aspect,
    const math::mat4& worldTransform) const {
    if (!hasAdoptedScene()) return 0U;
    if (!isMultiRoomComplex()) {
        draw(d, worldTransform);
        return 1U;
    }

    // Transform camera eye & forward into the complex's local coordinate frame
    const math::mat4 invWorld = glm::inverse(worldTransform);
    const math::vec3 localEye = math::vec3(invWorld * math::vec4(camera.eye, 1.0f));
    const math::vec3 localTarget = math::vec3(invWorld * math::vec4(camera.target, 1.0f));
    math::vec3 localFwd = localTarget - localEye;
    const float fwdLen  = glm::length(localFwd);
    localFwd = (fwdLen > 1e-5f) ? (localFwd / fwdLen) : math::vec3(0.0f, 0.0f, 1.0f);

    const float fovYRad = std::clamp(camera.fovYRad, 0.25f, 2.6f);
    const std::vector<bool> visMask = evaluateTempleComplexVisibility(
        m_complexState, localEye, localFwd, fovYRad, aspect);

    std::size_t submittedRoomCount = 0U;
    const auto submitSourceRange = [&](std::size_t first, std::size_t count) {
        for (const auto& object : m_activeHandle.objectsInSourceRange(first, count)) {
            const auto index = static_cast<std::size_t>(&object - m_activeHandle.objects.data());
            drawPresentedObject(d, index, worldTransform);
        }
    };

    // 1. Submit all visible room modules
    for (std::size_t r = 0; r < m_complexState.placedRooms.size(); ++r) {
        if (r >= visMask.size() || !visMask[r]) continue;
        ++submittedRoomCount;
        const auto& room = m_complexState.placedRooms[r];
        submitSourceRange(room.firstObjectIndex, room.objectCount);
    }

    // 2. Submit any portal collar adjacent to a visible room
    for (const auto& pm : m_complexState.portals) {
        const bool fromVis = (pm.fromNodeIndex < visMask.size()) && visMask[pm.fromNodeIndex];
        const bool toVis   = (pm.toNodeIndex   < visMask.size()) && visMask[pm.toNodeIndex];
        if (!fromVis && !toVis) continue;

        submitSourceRange(pm.firstObjectIndex, pm.objectCount);
    }

    return submittedRoomCount;
}

std::size_t SpaceshipDojoRoomHost::drawAlignedPortalCulled(
    Drawable& d,
    const Camera& camera,
    float aspect,
    const math::vec3& targetFloorOrigin,
    float uniformScale) const {
    if (!hasAdoptedScene()) return 0U;
    return drawPortalCulled(
        d, camera, aspect, sanctuaryAlignmentTransform(targetFloorOrigin, uniformScale));
}

std::vector<math::vec3> SpaceshipDojoRoomHost::sampleCameraTrackWorld(
    const math::vec3& targetFloorOrigin,
    float uniformScale,
    std::size_t samplesPerRoom) const noexcept {
    const math::mat4 M = sanctuaryAlignmentTransform(targetFloorOrigin, uniformScale);
    if (isMultiRoomComplex()) {
        std::vector<math::vec3> pts = sampleTempleComplexCatmullRomTrack(m_complexState, samplesPerRoom);
        for (auto& p : pts) {
            p = math::vec3(M * math::vec4(p, 1.0f));
        }
        return pts;
    }

    // Single-room fallback spline along the central keepout corridor
    std::vector<math::vec3> pts;
    const auto& p = m_state.params;
    const float zStart = -p.entryMarginZ + 2.0f;
    const float zEnd   = static_cast<float>(p.bayCount) * p.bayLength - p.entryMarginZ - 2.0f;
    const std::size_t count = std::max<std::size_t>(4U, samplesPerRoom);
    pts.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(count - 1U);
        const math::vec3 localP(0.0f, p.floorY + 1.85f, glm::mix(zStart, zEnd, u));
        pts.push_back(math::vec3(M * math::vec4(localP, 1.0f)));
    }
    return pts;
}

std::uint32_t SpaceshipDojoRoomHost::mergeSanctuaryLights(
    pbr::LightSourceRegistry& ioRegistry,
    const math::mat4& worldTransform) const noexcept {
    if (!hasAdoptedScene() || m_activeHandle.lights.empty()) return 0U;

    std::vector<pbr::LightDescriptor> transformedLights;
    transformedLights.reserve(m_activeHandle.lights.size());
    const math::mat3 rotMatrix(worldTransform);

    for (const auto& srcLight : m_activeHandle.lights) {
        // Skip the room's directional light if the caller already installed a primary sun/key light in slot 0.
        if (srcLight.kind == pbr::LightKind::Directional
            && ioRegistry.slots[0].kind != pbr::LightKind::None) {
            continue;
        }
        pbr::LightDescriptor dst = srcLight;
        if (dst.kind == pbr::LightKind::Directional) {
            const math::vec3 d = rotMatrix * dst.positionOrDirection;
            const float len = glm::length(d);
            dst.positionOrDirection = (len > 1e-5f) ? (d / len) : math::vec3(0.0f, -1.0f, 0.0f);
        } else {
            const math::vec4 pw = worldTransform * math::vec4(dst.positionOrDirection, 1.0f);
            dst.positionOrDirection = math::vec3(pw.x, pw.y, pw.z);
            const math::vec3 sd = rotMatrix * dst.spotDirection;
            const float len = glm::length(sd);
            if (len > 1e-5f) dst.spotDirection = sd / len;
        }
        transformedLights.push_back(dst);
    }

    return ioRegistry.merge(transformedLights);
}

Camera SpaceshipDojoRoomHost::constrainCameraToKeepout(
    const Camera& camera,
    const math::vec3& targetFloorOrigin,
    float uniformScale,
    float safetyRadius) const noexcept {
    if (!m_active || !m_semanticConfig.constrainCameraToKeepout) {
        return camera;
    }

    const float safeScale = std::max(uniformScale, 1e-4f);
    const math::vec3 roomSanctuaryCenter =
        computeSanctuaryAnchorCenter(m_isComplex, m_complexState, m_state);

    // Transform camera eye into room/complex-local coordinates
    math::vec3 localEye = (camera.eye - targetFloorOrigin) / safeScale + roomSanctuaryCenter;

    if (isMultiRoomComplex()) {
        // Multi-Room Complex Keepout & Portal Corridor Constraint:
        // Allow seamless traversal across all longitudinal (+Z) and lateral (±X cruciform) rooms!
        float zStart = m_complexState.placedRooms.front().worldKeepout.zMin;
        float zEnd   = m_complexState.placedRooms.front().worldKeepout.zMax;
        for (const auto& r : m_complexState.placedRooms) {
            zStart = std::min(zStart, r.worldKeepout.zMin);
            zEnd   = std::max(zEnd,   r.worldKeepout.zMax);
        }
        const float zMargin = std::max(safetyRadius + 0.65f, 1.0f);
        localEye.z = std::clamp(localEye.z, zStart + zMargin, zEnd - zMargin);

        const std::size_t roomIdx = findContainingTempleRoomIndex(m_complexState, localEye);
        const auto& curRoom = m_complexState.placedRooms[roomIdx];
        const float minY = curRoom.worldKeepout.floorY + std::max(safetyRadius, 0.35f);
        const float maxY = curRoom.worldKeepout.ceilingY - std::max(safetyRadius + 0.25f, 0.55f);
        localEye.y = std::clamp(localEye.y, minY, maxY);

        // Check if inside an open longitudinal (±Z) or lateral (±X) portal collar
        bool inLongitudinalCollar = false;
        bool inLateralCollar      = false;
        float portalAllowedHalfW  = curRoom.worldKeepout.corridorHalfWidthX;
        float portalCenterVal     = curRoom.worldOffset.x;

        for (const auto& pm : m_complexState.portals) {
            if (pm.openRatio <= 0.05f) continue;
            const bool isLateralX = (pm.direction == TemplePortalDirection::StarboardPlusX ||
                                     pm.direction == TemplePortalDirection::PortMinusX);
            if (!isLateralX) {
                if (localEye.z >= pm.collarBoundsMin.z - 0.8f
                    && localEye.z <= pm.collarBoundsMax.z + 0.8f
                    && std::abs(localEye.x - pm.portalCenterWorld.x) <= pm.apertureHalfSize.x + 4.0f) {
                    inLongitudinalCollar = true;
                    portalCenterVal      = pm.portalCenterWorld.x;
                    portalAllowedHalfW   = std::max(
                        0.5f, pm.apertureHalfSize.x * pm.openRatio - safetyRadius);
                    break;
                }
            } else {
                float xMin = pm.collarBoundsMin.x - 4.5f;
                float xMax = pm.collarBoundsMax.x + 4.5f;
                if (pm.fromNodeIndex < m_complexState.placedRooms.size() &&
                    pm.toNodeIndex   < m_complexState.placedRooms.size()) {
                    const float fx = m_complexState.placedRooms[pm.fromNodeIndex].worldOffset.x;
                    const float tx = m_complexState.placedRooms[pm.toNodeIndex].worldOffset.x;
                    xMin = std::min(xMin, std::min(fx, tx));
                    xMax = std::max(xMax, std::max(fx, tx));
                }
                if (localEye.x >= xMin && localEye.x <= xMax
                    && std::abs(localEye.z - pm.portalCenterWorld.z) <= pm.apertureHalfSize.x + 3.0f) {
                    inLateralCollar    = true;
                    portalCenterVal    = pm.portalCenterWorld.z;
                    portalAllowedHalfW = std::max(
                        0.5f, pm.apertureHalfSize.x * pm.openRatio - safetyRadius);
                    break;
                }
            }
        }

        if (inLateralCollar) {
            localEye.z = std::clamp(localEye.z,
                                    portalCenterVal - portalAllowedHalfW,
                                    portalCenterVal + portalAllowedHalfW);
        } else {
            const float roomCenterX = inLongitudinalCollar ? portalCenterVal : curRoom.worldOffset.x;
            const float maxSafeX = inLongitudinalCollar
                ? portalAllowedHalfW
                : (curRoom.worldKeepout.corridorHalfWidthX + 3.2f);
            localEye.x = std::clamp(localEye.x, roomCenterX - maxSafeX, roomCenterX + maxSafeX);
        }
    } else {
        const auto& p = m_state.params;
        const float zStart = -p.entryMarginZ;
        const float zEnd   = static_cast<float>(p.bayCount) * p.bayLength - p.entryMarginZ;

        // 1. Keep camera inside the longitudinal bulkhead doors with safety margin
        const float zMargin = std::max(safetyRadius + 0.65f, 1.0f);
        localEye.z = std::clamp(localEye.z, zStart + zMargin, zEnd - zMargin);

        // 2. Keep camera above the walkway deck and below the overhead shoji-hex ceiling
        const float minY = p.floorY + std::max(safetyRadius, 0.35f);
        const float maxY = p.ceilingY - std::max(safetyRadius + 0.45f, 0.85f);
        localEye.y = std::clamp(localEye.y, minY, maxY);

        // 3. Lateral X constraint: allow free movement inside the central KeepoutIdeal
        //    spine and inner walkway, while preventing clipping into outer hull ribs.
        const float maxSafeX = std::max(
            p.corridorKeepoutHalfWidth,
            0.5f * p.walkwayWidth - (safetyRadius + 0.85f));
        localEye.x = std::clamp(localEye.x, -maxSafeX, maxSafeX);
    }

    // 4. Smoothly push camera eye out of any placed Pass-1 macro obstacle spheres
    for (const auto& obs : m_state.placedObstacles) {
        const math::vec3 center(obs.x, obs.y, obs.z);
        const float minDist = obs.w + safetyRadius;
        const math::vec3 delta = localEye - center;
        const float dist = glm::length(delta);
        if (dist < minDist) {
            const math::vec3 pushDir = (dist > 1e-4f)
                ? (delta / dist)
                : math::vec3((localEye.x >= 0.0f) ? -1.0f : 1.0f, 0.25f, 0.0f);
            localEye = center + glm::normalize(pushDir) * minDist;
        }
    }

    Camera constrained = camera;
    constrained.eye = (localEye - roomSanctuaryCenter) * safeScale + targetFloorOrigin;
    return constrained;
}

pbr::Atmosphere SpaceshipDojoRoomHost::evaluateAtmosphereForCamera(
    const Camera& camera,
    const math::vec3& targetFloorOrigin,
    float uniformScale) const noexcept {
    if (!m_active) {
        return m_state.scene.atmosphere;
    }

    const float safeScale = std::max(uniformScale, 1e-4f);
    const math::vec3 roomSanctuaryCenter =
        computeSanctuaryAnchorCenter(m_isComplex, m_complexState, m_state);
    const math::vec3 localEye =
        (camera.eye - targetFloorOrigin) / safeScale + roomSanctuaryCenter;

    pbr::Atmosphere atmos = isMultiRoomComplex()
        ? evaluateTempleComplexAtmosphere(m_complexState, localEye)
        : m_state.scene.atmosphere;

    atmos.pulse = std::clamp(0.5f + 0.5f * std::sin(m_dynamicModulation.karesansuiWavePhase), 0.0f, 1.0f);
    return atmos;
}

DojoSanctuaryDynamicModulation SpaceshipDojoRoomHost::evaluateDynamicModulation(
    float timeSeconds,
    float resonanceEnergy) noexcept {
    const float clampedEnergy = std::clamp(resonanceEnergy, 0.0f, 1.0f);
    DojoSanctuaryDynamicModulation mod{};
    mod.crimsonPlasmaPulse =
        1.0f + (0.18f + 0.45f * clampedEnergy) * std::sin(timeSeconds * 1.85f);
    mod.mandalaAngularPhase =
        timeSeconds * (0.35f + 0.65f * clampedEnergy);
    mod.monolithHoverOffsetY =
        (0.06f + 0.08f * clampedEnergy) * std::sin(timeSeconds * 1.15f);
    mod.karesansuiWavePhase =
        timeSeconds * (0.20f + 0.40f * clampedEnergy);
    return mod;
}

math::BoundingSphere SpaceshipDojoRoomHost::boundingSphere() const noexcept {
    const math::vec3 bMin = m_state.report.worldBoundsMin;
    const math::vec3 bMax = m_state.report.worldBoundsMax;
    const math::vec3 center = 0.5f * (bMin + bMax);
    const float radius = std::max(glm::length(bMax - center), 1.0f);
    return math::BoundingSphere{center, radius};
}

void SpaceshipDojoRoomHost::getBoundingAABB(
    math::vec3& outMin,
    math::vec3& outMax) const noexcept {
    outMin = m_state.report.worldBoundsMin;
    outMax = m_state.report.worldBoundsMax;
}

void SpaceshipDojoRoomHost::contribute(
    scene::Scene& scene,
    const math::mat4& rootTransform) {
    if (!isContributorActive()) return;

    const auto meshOffset = static_cast<scene::MeshIndex>(scene.meshes.size());
    const auto matOffset  = static_cast<scene::MaterialIndex>(scene.materials.size());
    const auto texOffset  = static_cast<scene::TextureIndex>(scene.textures.size());

    scene.textures.insert(
        scene.textures.end(),
        m_state.scene.textures.begin(),
        m_state.scene.textures.end());

    for (auto mat : m_state.scene.materials) {
        auto remapTex = [texOffset](scene::TextureIndex idx) -> scene::TextureIndex {
            return (idx >= 0) ? (idx + texOffset) : scene::kNoTexture;
        };
        mat.baseColor               = remapTex(mat.baseColor);
        mat.normal                  = remapTex(mat.normal);
        mat.metallicRoughness       = remapTex(mat.metallicRoughness);
        mat.emissive                = remapTex(mat.emissive);
        mat.occlusion               = remapTex(mat.occlusion);
        mat.transmissionTex         = remapTex(mat.transmissionTex);
        mat.specularTex             = remapTex(mat.specularTex);
        mat.specularColorTex        = remapTex(mat.specularColorTex);
        mat.thicknessTex            = remapTex(mat.thicknessTex);
        mat.iridescenceTex          = remapTex(mat.iridescenceTex);
        mat.iridescenceThicknessTex = remapTex(mat.iridescenceThicknessTex);
        mat.sheenColorTex           = remapTex(mat.sheenColorTex);
        mat.sheenRoughnessTex       = remapTex(mat.sheenRoughnessTex);
        mat.clearcoatTex            = remapTex(mat.clearcoatTex);
        mat.clearcoatRoughnessTex   = remapTex(mat.clearcoatRoughnessTex);
        mat.clearcoatNormalTex      = remapTex(mat.clearcoatNormalTex);
        mat.anisotropyTex           = remapTex(mat.anisotropyTex);
        scene.materials.push_back(std::move(mat));
    }

    scene.meshes.insert(
        scene.meshes.end(),
        m_state.scene.meshes.begin(),
        m_state.scene.meshes.end());

    for (auto obj : m_state.scene.objects) {
        if (obj.mesh >= 0) obj.mesh += meshOffset;
        if (obj.material >= 0) obj.material += matOffset;
        obj.transform = rootTransform * obj.transform;
        scene.objects.push_back(std::move(obj));
    }
}

} // namespace mgfx::procedural
