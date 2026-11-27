#pragma once

#include "render/IEnvironmentPresenter.h"
#include "render/procedural2A/Room04x1Facts.h"
#include "mgfx/procedural2A/StarStream.h"
#include "mgfx/scene/StaticSceneDrawCache.h"
#include <array>
#include <memory>

namespace mgfx { class Engine; }
namespace mdojo {

// Stationary training hull and independently translated, immutable star meshes.
// Every resource belongs to the same privately prepared presentation candidate.
class Room04x1Presentation final : public IEnvironmentPresenter {
public:
    Room04x1Presentation(mgfx::Engine&, const DojoVisualConfig&);
    Room04x1Presentation(const Room04x1Presentation&) = delete;
    Room04x1Presentation& operator=(const Room04x1Presentation&) = delete;
    Room04x1Presentation(Room04x1Presentation&&) = delete;
    Room04x1Presentation& operator=(Room04x1Presentation&&) = delete;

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
    Room04x1Facts m_facts;
    std::vector<mgfx::pbr::LightDescriptor> m_lights;
    std::optional<mgfx::pbr::Atmosphere> m_atmosphere;
    mgfx::scene::SceneHandle m_hull;
    std::array<mgfx::scene::SceneHandle, mgfx::proc2a::starStreamLayerCount> m_stars;
    // Caches borrow final handles and must retire before them. Each submitted
    // copy gets its OWN cache: re-keying one cache for multiple placements in
    // the same frame would overwrite bounds borrowed by earlier draw items.
    std::unique_ptr<mgfx::scene::StaticSceneDrawCache> m_hullDraws;
    std::array<std::array<std::unique_ptr<mgfx::scene::StaticSceneDrawCache>,
        mgfx::proc2a::starStreamCopyCount>, mgfx::proc2a::starStreamLayerCount> m_starDraws;
};
} // namespace mdojo
