#pragma once

// Quality-owned product presentation generation.
//
// Platform hosts own transport/lifecycle objects (desktop WSI or OpenXR).
// This object owns only the renderer+scene generation that is replaced when
// graphics quality changes on the same Context/FrameLoop:
//
//      Engine  ->  DojoScene
//
// Keeping that pair together prevents Desktop and Quest from independently
// re-implementing construction order, visual-profile application, scene draw
// composition, and replacement semantics.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "app/GraphicsQualityPolicy.h"
#include "app/GraphicsQualityTransition.h"
#include "mgfx/Camera.h"
#include "mgfx/Drawable.h"
#include "mgfx/Engine.h"
#include "mgfx/pbr/EnvironmentCubePayload.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/FrameLoop.h"
#include "render/DojoScene.h"
#include "render/DojoVisualProfile.h"

namespace mdojo {

struct DojoPresentationGenerationConfig {
    float sceneRenderScale = 1.0f;
    ResolvedGraphicsQuality graphics = resolveGraphicsQuality(
        GraphicsProfile::Desktop, GraphicsDetail::High);
    mgfx::Engine::MeshAmbientProbe meshAmbientProbe =
        mgfx::Engine::MeshAmbientProbe::Stable;
    // Optional prepared environment cube for the diagnostic/full ambient path.
    // The generic renderer owns the payload; these adjacent strings are only
    // product/evidence identity and never influence shader/resource behavior.
    std::shared_ptr<const mgfx::pbr::EnvironmentCubePayload> environmentIblPayload;
    std::string environmentIblId;
    std::string environmentIblSha256;
    DojoVisualProfile visualProfile = dojoVisualProfile();

    bool hudEnabled = false;
    std::string hudFontPath;
    float hudFontPixelHeight = 40.0f;

    std::string roomAssetPath;
    
    std::string saberAssetPath;
    std::filesystem::path sceneThemePath{};
    DojoVisualConfig visual{};
    Room01sGeometry room01sGeometry = Room01sGeometry::Imported;
    Room01sContent room01sContent = Room01sContent::Reference; // retained cold request
    bool room01sPrototype3 = false; // retained through quality replacement/island recovery
    bool directDitherEnabled = true; // retained diagnostic intent, revalidated per candidate
};

class DojoPresentationGeneration {
public:
    // Resolve configuration, construct Engine, then construct its DojoScene.
    DojoPresentationGeneration(mgfx::vk::Context& context,
                               mgfx::vk::FrameLoop& frameLoop,
                               DojoPresentationGenerationConfig config,
                               const style::SceneStyleAssetCache* reusableTextures = nullptr);

    DojoPresentationGeneration(const DojoPresentationGeneration&) = delete;
    DojoPresentationGeneration& operator=(const DojoPresentationGeneration&) = delete;
    DojoPresentationGeneration(DojoPresentationGeneration&&) = delete;
    DojoPresentationGeneration& operator=(DojoPresentationGeneration&&) = delete;

    [[nodiscard]] const DojoPresentationGenerationConfig& config() const noexcept {
        return m_config;
    }
    [[nodiscard]] mgfx::Engine& engine() noexcept { return *m_engine; }
    [[nodiscard]] const mgfx::Engine& engine() const noexcept { return *m_engine; }
    [[nodiscard]] DojoScene& scene() noexcept { return *m_scene; }
    [[nodiscard]] const DojoScene& scene() const noexcept { return *m_scene; }
    [[nodiscard]] DojoSceneAssetStatus sceneAssetStatus() const {
        return m_scene->assetStatus();
    }

    [[nodiscard]] bool rendererOwnershipChanges(
        const ResolvedGraphicsQuality& requested) const;

    // Called by the owner only for the published generation, never while a
    // candidate is being prepared against an active presentation. This value-only
    // activation is part of the nonthrowing commit tail after the owner swap.
    void activateEnvironmentWeather() noexcept;

