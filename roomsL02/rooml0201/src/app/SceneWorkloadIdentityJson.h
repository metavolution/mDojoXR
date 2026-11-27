// Independent L02 room: rooml0201. Original room: room02s1.
#pragma once
// Cold artifact serialization, kept out of the value-only profile headers.
#include <nlohmann/json.hpp>
#include <stdexcept>
#include "app/SceneWorkloadIdentity.h"
#include "app/TextureSamplingFactsJson.h"
#include "app/MaterialTextureAssignmentsJson.h"
#include "app/TextureContentFactsJson.h"
#include "app/Room03aFactsJson.h"
#include "app/Room03mFactsJson.h"
#include "app/Room03xFactsJson.h"
#include "app/Room03x2FactsJson.h"
#include "app/Room03s2FactsJson.h"
#include "app/Room04x1FactsJson.h"
#include "app/Room04a1FactsJson.h"
#include "app/Room03bFactsJson.h"
#include "app/Room03b2FactsJson.h"
#include "app/Proc2BRoomPolicy.h"
#include "app/Room03aSelection.h"
#include "app/Room03bSelection.h"

namespace mdojo {
namespace detail {

template <typename FactsOptMember, auto ResolveUriFn, auto FactsValidFn>
inline void admitOwnedProc2ARoomRecipe(
    const SceneWorkloadIdentity& identity,
    FactsOptMember memberPtr,
    std::string_view workloadId,
    std::string_view displayName,
    std::string_view schema,
    std::string_view floorPolicy,
    nlohmann::json& outRecipe) {
    if (identity.room != workloadId) return;
    if (!identity.adoption || !((*identity.adoption).*memberPtr)) {
        throw std::runtime_error(
            std::string(displayName) + " requires accepted native generation facts");
    }
    const auto& a = *identity.adoption;
    const auto& f = *(a.*memberPtr);
    if (!a.roomAdopted || a.effectiveRoom != workloadId || !a.requestedProceduralUri ||
        ResolveUriFn(*a.requestedProceduralUri) != f.uri || !FactsValidFn(f) ||
        a.forestRecipe || identity.astraBudget) {
        throw std::runtime_error(std::string(displayName) + " recipe/adoption mismatch");
    }
    outRecipe = {
        {"schema", schema},
        {"uri", f.uri},
        {"floor", floorPolicy},
    };
}

template <typename FactsOptMember, auto FactsValidFn, auto FactsJsonFn>
inline void appendOwnedProc2AAdoptionJson(
    const SceneWorkloadIdentity& identity,
    FactsOptMember memberPtr,
    std::string_view workloadId,
    std::string_view displayName,
    nlohmann::json& outAdoption) {
    const auto& optFacts = (*identity.adoption).*memberPtr;
    if (!optFacts) return;
    if (identity.room != workloadId || !FactsValidFn(*optFacts)) {
        throw std::runtime_error(
            "invalid " + std::string(displayName) + " generation attribution");
    }
    outAdoption["procedural2a"] = FactsJsonFn(*optFacts);
}

}  // namespace detail

inline nlohmann::json sceneWorkloadIdentityJson(const SceneWorkloadIdentity& identity) {
    using Json = nlohmann::json;
    if (identity.room.empty()) {
        
        return nullptr;
    }
    if (identity.room == "room01s3" && !identity.adoption)
        throw std::runtime_error("Room01s3 requires accepted scene generation facts");
    if (procedural::isNamedRoom02s(identity.room) && (!identity.adoption || !identity.adoption->room02s))
        throw std::runtime_error("RoomL0201 requires adopted procedural generation facts");
    if (identity.adoption) {
        const auto& a = *identity.adoption;
        const auto roomFactCount = unsigned(bool(a.room03a)) + unsigned(bool(a.room03m)) +
            unsigned(bool(a.room03x)) + unsigned(bool(a.room03x2)) + unsigned(bool(a.room03s2)) +
            unsigned(bool(a.room04x1)) + unsigned(bool(a.room04a1)) + unsigned(bool(a.room03b)) + unsigned(bool(a.room03b2)) + unsigned(bool(a.room02s)) + unsigned();
        if (roomFactCount > 1 || (roomFactCount && (a.forestRecipe || identity.astraBudget)))
            throw std::runtime_error("conflicting room generation facts");
    }
    Json recipe = nullptr;
    
    
    if (identity.room == "room03a") {
        if (!identity.adoption || !identity.adoption->room03a)
            throw std::runtime_error("Room03a requires accepted native generation facts");
        const auto&a=*identity.adoption;const auto&f=*a.room03a;
        if (!a.roomAdopted || a.effectiveRoom!="room03a" || !a.requestedProceduralUri ||
            resolveRoom03a(*a.requestedProceduralUri)!=f.uri || a.room03m || a.room03x || a.room03x2 || a.room04x1 || !f.replayItems ||
            f.replayItems>f.replayItemLimit || f.outputSha256.size()!=64)
            throw std::runtime_error("Room03a recipe/adoption mismatch");
        recipe={{"schema","mdojoxr.room03a.recipe.v1"},{"uri",f.uri},
            {"floor","shared-analytic-training-floor-v1"}};
    }
    detail::admitOwnedProc2ARoomRecipe<
        decltype(&SceneAdoptionFacts::room03m), &resolveRoom03m, &room03mFactsValid>(
        identity, &SceneAdoptionFacts::room03m, "room03m", "Room03m",
        "mdojoxr.room03m.recipe.v1", "owned-procedural-training-floor-v1", recipe);
    if (identity.room == "room03m") {
        // The admitted canonical selection is the authority for the new
        // geometry recipe; legacy descriptors retain their exact schema.
        const auto selection = lookupRoom03mSelection(identity.adoption->room03m->uri);
        if (selection && selection->variant == Room03mRecipeVariant::PanelStudyReadable)
            recipe["readablePanelUvs"] = true;
    }
    detail::admitOwnedProc2ARoomRecipe<
        decltype(&SceneAdoptionFacts::room03x), &resolveRoom03x, &room03xFactsValid>(
        identity, &SceneAdoptionFacts::room03x, "room03x", "Room03x",
        "mdojoxr.room03x.recipe.v1", "owned-procedural-training-floor-v1", recipe);
    detail::admitOwnedProc2ARoomRecipe<
        decltype(&SceneAdoptionFacts::room03x2), &resolveRoom03x2, &room03x2FactsValid>(
        identity, &SceneAdoptionFacts::room03x2, "room03x2", "Room03x2",
        "mdojoxr.room03x2.recipe.v1", "owned-procedural-training-floor-v1", recipe);
    detail::admitOwnedProc2ARoomRecipe<
        decltype(&SceneAdoptionFacts::room03s2), &resolveRoom03s2, &room03s2FactsValid>(
        identity, &SceneAdoptionFacts::room03s2, "room03s2", "Room03s2",
        "mdojoxr.room03s2.recipe.v1", "owned-analytic-training-floor-v1", recipe);
    detail::admitOwnedProc2ARoomRecipe<
        decltype(&SceneAdoptionFacts::room04a1), &resolveRoom04a1, &room04a1FactsValid>(
        identity, &SceneAdoptionFacts::room04a1, "room04a1", "Room04a1",
        "mdojoxr.room04a1.recipe.v1", "owned-procedural-training-floor-v1", recipe);
    detail::admitOwnedProc2ARoomRecipe<
        decltype(&SceneAdoptionFacts::room04x1), &resolveRoom04x1, &room04x1FactsValid>(
        identity, &SceneAdoptionFacts::room04x1, "room04x1", "Room04x1",
        "mdojoxr.room04x1.recipe.v1", "owned-procedural-training-floor-v1", recipe);

    if (const auto* modern2B = findProc2BModernRoomById(identity.room)) {
        if (!identity.adoption || !identity.adoption->room03b2)
            throw std::runtime_error("Room03B2/Room04B1/Room04B2/Room04B3 requires accepted native generation facts");
        const auto& a = *identity.adoption;
        const auto& f = *a.room03b2;
        if (!a.roomAdopted || a.effectiveRoom != identity.room || !a.requestedProceduralUri ||
            findProc2BModernRoomByUri(f.uri) != modern2B ||
            *a.requestedProceduralUri != f.requestedUri ||
            !room03b2RecipeMatches(f, *a.requestedProceduralUri) || !room03b2FactsValid(f))
            throw std::runtime_error("Room03B2/Room04B1/Room04B2/Room04B3 recipe/adoption mismatch");
        recipe = {{"schema", modern2B->recipeVersion},
                  {"uri", f.uri},
                  {"requestedUri", *a.requestedProceduralUri}, {"tier", f.tierName},
                  {"floor", "owned-procedural2b2-court-v1"}};
    }
    if (identity.room == "room03b") {
        if (!identity.adoption || !identity.adoption->room03b)
            throw std::runtime_error("Room03B requires accepted native generation facts");
        const auto& a = *identity.adoption;
        const auto& f = *a.room03b;
        if (!a.roomAdopted || a.effectiveRoom != "room03b" || !a.requestedProceduralUri ||
            !room03bRuntimeRecipeMatches(f, *a.requestedProceduralUri) || !room03bFactsValid(f) ||
            a.forestRecipe || identity.astraBudget)
            throw std::runtime_error("Room03B recipe/adoption mismatch");
        recipe = {{"schema", "mdojoxr.room03b.recipe.v2"},
            {"uri", f.uri},
            {"requestedUri", *a.requestedProceduralUri},
            {"worldVariant", f.worldVariant},
            {"tier", f.tierName},
            {"floor", "owned-procedural2b-court-floor-v1"}};
    }
    if (procedural::isNamedRoom02s(identity.room)) {
        const auto& a = *identity.adoption;
        if (!a.roomAdopted || a.effectiveRoom != identity.room ||
            !a.requestedProceduralUri || procedural::room02sName(*a.requestedProceduralUri) != identity.room ||
            a.room02s->roomVertices == 0 || a.room02s->roomTriangles == 0)
            throw std::runtime_error("RoomL0201 procedural recipe/adoption mismatch");
        recipe = {{"schema", "mdojoxr.rooml0201.recipe.v1"},
            {"revision", procedural::kRoom02sRecipeRevision},
            {"uri", *a.requestedProceduralUri}, {"floor", procedural::kRoom02sFloorPolicy}};
    }
    if (identity.astraBudget) {
        const auto& b = *identity.astraBudget;
        recipe = {{"seed", forest::astra::kSceneSeed},
                  {"generatorRevision", forest::astra::kGeneratorRevision},
                  {"budget", {{"terrainGridX", b.terrainGridX}, {"terrainGridZ", b.terrainGridZ},
                      {"textureEdge", b.textureEdge}, {"maxTrees", b.maxTrees},
                      {"maxBoulders", b.maxBoulders}, {"maxFerns", b.maxFerns},
                      {"maxGrassClusters", b.maxGrassClusters}, {"flowerColonies", b.flowerColonies},
                      {"flowersPerColony", b.flowersPerColony},
                      {"canopyShadowLeafStride", b.canopyShadowLeafStride},
                      {"fernShadowCasterRadius", b.fernShadowCasterRadius}}}};
    }
    if (identity.room == "forest-lichtung" && identity.adoption &&
        identity.adoption->forestRecipe) {
        const auto& b = *identity.adoption->forestRecipe;
        recipe = {{"seed", b.seed}, {"generatorRevision", b.generatorRevision},
            {"budget", {{"terrainGridX", b.terrainGridX}, {"terrainGridZ", b.terrainGridZ},
                {"terrainSectorsX", b.terrainSectorsX}, {"terrainSectorsZ", b.terrainSectorsZ},
                {"textureEdge", b.textureEdge}, {"maxTrees", b.maxTrees},
                {"maxBoulders", b.maxBoulders}, {"maxFerns", b.maxFerns},
                {"maxGrassClusters", b.maxGrassClusters}, {"flowerColonies", b.flowerColonies},
                {"flowersPerColony", b.flowersPerColony}, {"petals", b.petals}}},
            {"features", {{"backdrop", b.backdrop}, {"sunbeams", b.sunbeams},
                {"proceduralTextures", b.proceduralTextures}, {"extendedPbr", b.extendedPbr}}}};
    }
    Json result = {{"room", identity.room}, {"recipe", recipe}};
    if (identity.adoption) {
        const auto& a = *identity.adoption;
        result["adoption"] = {
            {"effectiveRoom", a.effectiveRoom}, {"roomAdopted", a.roomAdopted},
            {"petalsAdopted", a.petalsAdopted}, {"petalsDrawEligible", a.petalsDrawEligible},
            {"blossomsAdopted", a.blossomsAdopted},
            {"blossomsDrawEligible", a.blossomsDrawEligible}};
        if (a.requestedProceduralUri) {
            result["adoption"]["requestedProceduralUri"] = *a.requestedProceduralUri;
        }
        
        
        if (a.room02s) {
            if (!procedural::isNamedRoom02s(identity.room))
                throw std::runtime_error("procedural RoomL0201 facts cannot relabel another room");
            result["adoption"]["proceduralRoom"] = {
                {"roomVertices", a.room02s->roomVertices},
                {"roomTriangles", a.room02s->roomTriangles},
                {"decorationsAdopted", a.room02s->decorationsAdopted}};
        }
        if (a.room03a) {
            if (identity.room != "room03a") throw std::runtime_error("Room03a facts cannot relabel another room");
            result["adoption"]["procedural2a"]=room03aFactsJson(*a.room03a);
        }
        detail::appendOwnedProc2AAdoptionJson<
            decltype(&SceneAdoptionFacts::room03m), &room03mFactsValid, &room03mFactsJson>(
            identity, &SceneAdoptionFacts::room03m, "room03m", "Room03m", result["adoption"]);
        detail::appendOwnedProc2AAdoptionJson<
            decltype(&SceneAdoptionFacts::room03x), &room03xFactsValid, &room03xFactsJson>(
            identity, &SceneAdoptionFacts::room03x, "room03x", "Room03x", result["adoption"]);
        detail::appendOwnedProc2AAdoptionJson<
            decltype(&SceneAdoptionFacts::room03x2), &room03x2FactsValid, &room03x2FactsJson>(
            identity, &SceneAdoptionFacts::room03x2, "room03x2", "Room03x2", result["adoption"]);
        detail::appendOwnedProc2AAdoptionJson<
            decltype(&SceneAdoptionFacts::room03s2), &room03s2FactsValid, &room03s2FactsJson>(
            identity, &SceneAdoptionFacts::room03s2, "room03s2", "Room03s2", result["adoption"]);
        detail::appendOwnedProc2AAdoptionJson<
            decltype(&SceneAdoptionFacts::room04a1), &room04a1FactsValid, &room04a1FactsJson>(
            identity, &SceneAdoptionFacts::room04a1, "room04a1", "Room04a1", result["adoption"]);
        detail::appendOwnedProc2AAdoptionJson<
            decltype(&SceneAdoptionFacts::room04x1), &room04x1FactsValid, &room04x1FactsJson>(
            identity, &SceneAdoptionFacts::room04x1, "room04x1", "Room04x1", result["adoption"]);
        if (a.room03b2) {
            if (findProc2BModernRoomById(identity.room) == nullptr || !room03b2FactsValid(*a.room03b2))
                throw std::runtime_error("invalid Room03B2/Room04B1/Room04B2/Room04B3 generation attribution");
            result["adoption"]["procedural2b"] = room03b2FactsJson(*a.room03b2);
        }
        if (a.room03b) {
            if (identity.room != "room03b" || !room03bFactsValid(*a.room03b))
                throw std::runtime_error("invalid Room03B generation attribution");
            result["adoption"]["procedural2b"] = room03bFactsJson(*a.room03b);
        }
        if (a.room01sPrototypeGeneration) {
            if (identity.room != "room01s3" || !a.room01sPrototypeGeneration->valid())
                throw std::runtime_error("invalid Room01s3 generation attribution");
            result["adoption"]["room01sPrototypeGeneration"] = {
                {"schema", kRoom01sPrototypeGenerationSchema},
                {"revision", a.room01sPrototypeGeneration->revision},
                {"staticSceneSubmission", kRoom01sStaticSubmissionPolicy},
                {"unlitMaterialBinding", "inline-generation-v1"},
                {"floorGuideTreatment", kRoom01sFloorGuidePolicy}};
        } else if (identity.room == "room01s3") {
            throw std::runtime_error("Room01s3 generation attribution is missing");
        }
        if (a.roomTextureSampling || a.deckTextureSampling) {
            if (!a.roomTextureSampling || !a.deckTextureSampling)
                throw std::runtime_error("Room/deck texture sampling scope is incomplete");
            result["adoption"]["textureSampling"] = {
                {"schema", "adopted-room-deck-texture-sampling-v1"},
                {"room", textureSamplingFactsJson(*a.roomTextureSampling)},
                {"deck", textureSamplingFactsJson(*a.deckTextureSampling)}};
        }
        if (a.roomMaterialTextures || a.deckMaterialTextures) {
            result["adoption"]["materialTextureAssignments"] = {
                {"schema", "adopted-room-deck-material-textures-v1"},
                {"room", materialTextureAssignmentsJson(a.roomMaterialTextures)},
                {"deck", materialTextureAssignmentsJson(a.deckMaterialTextures)}};
        }
        if (a.roomTextureContent || a.deckTextureContent) {
            result["adoption"]["textureContent"] = {
                {"schema", "adopted-room-deck-texture-content-v1"},
                {"room", textureContentFactsJson(a.roomTextureContent)},
                {"deck", textureContentFactsJson(a.deckTextureContent)}};
        }
    }
    return result;
}

} // namespace mdojo
