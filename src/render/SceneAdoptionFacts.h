#pragma once

#include <string>
#include <utility>
#include <optional>
#include "render/forest/ForestRecipeIdentity.h"
#include "mgfx/scene/TextureSamplingFacts.h"
#include "mgfx/scene/MaterialTextureAssignments.h"
#include "mgfx/scene/TextureContentFacts.h"
#include "render/Room01sPrototypeGeneration.h"
#include "render/procedural/Room02sRecipe.h"
#include <memory>
#include "render/procedural2A/Room03aFacts.h"
#include "render/procedural2A/Room03mFacts.h"
#include "render/procedural2A/Room03xFacts.h"
#include "render/procedural2A/Room03x2Facts.h"
#include "render/procedural2A/Room03s2Facts.h"
#include "render/procedural2A/Room04x1Facts.h"
#include "render/procedural2A/Room04a1Facts.h"
#include "render/procedural2B/Room03BFacts.h"
#include "render/procedural2B/Room03B2Facts.h"

namespace mdojo {

// Copied construction facts. "Draw eligible" describes the active draw branch,
// not visibility, culling results, or a measured draw count.
struct SceneAdoptionFacts {
    std::string requestedRoom;
    std::string effectiveRoom;
    // Request provenance only; the adoption outcome below establishes fallback.
    std::optional<std::string> requestedProceduralUri;
    bool roomAdopted = false;
    bool petalsAdopted = false;
    bool petalsDrawEligible = false;
    bool blossomsAdopted = false;
    bool blossomsDrawEligible = false;
    std::optional<Room01sPrototypeGeneration> room01sPrototypeGeneration;
    std::optional<procedural::Room02sAdoptionFacts> room02s;
    std::optional<Room03aFacts> room03a;
    std::optional<Room03mFacts> room03m;
    std::optional<Room03xFacts> room03x;
    std::optional<Room03x2Facts> room03x2;
    std::optional<Room03s2Facts> room03s2;
    std::optional<Room04x1Facts> room04x1;
    std::optional<Room04a1Facts> room04a1;
    std::optional<Room03BFacts> room03b;
    std::optional<Room03B2Facts> room03b2;
    
    
    std::optional<forest::ForestRecipeIdentity> forestRecipe{};
    // Optional actual adopted slot histograms. Absent historical producers
    // remain unknown; this scope excludes gameplay/HUD/post/environment cubes.
    std::optional<mgfx::scene::TextureSamplingFacts> roomTextureSampling{};
    std::optional<mgfx::scene::TextureSamplingFacts> deckTextureSampling{};
    // Shared immutable scalar matrices; absence carries no assignment proof.
    std::shared_ptr<const mgfx::scene::MaterialTextureAssignments> roomMaterialTextures;
    std::shared_ptr<const mgfx::scene::MaterialTextureAssignments> deckMaterialTextures;
    std::shared_ptr<const mgfx::scene::TextureContentFacts> roomTextureContent;
    std::shared_ptr<const mgfx::scene::TextureContentFacts> deckTextureContent;
};

inline SceneAdoptionFacts makeSceneAdoptionFacts(
    std::string requested, bool forest, bool roomAdopted, bool shellAdopted,
    bool petalsAdopted, bool blossomsAdopted,
    std::optional<std::string> requestedProceduralUri = std::nullopt) {
    SceneAdoptionFacts facts;
    facts.requestedRoom = std::move(requested);
    if (facts.requestedRoom == "procedural-room01" || procedural::isNamedRoom02s(facts.requestedRoom))
        facts.requestedProceduralUri = std::move(requestedProceduralUri);
    // The explicitly requested procedural dojo is owned by the shell handle;
    // for an imported room that same handle instead represents a fallback.
    const bool proceduralRoomAdopted = (facts.requestedRoom == "procedural-room01" ||
        procedural::isNamedRoom02s(facts.requestedRoom)) &&
        !forest && shellAdopted;
    facts.roomAdopted = roomAdopted || proceduralRoomAdopted;
    facts.effectiveRoom = facts.roomAdopted ? facts.requestedRoom
        : (!forest && shellAdopted ? "procedural-shell" : "deck-fallback");
    facts.petalsAdopted = petalsAdopted;
    facts.petalsDrawEligible = forest && roomAdopted && petalsAdopted;
    facts.blossomsAdopted = blossomsAdopted;
    facts.blossomsDrawEligible = forest && roomAdopted && blossomsAdopted;
    return facts;
}

} // namespace mdojo
