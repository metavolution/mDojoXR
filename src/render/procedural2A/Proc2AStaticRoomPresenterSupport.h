#pragma once

// Proc2AStaticRoomPresenterSupport — Shared GPU adoption, replay-budget
// admission, provenance projection, and visual-state sealing for static
// Procedural 2A sanctuary presenters (`Room03x`, `Room03x2`, `Room04a1`).
//
// Keeping this in a dedicated support header avoids duplicating 35-line
// field-by-field adoption constructors across every static Procedural 2A room
// while leaving `StaticEnvironmentAdmission.h` untouched for independent
// `roomsL01/` private header trees.

#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "mgfx/Engine.h"
#include "mgfx/scene/StaticSceneDrawCache.h"
#include "render/IEnvironmentPresenter.h"
#include "render/procedural2A/StaticEnvironmentAdmission.h"

namespace mdojo {

template <typename CompiledResult, typename FactsType>
inline void adoptCompiledStaticProc2ARoom(
    mgfx::Engine& engine,
    CompiledResult&& compiled,
    std::uint32_t replayDrawLimit,
    std::string_view roomDisplayName,
    std::string_view canonicalUri,
    mgfx::scene::SceneHandle& outScene,
    FactsType& outFacts,
    LoadedAsset& outRoom,
    DojoVisualConfig& inOutVisual,
    DojoStylePublicationIdentity& outStyle,
    std::unique_ptr<mgfx::scene::StaticSceneDrawCache>& outDraws) {
    if (!compiled) {
        throw std::invalid_argument(
            std::string(roomDisplayName) + " preparation rejected: " + compiled.error().message);
    }
    if (!compiled->dynamics.objects.empty() || !compiled->animation.empty()) {
        throw std::runtime_error(
            std::string(roomDisplayName) + " v1 requires entirely static content");
    }

    compiled->statics.preferCompactRigidVertices = true;
    compiled->statics.preferDomainArrayCoalescing = true;
    outScene = engine.adopt(std::move(compiled->statics));
    const auto replay = admitStaticEnvironment(outScene, replayDrawLimit, roomDisplayName);

    const auto& r = compiled->report;
    outFacts.uri = std::string(canonicalUri);
    outFacts.recipeSha256 = r.recipeSha256;
    outFacts.modulesSha256 = r.modulesSha256;
    outFacts.budgetSha256 = r.budgetSha256;
    outFacts.layoutSha256 = r.layoutSha256;
    outFacts.outputSha256 = r.outputSha256;
    outFacts.animationSha256 = r.animationSha256;
    outFacts.textureSha256 = r.textureSha256;
    outFacts.uniqueTriangles = r.uniqueTriangles;
    outFacts.expandedTriangles = r.expandedTriangles;
    outFacts.instances = r.instances;
    outFacts.materials = r.materials;
    outFacts.textureBytes = r.textureBytes;
    outFacts.transientBytes = r.transientBytes;
    outFacts.work = r.work;
    outFacts.staticBatches = replay.batches;
    outFacts.replayItems = replay.items;
    outFacts.replayItemLimit = replayDrawLimit;

    outRoom.summary.sourcePath = std::string(canonicalUri);
    // Suppress legacy environment effects; local saber/gameplay cues remain
    // owned by the gameplay presenter and resolved scene policy.
    inOutVisual.hexGlow = false;
    inOutVisual.ledBars = false;
    inOutVisual.starfield = false;
    inOutVisual.animated = false;
    inOutVisual.starCount = 0;
    inOutVisual.nebulaCount = 0;
    outStyle = makeDojoStylePublicationIdentity({}, 0);
    outDraws = std::make_unique<mgfx::scene::StaticSceneDrawCache>(outScene, true);
}

template <auto MemberPtr, typename FactsType>
[[nodiscard]] inline SceneAdoptionFacts makeStaticProc2AAdoptionFacts(
    std::string_view roomWorkloadId,
    std::string_view canonicalUri,
    const FactsType& roomFacts) {
    SceneAdoptionFacts facts;
    facts.requestedRoom = std::string(roomWorkloadId);
    facts.effectiveRoom = std::string(roomWorkloadId);
    facts.requestedProceduralUri = std::string(canonicalUri);
    facts.roomAdopted = true;
    facts.*MemberPtr = roomFacts;
    return facts;
}

[[nodiscard]] inline Room01sVisualIdentity makeStaticProc2AVisualIdentity() noexcept {
    Room01sVisualIdentity result;
    result.floorUnlit = true;
    return result;
}

}  // namespace mdojo
