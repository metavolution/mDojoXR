// Independent L01 room: rooml0202. Original room: room03s2.
#include "render/procedural2A/RoomL0202Composition.h"
#include "render/procedural/Room02sRecipe.h"
#include "render/procedural/Room02s2Surfaces.h"
#include "render/procedural2A/RoomL0202Identity.h"
#include "render/Room01sLeanFloor.h"
#include "mgfx/scene/AssetValidation.h"
#include <stdexcept>

namespace mdojo {
RoomL0202Composition buildRoomL0202Composition() {
    namespace proc = mgfx::proc2a;
    namespace shell = procedural;
    RoomL0202Composition result;
    auto config = shell::parseProceduralDojoUri(shell::kRoom02s2Uri);
    // Fit the shell to the shared 15 x 21 m analytic deck. Keep the accepted
    // dark palette, modular panels, louvers, arch profiles and ceiling fixtures.
    config.bayLength = 3.5f;
    config.bayCount = 6;
    config.halfWidth = 7.5f;
    config.floorY = kDojoDeckY;
    config.forwardNudge = -2.0f;
    config.shadingMode = shell::ProceduralShadingMode::LeanBakedUnlit;
    config.generateProceduralTextures = false; // baked-v3 supplies the color payloads
    config.synthesizePunctualLights = false;
    config.hasFloorDeck = false;
    config.enabledSubParts &= ~shell::ProceduralRoomSubPart::FloorDeck;
    // Uniform panel bays give plants predictable free space and preserve the
    // readable wall pattern. Architectural alcove furniture would compete with
    // the independent stone/sand garden supports.
    config.allowBayArchetypeVariation = false;
    auto architecture = shell::buildProceduralDojoRoomResult(config);
    // The shell generator always stamps an analytical atmosphere, even with
    // punctual lights disabled. This baked-unlit composition leaves gameplay
    // and default IBL ownership with the existing presentation, not the shell.
    architecture.scene.atmosphere = {};
    architecture.scene.atmosphereAuthored = false;
    shell::applyRoom02s2Surfaces(architecture.scene);
    if(mgfx::scene::validateScene(architecture.scene).hasErrors())
        throw std::invalid_argument("RoomL0202 architecture is invalid");
    result.envelope = architecture.envelope;
    result.architectureStats = architecture.stats;
    result.architectureRecipe = std::string(shell::kRoom02s2Uri) +
        "&rooml0202=zen-enclosed-v1&bayCount=6&bayLength=3.5&halfWidth=7.5"
        "&floorY=kDojoDeckY&centerZ=-2&floorOwner=analytic&uniformBays=1";
    result.architecture = std::move(architecture.scene);

    proc::Recipe recipe;
    recipe.name = "rooml0202-garden-varied-stones-v6";
    recipe.floorY = result.envelope.floorY;
    recipe.halfWidth = result.envelope.halfX;
    recipe.halfDepth = result.envelope.halfZ;
    recipe.height = result.envelope.ceilingY - result.envelope.floorY;
    recipe.centerZ = result.envelope.forwardZ;
    recipe.keepouts = {{{-3,recipe.floorY,-6},{3,recipe.floorY+3.5f,3}}};
    recipe.groundKeepouts = {{{-recipe.halfWidth,recipe.floorY-.1f,recipe.centerZ-recipe.halfDepth},
                              {recipe.halfWidth,recipe.floorY+.1f,recipe.centerZ+recipe.halfDepth}}};
    // Bay-centred beds remain clear of arches at the bay boundaries. Their
    // reservations include foliage and stones, not merely plant root points.
    for(unsigned bay=0;bay<config.bayCount;++bay) {
        const float z=recipe.centerZ-recipe.halfDepth+(float(bay)+.5f)*config.bayLength;
        for(unsigned side=0;side<2;++side) {
            const auto id=proc::seed(recipe.masterSeed,"rooml0202-garden-slot",bay*2+side);
            const proc::vec3 root{(side?1.f:-1.f)*(recipe.halfWidth-2.2f),recipe.floorY+.25f,z};
            const auto species=static_cast<proc::PlantKind>((bay+side*2)%4);
            const float halfExtent=(species==proc::PlantKind::Fern || species==proc::PlantKind::Lotus)?1.65f:1.2f;
            result.gardenSlots.push_back({id,root,
                {root+proc::vec3(-halfExtent,-.25f,-halfExtent),root+proc::vec3(halfExtent,3.f,halfExtent)},
                species==proc::PlantKind::Bamboo?proc::PlantKind::PineBonsai:
                species==proc::PlantKind::Bonsai?proc::PlantKind::BroadleafBonsai:
                species==proc::PlantKind::Fern?proc::PlantKind::LeafyBush:
                species==proc::PlantKind::Lotus?proc::PlantKind::FlowerCluster:species,
                proc::GardenStoneStyle::Varied});
        }
    }
    const auto limits=proc::limitsFor(recipe.quality);
    // The public budget preimage binds both product inventory admission and
    // the independent garden construction limits; refuse silent policy drift.
    if(limits.uniqueTriangles!=32000 || limits.expandedTriangles!=96000 || limits.instances!=768 ||
       limits.materials!=16 || limits.textureBytes!=8388608 || limits.transientBytes!=100663296 ||
       limits.nodes!=8192 || limits.edges!=16384 || limits.work!=8000000 || limits.textureEdge!=512 ||
       limits.animationChannels!=12 || limits.dynamicInstances!=96 || limits.drawCommands!=128)
        throw std::invalid_argument("RoomL0202 garden budget policy changed");
    auto garden=proc::compileGarden(recipe,result.gardenSlots,limits);
    if(!garden)throw std::invalid_argument("RoomL0202 garden rejected: "+garden.error().message);
    result.garden=std::move(*garden);
    if(!result.garden.dynamics.objects.empty() || !result.garden.animation.empty())
        throw std::invalid_argument("RoomL0202 garden must remain static");

    // The shell and garden were built directly in the authored room frame;
    // bake the shared deck placement into its object, so all three receive
    // exactly the same external worldFromAuthored presentation transform.
    HexFloorParams floorParams;
    floorParams.areaHalfX=result.envelope.halfX;
    floorParams.areaHalfZ=result.envelope.halfZ;
    result.floor=buildRoom01s3AnalyticFloorScene(floorParams,true);
    result.floor.objects.front().transform=dojoHexFloorPlacement();
    if(mgfx::scene::validateScene(result.floor).hasErrors())
        throw std::invalid_argument("RoomL0202 floor is invalid");

    using namespace rooml0202_detail;
    auto& f=result.facts;
    f.uri=std::string(kRoomL0202CompositionUri);
    f.gardenWork=result.garden.report.work;
    f.gardenTransientBytes=result.garden.report.transientBytes;
    Inventory inventory;
    f.architectureSha256=scene(result.architecture,f,inventory);
    f.gardenSha256=scene(result.garden.statics,f,inventory);
    f.floorSha256=scene(result.floor,f,inventory);
    f.recipeSha256=joinHash("rooml0202/recipe/v1",{result.architectureRecipe,
        result.garden.report.recipeSha256,"analytic-floor-guides-v1"});
    f.modulesSha256=joinHash("rooml0202/modules/v1",{"room02s2-shell-baked-v3",
        "proc2a-garden",result.garden.report.modulesSha256,"room01s3-analytic-floor"});
    f.budgetSha256=hashText(kRoomL0202BudgetPreimage);
    f.layoutSha256=joinHash("rooml0202/layout/v1",{result.garden.report.layoutSha256,f.floorSha256});
    f.animationSha256=joinHash("rooml0202/animation/v1",{result.garden.report.animationSha256});
    f.outputSha256=hashText(rooml0202OutputPreimage(f.architectureSha256,f.gardenSha256,f.floorSha256));
    return result;
}
} // namespace mdojo
