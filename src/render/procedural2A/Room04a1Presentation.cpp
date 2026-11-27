#include "render/procedural2A/Room04a1Presentation.h"
#include "render/procedural2A/Room04a1Recipes.h"
#include "render/procedural2A/Proc2AStaticRoomPresenterSupport.h"

namespace mdojo {

Room04a1Presentation::Room04a1Presentation(mgfx::Engine& engine, const DojoVisualConfig& visual)
    : m_visual(visual) {
    const auto recipe = room04a1Recipe(kRoom04a1Uri);
    const auto limits = room04a1Limits(recipe);
    adoptCompiledStaticProc2ARoom(
        engine,
        mgfx::proc2a::compileContemplativeRoom(recipe, limits),
        limits.drawCommands,
        "Room04a1",
        kRoom04a1Uri,
        m_scene,
        m_facts,
        m_room,
        m_visual,
        m_style,
        m_draws);
}

SceneAdoptionFacts Room04a1Presentation::sceneAdoptionFacts() const {
    return makeStaticProc2AAdoptionFacts<&SceneAdoptionFacts::room04a1>(
        "room04a1", kRoom04a1Uri, m_facts);
}

Room01sVisualIdentity Room04a1Presentation::visualIdentity() const noexcept {
    return makeStaticProc2AVisualIdentity();
}

void Room04a1Presentation::draw(mgfx::Drawable& draw, float,
                             const mgfx::math::mat4& world) const {
    draw.drawStaticScene(*m_draws, world);
}
} // namespace mdojo
