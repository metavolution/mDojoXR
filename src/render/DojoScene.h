#pragma once

// Product presentation composition root.
//
// DojoScene deliberately owns very little policy itself. Static/cosmetic world
// resources live in DojoEnvironmentPresentation; dynamic combat/training draw
// resources live in DojoGameplayPresentation. Both share one generation-local
// DojoAssetLibrary so cooked style payloads and loader state are reused without
// introducing a process-global asset manager.
//
// Per frame this class only composes the two domains:
//
//   scene.drawEnvironment(draw, time);                  // presentation world
//   drawDojoGameplay(draw, scene.gameplayDraw(), ...); // dynamic gameplay + bounded impact FX
//
// The split mirrors the durable architecture: environment failure may degrade
// cosmetics independently, while gameplay/session truth remains outside both.

#include <string>
#include <optional>

#include "assets/DojoAssetLibrary.h"
#include "render/DojoEnvironmentPresentation.h"
#include "render/DojoGameplayPresentation.h"
#include "render/DojoSceneAssetStatus.h"
#include "app/SceneAssetSelection.h"
#include "render/DojoSceneProfile.h"
#include "render/Room01sPrototypeGeneration.h"
#include "render/Room01sGameplayVisualIdentity.h"
#include "render/DojoStylePublicationIdentity.h"
#include "render/DojoStyleTexturePolicy.h"
#include "render/DojoVisualConfig.h"

namespace mdojo {

class DojoScene {
public:
    // Prepared inputs are synchronous construction borrows, never scene state.
    DojoScene(mgfx::Engine& engine,
              const std::string& roomAssetPath,
              const std::string& saberAssetPath,
              const DojoVisualConfig& visual = {},
              const DojoSceneProfile& profile = {},
              const style::SceneStyleAssetCache* reusableTextures = nullptr,
              const std::filesystem::path& themePath = {})
        : m_assets(reusableTextures, profile.stylePolicy.maxStyleTextureBytes),
          m_profile(profile),
          m_styleLoadPolicy(resolveDojoStyleTextureLoadPolicy(engine, m_profile, themePath)),
          m_environment(m_assets, engine, roomAssetPath, visual, m_profile, m_styleLoadPolicy),
          m_gameplay(m_assets, engine, saberAssetPath, m_profile, m_styleLoadPolicy, visual) {
        // Generated legacy rooms own scene handles rather than a LoadedAsset,
        // so their asset summary can legitimately have no source path. Cache
        // their effective identity separately, without changing asset status.
        m_roomName = m_environment.sceneAdoptionFacts().effectiveRoom;
        const auto& admittedSource = m_environment.roomAsset().summary.sourcePath;
        m_roomSourcePath = admittedSource.empty() ? roomAssetPath : admittedSource;
        // Both domains have finished synchronous CPU preparation/GPU adoption.
        // Only requested, admitted payloads survive into the live generation.
        m_assets.styleAssetCache().discardReusableSeeds();
    }

    DojoScene(const DojoScene&) = delete;
    DojoScene& operator=(const DojoScene&) = delete;

    void drawEnvironment(mgfx::Drawable& draw, float presentationTimeSeconds,
                         const mgfx::math::mat4& worldFromAuthored = mgfx::math::mat4(1.0f)) const {
        m_environment.draw(draw, presentationTimeSeconds, worldFromAuthored);
    }

    void drawGameplay(mgfx::Drawable& draw,
                      const SessionReadView& session,
                      const SpatialCoachingIntent& coaching,
                      const TrackingFrame& tracking,
                      const SaberTrail& saberTrail,
                      const GameplayImpactFx& impactFx) const {
        m_gameplay.draw(draw, session, coaching, tracking, saberTrail, impactFx);
    }

    [[nodiscard]] DojoGameplayDrawResources gameplayDraw() const noexcept {
        return m_gameplay.drawResources();
    }

    [[nodiscard]] const DojoGameplayPresentation& gameplayPresentation() const noexcept {
        return m_gameplay;
    }

    [[nodiscard]] const std::string& roomSourcePath() const noexcept {
        return m_roomSourcePath;
    }
    [[nodiscard]] const std::string& roomName() const noexcept {
        return m_roomName;
    }

