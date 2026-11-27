// Independent L01 room: rooml0202. Original room: room03s2.
#pragma once

#include "render/IEnvironmentPresenter.h"
#include "render/procedural2A/RoomL0202Facts.h"
#include "mgfx/scene/StaticSceneDrawCache.h"
#include <memory>

namespace mgfx { class Engine; }
namespace mdojo {

// One candidate owns the enclosure, botanical bays and analytic training floor.
// All three must adopt and fit the combined replay allowance before publication.
class RoomL0202Presentation final : public IEnvironmentPresenter {
public:
    RoomL0202Presentation(mgfx::Engine&, const DojoVisualConfig&);
    RoomL0202Presentation(const RoomL0202Presentation&) = delete;
    RoomL0202Presentation& operator=(const RoomL0202Presentation&) = delete;
    RoomL0202Presentation(RoomL0202Presentation&&) = delete;
    RoomL0202Presentation& operator=(RoomL0202Presentation&&) = delete;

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
    RoomL0202Facts m_facts;
    std::vector<mgfx::pbr::LightDescriptor> m_lights;
    std::optional<mgfx::pbr::Atmosphere> m_atmosphere;
    mgfx::scene::SceneHandle m_architecture;
    mgfx::scene::SceneHandle m_garden;
    mgfx::scene::SceneHandle m_floor;
    // Every cache borrows a final handle above and therefore retires first.
    std::unique_ptr<mgfx::scene::StaticSceneDrawCache> m_architectureDraws;
    std::unique_ptr<mgfx::scene::StaticSceneDrawCache> m_gardenDraws;
    std::unique_ptr<mgfx::scene::StaticSceneDrawCache> m_floorDraws;
};


using Room03s2Presentation = RoomL0202Presentation;
} // namespace mdojo
