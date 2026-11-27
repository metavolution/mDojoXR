#pragma once

// Static/cosmetic dojo presentation generation.
//
// This facade owns one concrete `IEnvironmentPresenter` implementation for the
// active presentation generation (`LegacyDojoEnvironmentPresenter` for
// `Room01*`, `Room02s*`, `Room03a`, and `Forest`, or
// the floor-owning `Room03mPresentation` for the digital dojo, or
// `Room03s2Presentation` for the enclosed modular botanical dojo, or
// `Room03xPresentation` / `Room03x2Presentation` / `Room04x1Presentation` for complete rooms, or
// `Proc2BEnvironmentPresenter` for `Room03B` / `procedural2B://...`).
// All expensive selection/style/generation work happens during construction;
// `draw()` is an allocation-free per-frame replay step.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "assets/DojoAssetLibrary.h"
#include "assets/style/SceneStyle.h"
#include "mgfx/Drawable.h"
#include "mgfx/pbr/Atmosphere.h"
#include "mgfx/pbr/Light.h"
#include "render/DojoSceneProfile.h"
#include "render/DojoStylePublicationIdentity.h"
#include "render/DojoVisualConfig.h"
#include "render/IEnvironmentPresenter.h"
#include "render/Room01sVisualIdentity.h"
#include "render/SceneAdoptionFacts.h"

namespace mdojo {

class DojoEnvironmentPresentation {
public:
    // Only the matching presenter consumes a supplied construction borrow;
    // neither capability is retained in the facade or its recovery profile.
    DojoEnvironmentPresentation(DojoAssetLibrary& assets,
                                mgfx::Engine& engine,
                                const std::string& roomAssetPath,
                                const DojoVisualConfig& requestedVisual,
                                const DojoSceneProfile& profile,
                                const style::SceneStyleAssetLoadPolicy& styleLoadPolicy);

    ~DojoEnvironmentPresentation();

    DojoEnvironmentPresentation(const DojoEnvironmentPresentation&) = delete;
    DojoEnvironmentPresentation& operator=(const DojoEnvironmentPresentation&) = delete;

    void draw(mgfx::Drawable& draw, float presentationTimeSeconds,
              const mgfx::math::mat4& worldFromAuthored = mgfx::math::mat4(1.0f)) const {
        m_presenter->draw(draw, presentationTimeSeconds, worldFromAuthored);
    }

    [[nodiscard]] const LoadedAsset& roomAsset() const noexcept {
        return m_presenter->roomAsset();
    }
    [[nodiscard]] SceneAdoptionFacts sceneAdoptionFacts() const {
        return m_presenter->sceneAdoptionFacts();
    }
    [[nodiscard]] const DojoVisualConfig& visualConfig() const noexcept {
        return m_presenter->visualConfig();
    }
    [[nodiscard]] Room01sVisualIdentity visualIdentity() const noexcept {
        return m_presenter->visualIdentity();
    }
    [[nodiscard]] const DojoStylePublicationIdentity& stylePublicationIdentity() const noexcept {
        return m_presenter->stylePublicationIdentity();
    }
    [[nodiscard]] std::uint32_t transmissiveCrystalCount() const noexcept {
        return m_presenter->transmissiveCrystalCount();
    }
    [[nodiscard]] const std::vector<mgfx::pbr::LightDescriptor>& proceduralLights() const noexcept {
        return m_presenter->proceduralLights();
    }
    [[nodiscard]] const std::optional<mgfx::pbr::Atmosphere>& proceduralAtmosphere() const noexcept {
        return m_presenter->proceduralAtmosphere();
    }
    [[nodiscard]] std::optional<mgfx::pbr::Weather> proceduralWeather() const noexcept {
        return m_presenter->proceduralWeather();
    }

private:
    std::unique_ptr<IEnvironmentPresenter> m_presenter;
};

} // namespace mdojo