    // Final asset outcome after CPU readiness, style preparation and actual GPU
    // publication. Aggregation lives here because this is the one place where
    // room and saber ownership domains intentionally meet.
    [[nodiscard]] DojoSceneAssetStatus assetStatus() const {
        const LoadedAsset& room = m_environment.roomAsset();
        const LoadedAsset& saber = m_gameplay.saberAsset();
        DojoSceneAssetStatus status = resolveDojoSceneAssetStatus(
            !room.summary.sourcePath.empty(), room.valid,
            room.readiness, room.gpuAdoptionFailed,
            saber.valid, saber.readiness, saber.gpuAdoptionFailed);

        if (isProceduralRoomRoute(room.summary.sourcePath))
            status.room = DojoRoomAssetState::ProceduralRequested;
        if (room.valid) {
            status.roomSurfaceDetail = classifyAssetSurfaceDetail(room.visualCapabilities);
            status.roomSurfaceDetailAvailable = true;
        }
        if (saber.valid) {
            status.saberSurfaceDetail = classifyAssetSurfaceDetail(saber.visualCapabilities);
            status.saberSurfaceDetailAvailable = true;
        }
        status.roomSourcePathSelected = !room.summary.sourcePath.empty();
        status.saberSourcePathSelected = !saber.summary.sourcePath.empty();
        status.roomSourcePathFingerprint = assetSourcePathFingerprint(room.summary.sourcePath);
        status.saberSourcePathFingerprint = assetSourcePathFingerprint(saber.summary.sourcePath);
        return status;
    }

    [[nodiscard]] const DojoSceneProfile& profile() const noexcept { return m_profile; }
    [[nodiscard]] std::optional<Room01sVisualIdentity> room01sVisualIdentity(
        bool translucentEnabled) const {
        const auto requestedRoom = m_environment.sceneAdoptionFacts().requestedRoom;
        if (!isRoom01sVisualWorkload(requestedRoom)) return std::nullopt;
        auto identity = m_environment.visualIdentity();
        const auto resources = m_gameplay.drawResources();
        applyRoom01sGameplayVisualIdentity(identity, resources, translucentEnabled);
        identity.reducedMeleeEmission =
            m_environment.visualConfig().meleeGlowComfort == MeleeGlowComfort::Reduced;
        identity.meleePaletteBloom = m_gameplay.glowPolicy().meleePaletteBloom;
        identity.bladeRadialSegments = m_profile.saberBladeRadialSegments;
        identity.sphereMeridians = m_profile.sphereMeridians;
        identity.sphereParallels = m_profile.sphereParallels;
        return identity;
    }
    [[nodiscard]] const style::SceneStyleAssetCache& styleAssetCache() const noexcept {
        return m_assets.styleAssetCache();
    }
    [[nodiscard]] const DojoVisualConfig& visualConfig() const noexcept {
        return m_environment.visualConfig();
    }
    [[nodiscard]] const DojoStylePublicationIdentity& stylePublicationIdentity() const noexcept {
        return m_environment.stylePublicationIdentity();
    }
    [[nodiscard]] SceneAdoptionFacts sceneAdoptionFacts() const {
        return m_environment.sceneAdoptionFacts();
    }
    [[nodiscard]] std::uint32_t transmissiveCrystalCount() const noexcept {
        return m_environment.transmissiveCrystalCount();
    }
    [[nodiscard]] const std::vector<mgfx::pbr::LightDescriptor>& proceduralLights() const noexcept {
        return m_environment.proceduralLights();
    }
    [[nodiscard]] const std::optional<mgfx::pbr::Atmosphere>& proceduralAtmosphere() const noexcept {
        return m_environment.proceduralAtmosphere();
    }
    [[nodiscard]] std::optional<mgfx::pbr::Weather> proceduralWeather() const noexcept {
        return m_environment.proceduralWeather();
    }

private:
    // Shared CPU loader/style cache first; it must outlive both presentation
    // domains. GPU resources in environment/gameplay are destroyed before the
    // library and, at the generation level, before Engine.
    DojoAssetLibrary m_assets;
    DojoSceneProfile m_profile;
    // Resolve once with actual device formats, then share with every producer.
    style::SceneStyleAssetLoadPolicy m_styleLoadPolicy;
    DojoEnvironmentPresentation m_environment;
    DojoGameplayPresentation m_gameplay;
    std::string m_roomName;
    std::string m_roomSourcePath;
};

} // namespace mdojo
