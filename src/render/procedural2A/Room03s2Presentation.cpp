#include "render/procedural2A/Room03s2Presentation.h"
#include "render/procedural2A/Room03s2Composition.h"
#include "render/procedural2A/StaticEnvironmentAdmission.h"
#include "mgfx/Engine.h"
#include <stdexcept>
#include <utility>

namespace mdojo {

Room03s2Presentation::Room03s2Presentation(mgfx::Engine& engine, const DojoVisualConfig& visual)
    : m_visual(visual) {
    if (!engine.config().inlineUnlitMaterials || !engine.config().analyticUnlitGuides ||
        !engine.config().texturedUnlitMaterials)
        throw std::invalid_argument("Room03s2 requires analytic and textured unlit pipelines");
    auto candidate = buildRoom03s2Composition();
    if (!candidate.garden.dynamics.objects.empty() || !candidate.garden.animation.empty())
        throw std::runtime_error("Room03s2 v1 requires a static garden");

    // Constructor failure unwinds every private resource. No partial room is
    // exposed to the active generation, including failure on the final floor.
    m_architecture = engine.adopt(std::move(candidate.architecture));
    const auto architecture = admitStaticEnvironment(
        m_architecture, kRoom03s2ReplayItemLimit, "Room03s2 architecture");
    m_garden = engine.adopt(std::move(candidate.garden.statics));
    const auto garden = admitStaticEnvironment(
        m_garden, kRoom03s2ReplayItemLimit - architecture.items, "Room03s2 garden");
    m_floor = engine.adopt(std::move(candidate.floor));
    const auto floor = admitStaticEnvironment(
        m_floor, kRoom03s2ReplayItemLimit - architecture.items - garden.items,
        "Room03s2 floor");

    m_facts = std::move(candidate.facts);
    m_facts.staticBatches = architecture.batches + garden.batches + floor.batches;
    m_facts.replayItems = architecture.items + garden.items + floor.items;
    m_facts.replayItemLimit = kRoom03s2ReplayItemLimit;
    m_room.summary.sourcePath = kRoom03s2CompositionUri;
    m_visual.hexGlow = m_visual.ledBars = m_visual.starfield = m_visual.animated = false;
    m_visual.starCount = m_visual.nebulaCount = 0;
    m_style = makeDojoStylePublicationIdentity({}, 0);
    m_architectureDraws = std::make_unique<mgfx::scene::StaticSceneDrawCache>(m_architecture, true);
    m_gardenDraws = std::make_unique<mgfx::scene::StaticSceneDrawCache>(m_garden, true);
    m_floorDraws = std::make_unique<mgfx::scene::StaticSceneDrawCache>(m_floor, true);
}

SceneAdoptionFacts Room03s2Presentation::sceneAdoptionFacts() const {
    SceneAdoptionFacts facts;
    facts.requestedRoom = facts.effectiveRoom = "room03s2";
    facts.requestedProceduralUri = std::string(kRoom03s2CompositionUri);
    facts.roomAdopted = true;
    facts.room03s2 = m_facts;
    return facts;
}

Room01sVisualIdentity Room03s2Presentation::visualIdentity() const noexcept {
    Room01sVisualIdentity result;
    result.floorUnlit = true;
    return result;
}

void Room03s2Presentation::draw(mgfx::Drawable& draw, float,
                              const mgfx::math::mat4& world) const {
    // All three CPU scenes already share the authored frame. Applying a second
    // floor/room placement here would separate the plants from their supports.
    draw.drawStaticScene(*m_architectureDraws, world);
    draw.drawStaticScene(*m_gardenDraws, world);
    draw.drawStaticScene(*m_floorDraws, world);
}

} // namespace mdojo
