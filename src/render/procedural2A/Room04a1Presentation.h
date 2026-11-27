#pragma once

#include "render/IEnvironmentPresenter.h"
#include "render/procedural2A/Room04a1Facts.h"
#include "mgfx/scene/StaticSceneDrawCache.h"
#include <memory>

namespace mgfx { class Engine; }
namespace mdojo {

// A static contemplative triptych, including its floor and shell. The
// private candidate publishes only after native adoption and budget admission.
class Room04a1Presentation final : public IEnvironmentPresenter {
public:
    Room04a1Presentation(mgfx::Engine&, const DojoVisualConfig&);
    Room04a1Presentation(const Room04a1Presentation&) = delete;
    Room04a1Presentation& operator=(const Room04a1Presentation&) = delete;
    Room04a1Presentation(Room04a1Presentation&&) = delete;
    Room04a1Presentation& operator=(Room04a1Presentation&&) = delete;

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
    Room04a1Facts m_facts;
    std::vector<mgfx::pbr::LightDescriptor> m_lights;
    std::optional<mgfx::pbr::Atmosphere> m_atmosphere;
    mgfx::scene::SceneHandle m_scene;
    // The cache borrows the final handle. It retires first; this owner cannot move.
    std::unique_ptr<mgfx::scene::StaticSceneDrawCache> m_draws;
};
} // namespace mdojo
