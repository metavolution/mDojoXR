#pragma once

// Dynamic/gameplay presentation resources only. Static environment ownership
// intentionally lives in DojoEnvironmentPresentation so quality/content
// reconstruction can be understood as two simple domains rather than one
// catch-all scene object.

#include <string>
#include <memory>

#include "assets/DojoAssetLibrary.h"
#include "mgfx/vk/Mesh.h"
#include "render/DojoGameplayDraw.h"
#include "render/DojoGameplayGlowPolicy.h"
#include "render/DojoMaterialPalette.h"
#include "render/DojoSceneProfile.h"
#include "render/DojoVisualConfig.h"

namespace mdojo {

class DojoGameplayPresentation {
public:
    DojoGameplayPresentation(DojoAssetLibrary& assets,
                             mgfx::Engine& engine,
                             const std::string& saberAssetPath,
                             const DojoSceneProfile& profile,
                             const style::SceneStyleAssetLoadPolicy& styleLoadPolicy,
                             const DojoVisualConfig& visual = {});

    DojoGameplayPresentation(const DojoGameplayPresentation&) = delete;
    DojoGameplayPresentation& operator=(const DojoGameplayPresentation&) = delete;

    [[nodiscard]] DojoGameplayDrawResources drawResources() const noexcept;
    [[nodiscard]] DojoSaberDrawResources saberResources() const noexcept;
    [[nodiscard]] DojoTargetDrawResources targetResources() const noexcept;
    [[nodiscard]] DojoCombatDrawResources combatResources() const noexcept;
    [[nodiscard]] const LoadedAsset& saberAsset() const noexcept { return m_saber; }
    [[nodiscard]] DojoGameplayGlowPolicy glowPolicy() const noexcept { return m_glowPolicy; }

    void submitSaberPresentation(mgfx::Drawable& draw,
                                 const SessionReadView& session,
                                 const SpatialCoachingIntent& coaching,
                                 const TrackingFrame& tracking,
                                 const SaberTrail& saberTrail) const;

    void submitTargetPresentation(mgfx::Drawable& draw,
                                  const SessionReadView& session,
                                  const SpatialCoachingIntent& coaching,
                                  const TrackingFrame& tracking,
                                  const SaberTrail& saberTrail) const;

    void submitDroneAndBoltPresentation(mgfx::Drawable& draw,
                                        const SessionReadView& session,
                                        const GameplayImpactFx& impactFx) const;

    void draw(mgfx::Drawable& draw,
              const SessionReadView& session,
              const SpatialCoachingIntent& coaching,
              const TrackingFrame& tracking,
              const SaberTrail& saberTrail,
              const GameplayImpactFx& impactFx) const;

private:
    DojoGameplayGlowPolicy m_glowPolicy; // admit before allocating any gameplay resource
    LoadedAsset m_saber;
    mgfx::math::mat4 m_saberHandleFit{1.0f};
    mgfx::vk::Mesh m_cube;
    mgfx::vk::Mesh m_blade;
    mgfx::vk::Mesh m_sphere;
    DojoMaterialPalette m_materials;
    bool m_saberTrailEnabled = false;
    std::unique_ptr<mgfx::vk::Mesh> m_radialGlowMesh;
    std::unique_ptr<mgfx::vk::Mesh> m_saberGlowRibbon;
    mgfx::MaterialHandle m_localGlowMaterial = mgfx::kInvalidMaterial;
};

} // namespace mdojo
