#include "render/procedural2A/Room04x1Presentation.h"
#include "render/procedural2A/Room04x1Recipes.h"
#include "render/procedural2A/StaticEnvironmentAdmission.h"
#include "mgfx/Engine.h"
#include <stdexcept>

namespace mdojo {
Room04x1Presentation::Room04x1Presentation(mgfx::Engine& engine, const DojoVisualConfig& visual)
    : m_visual(visual) {
    using namespace mgfx::proc2a;
    const auto recipe = room04x1Recipe(kRoom04x1Uri);
    const auto limits = room04x1Limits(recipe);
    auto candidate = compileStarfield01(recipe, limits);
    if (!candidate)
        throw std::invalid_argument("Room04x1 preparation rejected: " + candidate.error().message);
    if (!candidate->hull.dynamics.objects.empty() || !candidate->hull.animation.empty())
        throw std::runtime_error("Room04x1 uses immutable meshes and explicit star-stream transforms");

    m_hull = engine.adopt(std::move(candidate->hull.statics));
    const auto hullReplay = admitStaticEnvironment(m_hull, limits.drawCommands, "Room04x1 hull");
    std::uint32_t batches = hullReplay.batches;
    std::uint32_t replayItems = hullReplay.items;
    for (unsigned layer = 0; layer < starStreamLayerCount; ++layer) {
        m_stars[layer] = engine.adopt(std::move(candidate->starLayers[layer]));
        const auto stars = admitStaticEnvironment(m_stars[layer], limits.drawCommands, "Room04x1 stars");
        // Count every submitted copy, including culled/off-screen ones. Division
        // before multiplication avoids overflow and bounds the full candidate.
        if (stars.items > (limits.drawCommands - replayItems) / starStreamCopyCount)
            throw std::runtime_error("Room04x1 repeated star replay exceeds the environment budget");
        replayItems += stars.items * starStreamCopyCount;
        batches += stars.batches;
    }

    const auto& r = candidate->hull.report;
    auto& f = m_facts;
    f.uri = kRoom04x1Uri;
    f.recipeSha256 = r.recipeSha256; f.modulesSha256 = r.modulesSha256;
    f.budgetSha256 = r.budgetSha256; f.layoutSha256 = r.layoutSha256;
    f.outputSha256 = r.outputSha256; f.animationSha256 = r.animationSha256;
    f.textureSha256 = r.textureSha256;
    f.uniqueTriangles = r.uniqueTriangles; f.expandedTriangles = r.expandedTriangles;
    f.instances = r.instances; f.materials = r.materials;
    f.textureBytes = r.textureBytes; f.transientBytes = r.transientBytes; f.work = r.work;
    f.staticBatches = batches; f.replayItems = replayItems; f.replayItemLimit = limits.drawCommands;

    m_room.summary.sourcePath = kRoom04x1Uri;
    m_visual.hexGlow = m_visual.ledBars = false;
    m_visual.starfield = m_visual.animated = true;
    // Resident marks, not five-copy submission count or a visibility estimate.
    m_visual.starCount = starStreamStarsPerLayer * starStreamLayerCount;
    m_visual.nebulaCount = 0;
    m_style = makeDojoStylePublicationIdentity({}, 0);
    // Author black space explicitly. The background packer distinguishes these
    // zero values from the shader's unconfigured/daytime fallback; the full-screen
    // sky pass would otherwise overwrite DirectForward's black attachment clear.
    m_atmosphere.emplace();
    m_atmosphere->horizonTint = m_atmosphere->zenithTint = m_atmosphere->groundTint = mgfx::math::vec3(0);
    m_atmosphere->worldRadiance = 0;

    m_hullDraws = std::make_unique<mgfx::scene::StaticSceneDrawCache>(m_hull, true);
    for (unsigned layer = 0; layer < starStreamLayerCount; ++layer)
        for (unsigned copy = 0; copy < starStreamCopyCount; ++copy)
            m_starDraws[layer][copy] = std::make_unique<mgfx::scene::StaticSceneDrawCache>(m_stars[layer], true);
}

SceneAdoptionFacts Room04x1Presentation::sceneAdoptionFacts() const {
    SceneAdoptionFacts facts;
    facts.requestedRoom = facts.effectiveRoom = "room04x1";
    facts.requestedProceduralUri = std::string(kRoom04x1Uri);
    facts.roomAdopted = true;
    facts.room04x1 = m_facts;
    return facts;
}

Room01sVisualIdentity Room04x1Presentation::visualIdentity() const noexcept {
    Room01sVisualIdentity result;
    result.floorUnlit = true;
    return result;
}

void Room04x1Presentation::draw(mgfx::Drawable& draw, float seconds,
                              const mgfx::math::mat4& world) const {
    using namespace mgfx::proc2a;
    draw.drawStaticScene(*m_hullDraws, world);
    for (unsigned layer = 0; layer < starStreamLayerCount; ++layer) {
        const float phase = starStreamOffset(static_cast<double>(seconds), layer);
        for (unsigned copy = 0; copy < starStreamCopyCount; ++copy) {
            const auto placement = world * glm::translate(mgfx::math::mat4(1),
                mgfx::math::vec3(0, 0, starStreamCopyCenters[copy] + phase));
            draw.drawStaticScene(*m_starDraws[layer][copy], placement);
        }
    }
}
} // namespace mdojo
