#pragma once

#include "mgfx/Drawable.h"
#include "mgfx/procedural2A/DigitalDojo.h"
#include "mgfx/scene/SceneHandle.h"
#include "mgfx/scene/StaticSceneDrawCache.h"
#include "app/Room03mSelection.h"
#include "render/IEnvironmentPresenter.h"
#include "render/procedural2A/Room03mFacts.h"
#include <memory>
#include <optional>
#include <string_view>

namespace mgfx { class Engine; }
namespace mdojo {

// The complete environment owns its floor; bypass the legacy deck producer.
// Complete every adoption before publishing the enclosing generation.
class Room03mPresentation final : public IEnvironmentPresenter {
public:
    Room03mPresentation(mgfx::Engine&, const DojoVisualConfig&,
                        std::string_view uri = kRoom03mUri);
    Room03mPresentation(const Room03mPresentation&) = delete;
    Room03mPresentation& operator=(const Room03mPresentation&) = delete;
    Room03mPresentation(Room03mPresentation&&) = delete;
    Room03mPresentation& operator=(Room03mPresentation&&) = delete;

    void draw(mgfx::Drawable&, float seconds, const mgfx::math::mat4&) const override;
    const mgfx::proc2a::Report& report() const noexcept { return m_report; }
    const mgfx::proc2a::Layout& layout() const noexcept { return m_layout; }
    // Native pre-cull replay estimate for architecture + ONE selected frame.
    // Not measured GPU draw commands, resident material count, or frame time.
    std::uint32_t activeReplayItems() const noexcept { return m_replayItems; }
    const Room03mFacts& facts() const noexcept { return m_facts; }
    const LoadedAsset& roomAsset() const noexcept override { return m_room; }
    SceneAdoptionFacts sceneAdoptionFacts() const override;
    const DojoVisualConfig& visualConfig() const noexcept override { return m_visual; }
    Room01sVisualIdentity visualIdentity() const noexcept override;
    const DojoStylePublicationIdentity& stylePublicationIdentity() const noexcept override { return m_style; }
    std::uint32_t transmissiveCrystalCount() const noexcept override { return 0; }
    const std::vector<mgfx::pbr::LightDescriptor>& proceduralLights() const noexcept override { return m_lights; }
    const std::optional<mgfx::pbr::Atmosphere>& proceduralAtmosphere() const noexcept override { return m_atmosphere; }

private:
    LoadedAsset m_room; // procedural source label; native owners are below
    DojoVisualConfig m_visual;
    DojoStylePublicationIdentity m_style;
    Room03mFacts m_facts;
    std::vector<mgfx::pbr::LightDescriptor> m_lights;
    std::optional<mgfx::pbr::Atmosphere> m_atmosphere;
    mgfx::scene::SceneHandle m_architecture;
    std::vector<mgfx::scene::SceneHandle> m_codeFrames;
    std::optional<mgfx::scene::SceneHandle> m_sharedCodeFrames;
    std::size_t m_sharedFrameCount = 0;
    mgfx::proc2a::Report m_report;
    mgfx::proc2a::Layout m_layout;
    double m_framesPerSecond = 12;
    std::uint32_t m_replayItems = 0;
    // Caches borrow handles at stable addresses. Declare after ALL resources
    // and finish the handle vector before creating any borrowing cache.
    std::unique_ptr<mgfx::scene::StaticSceneDrawCache> m_architectureDraws;
    std::vector<std::unique_ptr<mgfx::scene::StaticSceneDrawCache>> m_codeDraws;
};
} // namespace mdojo
