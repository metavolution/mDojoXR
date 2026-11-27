#pragma once
#include <optional>
#include <string>
#include "render/forest/astra/AstraRenderBudget.h"
#include "render/SceneAdoptionFacts.h"

namespace mdojo {

// Copied cold-path render demand, not gameplay or tracking identity.
struct SceneWorkloadIdentity {
    std::string room;
    std::optional<forest::astra::AstraRenderBudget> astraBudget;
    std::optional<SceneAdoptionFacts> adoption{};
};

inline SceneWorkloadIdentity adoptedSceneWorkloadIdentity(
    SceneAdoptionFacts facts, const forest::astra::AstraRenderBudget& astraBudget) {
    SceneWorkloadIdentity identity;
    identity.room = facts.requestedRoom;
    if (identity.room == "forest-astra") identity.astraBudget = astraBudget;
    identity.adoption = std::move(facts);
    return identity;
}

} // namespace mdojo
