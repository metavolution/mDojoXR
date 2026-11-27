#pragma once

#include "render/IEnvironmentPresenter.h"
#include "render/procedural2A/Room03xFacts.h"
#include "mgfx/scene/StaticSceneDrawCache.h"
#include <memory>

namespace mgfx { class Engine; }
namespace mdojo {

// An entire static sanctuary, including its floor and optical backdrop. The
// private candidate publishes only after native adoption and budget admission.
class Room03xPresentation final : public IEnvironmentPresenter {
public:
    Room03xPresentation(mgfx::Engine&, const DojoVisualConfig&);
    Room03xPresentation(const Room03xPresentation&) = delete;
    Room03xPresentation& operator=(const Room03xPresentation&) = delete;
    Room03xPresentation(Room03xPresentation&&) = delete;
    Room03xPresentation& operator=(Room03xPresentation&&) = delete;

    void draw(mgfx::Drawable&, float, const mgfx::math::mat4&) const override;
    const LoadedAsset& roomAsset() const noexcept override { return m_room; }
    SceneAdoptionFacts sceneAdoptionFacts() const override;
    const DojoVisualConfig& visualConfig() const noexcept override { return m_visual; }
    Room01sVisualIdentity visualIdentity() const noexcept override;
    const DojoStylePublicationIdentity& stylePublicationIdentity() const noexcept override { return m_style; }
    std::uint32_t transmissiveCrystalCount() const noexcept override { return 0; }
    const std::vector<mgfx::pbr::LightDescriptor>& proceduralLights() const noexcept override { return m_lights; }
    const std::optional<mgfx::pbr::Atmosphere>& proceduralAtmosphere() const noexcept override { return m_atmosphere; }

private:
    LoadedAsset m_room;
    DojoVisualConfig m_visual;
    DojoStylePublicationIdentity m_style;
    Room03xFacts m_facts;
    std::vector<mgfx::pbr::LightDescriptor> m_lights;
    std::optional<mgfx::pbr::Atmosphere> m_atmosphere;
    mgfx::scene::SceneHandle m_scene;
    // The cache borrows the final handle. It retires first; this owner cannot move.
    std::unique_ptr<mgfx::scene::StaticSceneDrawCache> m_draws;
};
} // namespace mdojo
