#pragma once

// Polymorphic environment presentation seam.
//
// Decouples `DojoScene` / `DojoEnvironmentPresentation` from concrete world
// implementations so legacy worlds (`Room01*`, `Room02s*`, `Forest`) and
// next-generation `mGFX::procedural2B` worlds (`Room03B` / `procedural2B://...`)
// present through one clean, allocation-free per-frame interface without
// adding more branches to `DojoEnvironmentPresentation`.

#include <cstdint>
#include <optional>
#include <vector>

#include "assets/DojoAssetLibrary.h"
#include "mgfx/Drawable.h"
#include "mgfx/pbr/Atmosphere.h"
#include "mgfx/pbr/Light.h"
#include "mgfx/pbr/Weather.h"
#include "render/DojoStylePublicationIdentity.h"
#include "render/DojoVisualConfig.h"
#include "render/Room01sVisualIdentity.h"
#include "render/SceneAdoptionFacts.h"

namespace mdojo {

class IEnvironmentPresenter {
public:
    virtual ~IEnvironmentPresenter() = default;

    virtual void draw(mgfx::Drawable& draw,
                      float presentationTimeSeconds,
                      const mgfx::math::mat4& worldFromAuthored) const = 0;

    [[nodiscard]] virtual const LoadedAsset& roomAsset() const noexcept = 0;
    [[nodiscard]] virtual SceneAdoptionFacts sceneAdoptionFacts() const = 0;
    [[nodiscard]] virtual const DojoVisualConfig& visualConfig() const noexcept = 0;
    [[nodiscard]] virtual Room01sVisualIdentity visualIdentity() const noexcept = 0;
    [[nodiscard]] virtual const DojoStylePublicationIdentity& stylePublicationIdentity() const noexcept = 0;
    [[nodiscard]] virtual std::uint32_t transmissiveCrystalCount() const noexcept = 0;
    [[nodiscard]] virtual const std::vector<mgfx::pbr::LightDescriptor>& proceduralLights() const noexcept = 0;
    [[nodiscard]] virtual const std::optional<mgfx::pbr::Atmosphere>& proceduralAtmosphere() const noexcept = 0;
    // A presenter declares weather without mutating the engine during
    // preparation. The generation owner applies it only after publication.
    [[nodiscard]] virtual std::optional<mgfx::pbr::Weather> proceduralWeather() const noexcept {
        return std::nullopt;
    }
};

} // namespace mdojo
