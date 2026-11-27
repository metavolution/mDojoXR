// procedural_worlds_architecture_contract.cpp — Architectural regression contract
// for unified procedural world infrastructure:
//   1. `mdojo::uri_query` zero-allocation query tokenizer & scalar grammar
//   2. `mdojo::kProc2BModernRoomDescriptors` declarative Proc2B room policy
//   3. `mdojo::procedural2B` visibility-safe batch & 17-slot sub-scene compaction
//   4. `roomsF03` procedural world grammars (`RoomF0307..09`, `ForestOpusRecipeUri`)
//      and `ForestScenePartition` static/dynamic replay & undergrowth shadow split.

#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

#include "app/Proc2BRoomPolicy.h"
#include "app/UriQueryView.h"
#include "render/procedural2B/Room03BSceneCompaction.h"
#include "roomsF03/roomf0301_remake3carb/src/render/forest/ForestScenePartition.h"
#include "roomsF03/roomf0307_remake3carb/src/app/RoomF0307Remake3CarbRecipeGrammar.h"
#include "roomsF03/roomf0308_remake3carb/src/app/RoomF0308Remake3CarbRecipeGrammar.h"
#include "roomsF03/roomf0309_remake3carb/src/app/RoomF0309Remake3CarbRecipeGrammar.h"
#include "roomsF03/roomf0310_remake3carb/mGFX/3dEpiSculpTMorph/forest_opus/ForestOpusRecipeUri.h"

