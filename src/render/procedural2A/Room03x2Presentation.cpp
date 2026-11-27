#include "render/procedural2A/Room03x2Presentation.h"
#include "render/procedural2A/Room03x2Recipes.h"
#include "render/procedural2A/Proc2AStaticRoomPresenterSupport.h"

namespace mdojo {

Room03x2Presentation::Room03x2Presentation(mgfx::Engine& engine, const DojoVisualConfig& visual)
    : m_visual(visual) {
    const auto recipe = room03x2Recipe(kRoom03x2Uri);
    const auto limits = room03x2Limits(recipe);
    adoptCompiledStaticProc2ARoom(
        engine,
        mgfx::proc2a::compileTidalArchive(recipe, limits),
        limits.drawCommands,
        "Room03x2",
        kRoom03x2Uri,
        m_scene,
        m_facts,
        m_room,
        m_visual,
        m_style,
        m_draws);
}

SceneAdoptionFacts Room03x2Presentation::sceneAdoptionFacts() const {
    return makeStaticProc2AAdoptionFacts<&SceneAdoptionFacts::room03x2>(
        "room03x2", kRoom03x2Uri, m_facts);
}

Room01sVisualIdentity Room03x2Presentation::visualIdentity() const noexcept {
    return makeStaticProc2AVisualIdentity();
}

void Room03x2Presentation::draw(mgfx::Drawable& draw, float,
                             const mgfx::math::mat4& world) const {
    draw.drawStaticScene(*m_draws, world);
}
} // namespace mdojo