    template <typename ComposeFn>
    [[nodiscard]] mgfx::vk::FrameOutcome render(
        const mgfx::Camera& camera, float simulationTime, ComposeFn&& compose,
        const mgfx::math::mat4& worldFromAuthored = mgfx::math::mat4(1.0f)) {
        return m_engine->runFrame(camera, [&](mgfx::Drawable& draw) {
            m_scene->drawEnvironment(draw, simulationTime, worldFromAuthored);
            const DojoGameplayDrawResources gameplayDraw = m_scene->gameplayDraw();
            std::forward<ComposeFn>(compose)(draw, gameplayDraw);
        });
    }

private:
    // Declaration order is ownership: reverse destruction releases SceneHandle
    // leases/resources before destroying the MaterialLibrary/joint arena inside
    // Engine.
    DojoPresentationGenerationConfig m_config;
    DojoSceneProfile m_sceneProfile; // derived afresh for every candidate, before native work
    // Constructed in the body after configuration resolution; Scene follows Engine.
    std::unique_ptr<mgfx::Engine> m_engine;
    std::unique_ptr<DojoScene> m_scene;
};

// Host-neutral owner for the currently published renderer+scene generation.
//
// Desktop WSI and Quest/OpenXR have different transport/recovery lifetimes, but
// quality replacement is the same transaction on both: admit CPU intent, retire
// submitted work, prepare a complete native candidate, then atomically publish it.
// Keeping the owner here gives that invariant exactly one implementation while
// transport-specific runtimes retain authority over surfaces, XrSession, and
// device reconstruction.
class DojoPresentationGenerationOwner {
public:
    DojoPresentationGenerationOwner(mgfx::vk::Context& context,
                                    mgfx::vk::FrameLoop& frameLoop,
                                    DojoPresentationGenerationConfig initialConfig);

    DojoPresentationGenerationOwner(const DojoPresentationGenerationOwner&) = delete;
    DojoPresentationGenerationOwner& operator=(const DojoPresentationGenerationOwner&) = delete;
    DojoPresentationGenerationOwner(DojoPresentationGenerationOwner&&) = delete;
    DojoPresentationGenerationOwner& operator=(DojoPresentationGenerationOwner&&) = delete;

    [[nodiscard]] const DojoPresentationGenerationConfig& config() const noexcept {
        return m_active->config();
    }
    [[nodiscard]] mgfx::PresentationPathPlan presentationPathPlan() const noexcept {
        return m_active->engine().presentationPathPlan();
    }
    [[nodiscard]] mgfx::DrawCommandCounts meshDrawCommandCounts() const noexcept {
        return m_active->engine().meshDrawCommandCounts();
    }
    // Borrow only for a synchronous observation before the next render or
    // generation replacement; the graph owns its reusable telemetry vector.
    [[nodiscard]] const mgfx::RenderFrameGpuTelemetry& lastRenderGpuTelemetry() const noexcept {
        return m_active->engine().lastRenderGpuTelemetry();
    }
    [[nodiscard]] bool gpuPassTimingEnabled() const noexcept {
        return m_active->engine().gpuPassTimingEnabled();
    }
    [[nodiscard]] std::uint64_t gpuTimingRendererId() const noexcept {
        return m_active->engine().gpuTimingRendererId();
    }
    [[nodiscard]] DojoScene& scene() noexcept { return m_active->scene(); }
    [[nodiscard]] const DojoScene& scene() const noexcept { return m_active->scene(); }
    [[nodiscard]] DojoSceneAssetStatus sceneAssetStatus() const {
        return m_active->sceneAssetStatus();
    }
    [[nodiscard]] std::uint64_t qualityGeneration() const noexcept {
        return m_qualityGeneration;
    }
    // Measurement follows the font actually loaded in the active generation.
    [[nodiscard]] std::optional<mgfx::vk::TextHorizontalBounds>
    hudTextHorizontalBounds(std::string_view text) const noexcept {
        return m_active->engine().textHorizontalBounds(text);
    }
    [[nodiscard]] std::optional<Room01sVisualStamp> room01sVisualStamp(
        std::uint64_t deviceGeneration) const {
        const auto& engine = m_active->engine();
        const auto identity = m_active->scene().room01sVisualIdentity(
            engine.config().quality.translucentEnabled);
        if (!identity) return std::nullopt;
        return Room01sVisualStamp{deviceGeneration, engine.gpuTimingRendererId(), *identity};
    }

    // Ordinary native candidate failures reject with their VkResult. Surface or
    // device loss propagates to the host: this Engine/Scene owner cannot repair
    // the native ownership domain or promise the previous generation is usable.
    // Acceptance changes only config().graphics; other configuration stays frozen.
    // Hosts mirror the receipt's effective graphics value into their recovery
    // recipe, avoiding allocating full-config copies after generation publication.
    [[nodiscard]] GraphicsQualityTransitionReceipt transitionGraphicsQuality(
        ResolvedGraphicsQuality requested);

    template <typename ComposeFn>
    [[nodiscard]] mgfx::vk::FrameOutcome render(
        const mgfx::Camera& camera, float simulationTime, ComposeFn&& compose,
        const mgfx::math::mat4& worldFromAuthored = mgfx::math::mat4(1.0f)) {
        return m_active->render(
            camera, simulationTime, std::forward<ComposeFn>(compose), worldFromAuthored);
    }

private:
    mgfx::vk::Context& m_context;
    mgfx::vk::FrameLoop& m_frameLoop;
    std::uint64_t m_qualityGeneration = 1;
    std::unique_ptr<DojoPresentationGeneration> m_active;
};

} // namespace mdojo
