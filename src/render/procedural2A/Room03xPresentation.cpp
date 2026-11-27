#include "render/procedural2A/Room03xPresentation.h"
#include "render/procedural2A/Room03xRecipes.h"
#include "render/procedural2A/Proc2AStaticRoomPresenterSupport.h"

namespace mdojo {

Room03xPresentation::Room03xPresentation(mgfx::Engine& engine, const DojoVisualConfig& visual)
    : m_visual(visual) {
    const auto recipe = room03xRecipe(kRoom03xUri);
    const auto limits = room03xLimits(recipe);
    adoptCompiledStaticProc2ARoom(
        engine,
        mgfx::proc2a::compileEclipseSanctuary(recipe, limits),
        limits.drawCommands,
        "Room03x",
        kRoom03xUri,
        m_scene,
        m_facts,
        m_room,
        m_visual,
        m_style,
        m_draws);
}

SceneAdoptionFacts Room03xPresentation::sceneAdoptionFacts() const {
    return makeStaticProc2AAdoptionFacts<&SceneAdoptionFacts::room03x>(
        "room03x", kRoom03xUri, m_facts);
}

Room01sVisualIdentity Room03xPresentation::visualIdentity() const noexcept {
    return makeStaticProc2AVisualIdentity();
}

void Room03xPresentation::draw(mgfx::Drawable& draw, float,
                             const mgfx::math::mat4& world) const {
    draw.drawStaticScene(*m_draws, world);
}
} // namespace mdojo
