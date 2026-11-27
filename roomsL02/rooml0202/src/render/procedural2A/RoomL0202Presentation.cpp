// Independent L01 room: rooml0202. Original room: room03s2.
#include "render/procedural2A/RoomL0202Presentation.h"
#include "render/procedural2A/RoomL0202Composition.h"
#include "render/procedural2A/StaticEnvironmentAdmission.h"
#include "mgfx/Engine.h"
#include <stdexcept>
#include <utility>

namespace mdojo {

RoomL0202Presentation::RoomL0202Presentation(mgfx::Engine& engine, const DojoVisualConfig& visual)
    : m_visual(visual) {
    if (!engine.config().inlineUnlitMaterials || !engine.config().analyticUnlitGuides ||
        !engine.config().texturedUnlitMaterials)
        throw std::invalid_argument("RoomL0202 requires analytic and textured unlit pipelines");
    auto candidate = buildRoomL0202Composition();
    if (!candidate.garden.dynamics.objects.empty() || !candidate.garden.animation.empty())
        throw std::runtime_error("RoomL0202 v1 requires a static garden");

    // Constructor failure unwinds every private resource. No partial room is
    // exposed to the active generation, including failure on the final floor.
    candidate.architecture.preferCompactRigidVertices = true;
    candidate.architecture.preferDomainArrayCoalescing = true;
    m_architecture = engine.adopt(std::move(candidate.architecture));
    const auto architecture = admitStaticEnvironment(
        m_architecture, kRoomL0202ReplayItemLimit, "RoomL0202 architecture");
    candidate.garden.statics.preferCompactRigidVertices = true;
    candidate.garden.statics.preferDomainArrayCoalescing = true;
    m_garden = engine.adopt(std::move(candidate.garden.statics));
    const auto garden = admitStaticEnvironment(
        m_garden, kRoomL0202ReplayItemLimit - architecture.items, "RoomL0202 garden");
    candidate.floor.preferCompactRigidVertices = true;
    candidate.floor.preferDomainArrayCoalescing = true;
    m_floor = engine.adopt(std::move(candidate.floor));
    const auto floor = admitStaticEnvironment(
        m_floor, kRoomL0202ReplayItemLimit - architecture.items - garden.items,
        "RoomL0202 floor");

    m_facts = std::move(candidate.facts);
    m_facts.staticBatches = architecture.batches + garden.batches + floor.batches;
    m_facts.replayItems = architecture.items + garden.items + floor.items;
    m_facts.replayItemLimit = kRoomL0202ReplayItemLimit;
    m_room.summary.sourcePath = kRoomL0202CompositionUri;
    m_visual.hexGlow = m_visual.ledBars = m_visual.starfield = m_visual.animated = false;
    m_visual.starCount = m_visual.nebulaCount = 0;
    m_style = makeDojoStylePublicationIdentity({}, 0);
    m_architectureDraws = std::make_unique<mgfx::scene::StaticSceneDrawCache>(m_architecture, true);
    m_gardenDraws = std::make_unique<mgfx::scene::StaticSceneDrawCache>(m_garden, true);
    m_floorDraws = std::make_unique<mgfx::scene::StaticSceneDrawCache>(m_floor, true);
}

SceneAdoptionFacts RoomL0202Presentation::sceneAdoptionFacts() const {
    SceneAdoptionFacts facts;
    facts.requestedRoom = facts.effectiveRoom = "rooml0202";
    facts.requestedProceduralUri = std::string(kRoomL0202CompositionUri);
    facts.roomAdopted = true;
    facts.room03s2 = m_facts;
    return facts;
}

Room01sVisualIdentity RoomL0202Presentation::visualIdentity() const noexcept {
    Room01sVisualIdentity result;
    result.floorUnlit = true;
    return result;
}

void RoomL0202Presentation::draw(mgfx::Drawable& draw, float,
                              const mgfx::math::mat4& world) const {
    // All three CPU scenes already share the authored frame. Applying a second
    // floor/room placement here would separate the plants from their supports.
    draw.drawStaticScene(*m_architectureDraws, world);
    draw.drawStaticScene(*m_gardenDraws, world);
    draw.drawStaticScene(*m_floorDraws, world);
}

} // namespace mdojo