namespace {

void checkUriQueryViewPrimitives() {
    using namespace mdojo::uri_query;

    constexpr std::array<QueryFieldDescriptor, 3> fields{{
        {"seed", {}},
        {"dark", {"alignment", "cyber"}},
        {"portal", {}},
    }};

    assert(!parseQueryFields("", fields).has_value());
    assert(parseQueryFields("", fields).error().kind == QueryFailureKind::EmptyQuery);
    assert(parseQueryFields("seed=1&", fields).error().kind == QueryFailureKind::EmptyPair);
    assert(parseQueryFields("seed=1&&portal=0", fields).error().kind == QueryFailureKind::MalformedPair);
    assert(parseQueryFields("=1", fields).error().kind == QueryFailureKind::MalformedPair);
    assert(parseQueryFields("seed=", fields).error().kind == QueryFailureKind::MalformedPair);
    assert(parseQueryFields("seed=1=2", fields).error().kind == QueryFailureKind::MalformedPair);
    assert(parseQueryFields("bogus=1", fields).error().kind == QueryFailureKind::UnknownKey);

    const auto aliasDup = parseQueryFields("dark=0.2&cyber=0.4", fields);
    assert(!aliasDup.has_value());
    assert(aliasDup.error().kind == QueryFailureKind::DuplicateKey);
    assert(aliasDup.error().token == "dark");

    const auto ok = parseQueryFields("cyber=0.25&seed=99&portal=hangar", fields);
    assert(ok.has_value());
    assert((*ok)[0] == "99");
    assert((*ok)[1] == "0.25");
    assert((*ok)[2] == "hangar");

    float f = -1.0f;
    assert(parseFiniteFloat("-0.0", f, 0.0f, 1.0f));
    assert(!std::signbit(f));
    assert(formatCanonicalFloat(-0.0f) == "0");
    assert(!parseFiniteFloat("nan", f, -10.0f, 10.0f));
    assert(!parseFiniteFloat("inf", f, -10.0f, 10.0f));
    assert(!parseFiniteFloat("1.5px", f, 0.0f, 2.0f));

    std::uint32_t bounded = 0;
    assert(parseBoundedInteger<std::uint32_t>("8", bounded, 1u, 8u) && bounded == 8u);
    assert(!parseBoundedInteger<std::uint32_t>("0", bounded, 1u, 8u));
    assert(!parseBoundedInteger<std::uint32_t>("9", bounded, 1u, 8u));

    bool b = false;
    assert(parseBoolean("on", b, BooleanStyle::OnOff) && b);
    assert(!parseBoolean("hangar", b, BooleanStyle::OnOff));
    assert(parseBoolean("hangar", b, BooleanStyle::OpenClosedHangar) && b);
}

void checkProc2BModernPolicyTable() {
    using namespace mdojo;

    assert(kProc2BModernRoomDescriptors.size() == 6u);
    const auto* r05b = findProc2BModernRoomByUri("procedural2B://room05b?seed=7&tier=high");
    assert(r05b != nullptr && r05b->workloadId == "room05b");
    assert(r05b->requiresFlowModules && r05b->usesFlowReplacementBudget);

    const auto* r03b2 = findProc2BModernRoomById("room03b2");
    assert(r03b2 != nullptr && !r03b2->requiresFlowModules);

    const auto canon = r05b->resolveCanonicalUri("procedural2B://room05b?seed=7");
    const auto effective = r05b->resolveCanonicalUri("procedural2B://room05b?seed=7&tier=high");
    assert(r05b->matchesEffectiveRecipe(canon, effective));
    assert(!r05b->matchesEffectiveRecipe("procedural2B://room05b?seed=8", effective));

    assert(resolveProc2BModernReplacementTier(effective, true, room03b2::Tier::Med) ==
           room03b2::Tier::High);
    bool threwMissingTier = false;
    try {
        (void)resolveProc2BModernReplacementTier(canon, true, room03b2::Tier::Med);
    } catch (const std::invalid_argument&) {
        threwMissingTier = true;
    }
    assert(threwMissingTier);
}

void checkSceneCompactionAndVisibilityDiscipline() {
    using namespace mgfx;

    auto makeBatch = [](std::uint32_t first, std::uint32_t count, VisibilityPolicy vis) {
        scene::SceneHandle::StaticBatch b{};
        b.meshIndex = 0;
        b.materialIndex = 0;
        b.firstInstance = first;
        b.instanceCount = count;
        b.castShadows = true;
        b.windSway = false;
        b.visibility = vis;
        b.bounds = {{0.0f, 0.0f, 0.0f}, 1.0f};
        return b;
    };

    std::vector<scene::SceneHandle::StaticBatch> batches{
        makeBatch(0, 2, VisibilityPolicy::Normal),
        makeBatch(2, 3, VisibilityPolicy::AlwaysRender),
        makeBatch(5, 4, VisibilityPolicy::AlwaysRender),
    };

    mdojo::procedural2B::compactRoom03BStaticBatchVector(batches);
    // Normal and AlwaysRender must NOT merge; contiguous AlwaysRender runs MUST merge.
    assert(batches.size() == 2u);
    assert(batches[0].visibility == VisibilityPolicy::Normal);
    assert(batches[0].instanceCount == 2u);
    assert(batches[1].visibility == VisibilityPolicy::AlwaysRender);
    assert(batches[1].instanceCount == 7u);
}

void checkF03GrammarsAndForestPartition() {
    // 1. RoomF0307 (Proc2B2) UriQueryView grammar round-trip & rejection
    {
        const auto p = mdojo::roomf0307_remake3carb::parse(
            mdojo::roomf0307_remake3carb::kDefaultUri);
        assert(p.has_value());
        const auto canon = mdojo::roomf0307_remake3carb::canonicalUri(*p);
        const auto p2 = mdojo::roomf0307_remake3carb::parse(canon);
        assert(p2.has_value());
        assert(mdojo::roomf0307_remake3carb::canonicalUri(*p2) == canon);
        assert(mdojo::roomf0307_remake3carb::parse("roomf0307_remake3carb").has_value());
        assert(!mdojo::roomf0307_remake3carb::parse("roomf0207").has_value());
        assert(!mdojo::roomf0307_remake3carb::parse(
                   "procedural2B://roomf0307_remake3carb?seed=1&seed=2")
                    .has_value());
        assert(!mdojo::roomf0307_remake3carb::parse(
                   "procedural2B://roomf0307_remake3carb?bogus=1")
                    .has_value());
    }

    // 2. RoomF0308 & RoomF0309 (Proc2B) UriQueryView grammar + alias duplicate rejection
    {
        const auto p = mdojo::roomf0308_remake3carb::parse(
            mdojo::roomf0308_remake3carb::kDefaultUri);
        assert(p.has_value());
        const auto canon = mdojo::roomf0308_remake3carb::canonicalUri(*p);
        const auto p2 = mdojo::roomf0308_remake3carb::parse(canon);
        assert(p2.has_value());
        assert(mdojo::roomf0308_remake3carb::canonicalUri(*p2) == canon);
        assert(mdojo::roomf0308_remake3carb::parse("roomf0308_remake3carb-forest").has_value());
        assert(mdojo::roomf0308_remake3carb::isRoomToken("roomf0308_remake3carb:8080"));
        assert(!mdojo::roomf0308_remake3carb::parse("roomf0308_remake3carb:8080").has_value());
        assert(!mdojo::roomf0308_remake3carb::parse(
                   "procedural2B://roomf0308_remake3carb?dark=0.5&cyber=0.2")
                    .has_value());
        assert(mdojo::roomf0308_remake3carb::parse(
                   "procedural2B://roomf0308_remake3carb?portal=hangar")
                   .has_value());
        assert(!mdojo::roomf0308_remake3carb::parse(
                   "procedural2B://roomf0308_remake3carb?starfield=hangar")
                    .has_value());
        assert(!mdojo::roomf0308_remake3carb::isRoomToken("roomf0208"));

        const auto p9 = mdojo::roomf0309_remake3carb::parse(
            mdojo::roomf0309_remake3carb::kDefaultUri);
        assert(p9.has_value());
        assert(!mdojo::roomf0309_remake3carb::isRoomToken("roomf0209"));
    }

    // 3. Forest Opus Recipe URI grammar (10..16)
    {
        namespace r = epi_sculpt::roomf0310_remake3carb::recipe_uri;
        const auto bare = r::parseRecipeUri(
            "procedural://roomf0310_remake3carb", "procedural://roomf0310_remake3carb", 8192, 512);
        assert(bare.has_value() && !bare->biome.has_value());

        const auto param = r::parseRecipeUri(
            "procedural://roomf0310_remake3carb?biome=alpine&season=0.45&quality=high&seed=777"
            "&petals=512&pollinators=64&lod=1&lod_radius=28.5&gusts=0&glow=1&exposure=1.15",
            "procedural://roomf0310_remake3carb", 8192, 512);
        assert(param.has_value());
        assert(*param->biome == "alpine");
        assert(*param->seed == 777u);
        assert(*param->petals == 512u);
        assert(*param->gusts == false);

        const auto canon = r::formatCanonicalRecipeUri(
            "procedural://roomf0310_remake3carb", "alpine", 0.45f, "high",
            777u, 512u, 64u, true, 28.5f, false, true, 1.15f);
        assert(r::parseRecipeUri(canon, "procedural://roomf0310_remake3carb", 8192, 512).has_value());
        assert(!r::parseRecipeUri(
                   "procedural://roomf0310_remake3carb?biome=mars",
                   "procedural://roomf0310_remake3carb", 8192, 512)
                    .has_value());
    }

    // 4. ForestScenePartition disjoint texture compaction + undergrowth shadow twin splitting
    {
        mgfx::scene::Scene scn;
        scn.sourceFormat = "PROCEDURAL";
        scn.textures.resize(4);
        scn.meshes.resize(2);

        mgfx::scene::MaterialDef staticMat{};
        staticMat.baseColor = 0;
        staticMat.alphaMode = mgfx::scene::AlphaMode::Opaque;

        mgfx::scene::MaterialDef windMat{};
        windMat.normal = 1;
        windMat.clearcoatNormalTex = 2;
        windMat.alphaMode = mgfx::scene::AlphaMode::Opaque;

        scn.materials.push_back(staticMat);
        scn.materials.push_back(windMat);

        mgfx::scene::SceneObject terrainObj{};
        terrainObj.name = "forest-lichtung/terrain-s0_0";
        terrainObj.mesh = 0;
        terrainObj.material = 0;
        terrainObj.windSway = false;
        scn.objects.push_back(terrainObj);

        mgfx::scene::SceneObject fernObj{};
        fernObj.name = "forest-lichtung_plastic_remake3carb/ferns-v0";
        fernObj.mesh = 1;
        fernObj.material = 1;
        fernObj.windSway = true;
        fernObj.castShadows = true;
        fernObj.metadata["mdojo:surface"] = "forest.foliage";
        mgfx::math::mat4 nearM(1.0f), farM(1.0f);
        nearM[3] = {1.0f, 0.0f, -2.0f, 1.0f};
        farM[3] = {12.0f, 0.0f, -15.0f, 1.0f};
        fernObj.instanceTransforms = {nearM, farM};
        scn.objects.push_back(fernObj);

        mdojo::forest::applyForestUndergrowthShadowDiscipline(scn, 8.0f, 7.0f);
        assert(scn.objects.size() == 3u);
        assert(scn.objects[1].castShadows && scn.objects[1].instanceTransforms.size() == 1u);
        assert(!scn.objects[2].castShadows && scn.objects[2].instanceTransforms.size() == 1u);

        const auto part = mdojo::forest::partitionForestSceneForReplay(scn);
        assert(part.staticObjects == 1u);
        assert(part.dynamicObjects == 2u);
        assert(part.staticScene.textures.size() == 1u);
        assert(part.dynamicScene.textures.size() == 2u);
        assert(part.staticScene.sourceFormat == "PROCEDURAL");
        assert(part.dynamicScene.sourceFormat == "PROCEDURAL");
    }
}

}  // namespace

int main() {
    checkUriQueryViewPrimitives();
    checkProc2BModernPolicyTable();
    checkSceneCompactionAndVisibilityDiscipline();
    checkF03GrammarsAndForestPartition();
    std::cout << "procedural worlds architecture contract ok\n";
    return 0;
}
