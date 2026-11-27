#include "render/DojoGameplayPresentation.h"

#include <cstdio>

#include "render/DojoSceneLayout.h"
#include "render/Room01sTargetGlow.h"
#include "render/Room01sSaberGlow.h"

namespace mdojo {

DojoGameplayPresentation::DojoGameplayPresentation(
    DojoAssetLibrary& assets,
    mgfx::Engine& engine,
    const std::string& saberAssetPath,
    const DojoSceneProfile& profile,
    const style::SceneStyleAssetLoadPolicy& styleLoadPolicy,
    const DojoVisualConfig& visual)
    : m_glowPolicy(resolveDojoGameplayGlowPolicy(
          profile.localGameplayGlowRequired,
          engine.config().enableDirectForward &&
              engine.presentationPathPlan().requestedPath == mgfx::PresentationPath::DirectForward,
          engine.config().quality.translucentEnabled,
          profile.meleeGlowBloomEnabled, profile.room01sContent)),
      m_saber(assets.load(
          engine, saberAssetPath, profile.stylePolicy,
          styleLoadPolicy)),
      m_saberHandleFit(dojoSaberHandleFit(m_saber)),
      m_cube(mgfx::vk::Mesh::makeCube(engine.context())),
      m_blade(mgfx::vk::Mesh::makeCylinder(
          engine.context(), 1.0f, 1.0f, profile.saberBladeRadialSegments)),
      m_sphere(mgfx::vk::Mesh::makeSphere(
          engine.context(), 1.0f, profile.sphereMeridians, profile.sphereParallels)),
      m_materials(createDojoMaterialPalette(
          engine, visual.saberTrail,
          MeleeGlowSignalPolicy{m_glowPolicy.meleePaletteBloom,
                                visual.meleeGlowComfort},
          !m_glowPolicy.localGlow)),
      m_saberTrailEnabled(visual.saberTrail) {
    // Lean explicitly requires the same local art on direct, composite and
    // direct fallback. Reference retains its existing requested-recipe policy.
    // A partial allocation failure unwinds the enclosing private generation.
    if (m_glowPolicy.localGlow) {
        m_radialGlowMesh = std::make_unique<mgfx::vk::Mesh>(
            detail::makeRoom01sTargetGlowMesh(engine.context()));
        m_saberGlowRibbon = std::make_unique<mgfx::vk::Mesh>(
            detail::makeRoom01sSaberGlowRibbon(engine.context()));
        mgfx::pbr::Material glow{};
        glow.baseColorFactor = mgfx::math::vec4(1.0f);
        glow.unlit = true;
        glow.emissiveStrength = 0.0f; // RGB tint owns radiance; no fixed white emission.
        glow.alphaMode = mgfx::pbr::AlphaMode::Blend;
        glow.doubleSided = true;
        m_localGlowMaterial = engine.materials()->createMaterial(glow);
    }
    if (!m_saber.valid) {
        std::fprintf(stderr,
                     "[mdojoxr] saber handle unavailable — using procedural cube fallback\n");
    }
}

DojoGameplayDrawResources DojoGameplayPresentation::drawResources() const noexcept {
    return DojoGameplayDrawResources{
        .saberAsset              = &m_saber,
        .saberHandleFit          = &m_saberHandleFit,
        .fallbackCube            = &m_cube,
        .bladeMesh               = &m_blade,
        .sphereMesh              = &m_sphere,
        .fallbackHandleMaterial  = m_materials.fallbackHandle,
        .offHandMarkerMaterial   = m_materials.offHandMarker,
        .bladeMaterial           = m_materials.blade,
        .bladeAuraMaterial       = m_materials.bladeAura,
        .bladeTrailMaterial      = m_materials.bladeTrail,
        .saberTrailEnabled       = m_saberTrailEnabled,
        .targetMaterial          = m_materials.target,
        .targetHitMaterial       = m_materials.targetHit,
        .droneMaterial           = m_materials.drone,
        .meleeDroneGlowMaterials = m_materials.meleeDroneGlow,
        .boltMaterial            = m_materials.bolt,
        .returnedBoltMaterials   = m_materials.returnedBolts,
        .targetGlowMesh          = m_radialGlowMesh.get(),
        .targetGlowMaterial      = m_localGlowMaterial,
        .saberGlowRibbonMesh     = m_saberGlowRibbon.get(),
        .saberGlowCapMesh        = m_radialGlowMesh.get(),
        .saberGlowMaterial       = m_localGlowMaterial,
        .glowShape               = m_glowPolicy.shape,
        .castDynamicShadows      = m_glowPolicy.shape != Room01sGlowShape::Compact,
    };
}

DojoSaberDrawResources DojoGameplayPresentation::saberResources() const noexcept {
    // Project every specialized view from the same generation-owned bundle.
    return drawResources().saberSlice();
}

DojoTargetDrawResources DojoGameplayPresentation::targetResources() const noexcept {
    return drawResources().targetSlice();
}

DojoCombatDrawResources DojoGameplayPresentation::combatResources() const noexcept {
    return drawResources().combatSlice();
}

void DojoGameplayPresentation::submitSaberPresentation(
    mgfx::Drawable& draw,
    const SessionReadView& session,
    const SpatialCoachingIntent& coaching,
    const TrackingFrame& tracking,
    const SaberTrail& saberTrail) const {
    mdojo::submitSaberPresentation(
        draw, saberResources(), session, coaching, tracking, saberTrail);
}

void DojoGameplayPresentation::submitTargetPresentation(
    mgfx::Drawable& draw,
    const SessionReadView& session,
    const SpatialCoachingIntent& coaching,
    const TrackingFrame& tracking,
    const SaberTrail& saberTrail) const {
    mdojo::submitTargetPresentation(
        draw, targetResources(), session, coaching, tracking, saberTrail);
}

void DojoGameplayPresentation::submitDroneAndBoltPresentation(
    mgfx::Drawable& draw,
    const SessionReadView& session,
    const GameplayImpactFx& impactFx) const {
    mdojo::submitDroneAndBoltPresentation(
        draw, combatResources(), session, impactFx);
}

void DojoGameplayPresentation::draw(
    mgfx::Drawable& draw,
    const SessionReadView& session,
    const SpatialCoachingIntent& coaching,
    const TrackingFrame& tracking,
    const SaberTrail& saberTrail,
    const GameplayImpactFx& impactFx) const {
    drawDojoGameplay(draw, drawResources(), session, coaching, tracking, saberTrail, impactFx);
}

} // namespace mdojo
