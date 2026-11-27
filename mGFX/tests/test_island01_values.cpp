#include "island01/IslandGenerationPlan.h"
#include "island01/IslandPresentationPolicy.h"
#include "island01/IslandWorldRecipe.h"
#include "island01/IslandViewCone.h"

#include <cmath>
#include <glm/geometric.hpp>
#include <iostream>
#include <limits>
#include <set>
#include <random>
#include <stdexcept>
#include <string>

namespace island = epi::island01;
using nlohmann::json;

namespace {
void require(bool condition,const char* message) {
    if(!condition)throw std::runtime_error(message);
}
void recipeContracts() {
    island::IslandWorldRecipe recipe;
    recipe.seed=987654321;
    recipe.population.meadowGrassDensity=.31;
    recipe.population.rocksAffectWater=true;
    recipe.material.vegetationHue=.61;
    recipe.terrain.coveDepthFraction=.07;
    recipe.terrain.coveWidthRadians=.9;
    recipe.terrain.coveDirectionRadians=-1.4;
    recipe.terrain.lakeElongation=.15;
    recipe.terrain.lakeDirectionRadians=1.7;
    recipe.population.aquaticRockDensity=.21;
    recipe.material.lakeGravelCoverage=.35;
    require(island::validateRecipe(recipe).empty(),"authored recipe should validate");
    const json encoded=recipe;
    require(encoded.at("schemaVersion")==6 && encoded.at("material").at("generatorVersion")==4 &&
            encoded.at("population").at("bankGrassGeneratorVersion")==2 &&
            encoded.at("population").at("emergentGrassGeneratorVersion")==2,
            "schema 6 must persist material and shoreline placement versions");
    const auto decoded=json::parse(encoded.dump()).get<island::IslandWorldRecipe>();
    require(json(decoded)==encoded,"JSON roundtrip changed authored values");

    auto invalid=recipe;
    invalid.terrain.minimumSaddleMeters=invalid.terrain.lakeHighWaterMeters;
    require(!island::validateRecipe(invalid).empty(),"saddle at high-water level must be rejected");
    invalid=recipe;invalid.population.treeDensity=std::numeric_limits<double>::quiet_NaN();
    require(!island::validateRecipe(invalid).empty(),"nonfinite density must be rejected");
    invalid=recipe;invalid.generatorVersion=island::IslandWorldRecipe::kGeneratorVersion+1;
    require(!island::validateRecipe(invalid).empty(),"unknown generator must be rejected");
    invalid=recipe;invalid.generatorVersion=6;
    require(!island::validateRecipe(invalid).empty(),"v6 generator must not silently acquire v7 habitat semantics");
    invalid=recipe;invalid.generatorVersion=7;
    require(!island::validateRecipe(invalid).empty(),"v7 generator must not silently acquire v8 terrain semantics");
    invalid=recipe;invalid.terrain.coveDepthFraction=.161;
    require(!island::validateRecipe(invalid).empty(),"excess cove depth must reject");
    invalid=recipe;invalid.terrain.coveWidthRadians=0;
    require(!island::validateRecipe(invalid).empty(),"zero cove width must reject");
    invalid=recipe;invalid.terrain.coveDirectionRadians=std::numeric_limits<double>::infinity();
    require(!island::validateRecipe(invalid).empty(),"nonfinite cove direction must reject");
    invalid=recipe;invalid.terrain.lakeElongation=-.01;
    require(!island::validateRecipe(invalid).empty(),"negative lake elongation must reject");
    invalid=recipe;invalid.terrain.lakeDirectionRadians=4;
    require(!island::validateRecipe(invalid).empty(),"out-of-range lake direction must reject");
    invalid=recipe;invalid.population.aquaticRockDensity=-.01;
    require(!island::validateRecipe(invalid).empty(),"invalid aquatic density must reject");
    invalid=recipe;invalid.population.aquaticRockGeneratorVersion=2;
    require(!island::validateRecipe(invalid).empty(),"unknown aquatic generator must reject");
    invalid=recipe;invalid.population.emergentGrassDensity=1.01;
    require(!island::validateRecipe(invalid).empty(),"invalid emergent density must reject");
    invalid=recipe;invalid.population.emergentGrassSpacingMeters=.49;
    require(!island::validateRecipe(invalid).empty(),"invalid emergent spacing must reject");
    invalid=recipe;invalid.population.meadowSpacingMeters=std::numeric_limits<double>::infinity();
    require(!island::validateRecipe(invalid).empty(),"nonfinite meadow spacing must reject");
    invalid=recipe;invalid.population.emergentGrassGeneratorVersion=3;
    require(!island::validateRecipe(invalid).empty(),"unknown emergent generator must reject");
    invalid=recipe;invalid.population.bankGrassGeneratorVersion=0;
    require(!island::validateRecipe(invalid).empty(),"unknown bank generator must reject");
    invalid=recipe;invalid.material.lakeGravelCoverage=1.01;
    require(!island::validateRecipe(invalid).empty(),"invalid lake bed coverage must reject");
    invalid=recipe;invalid.material.generatorVersion=2;
    require(!island::validateRecipe(invalid).empty(),"unsupported material generator must reject");

    const auto rejectsWithoutMutation=[&](json bad) {
        auto target=recipe;bool rejected=false;
        try { island::from_json(bad,target); } catch(const std::exception&) { rejected=true; }
        require(rejected,"malformed or invalid JSON must be rejected");
        require(json(target)==encoded,"rejected JSON partially changed destination");
    };
    auto bad=encoded;bad["population"]["candidateLimit"]=-1;rejectsWithoutMutation(bad);
    bad=encoded;bad["terrain"]["lakeDiameterMeters"]=recipe.terrain.islandSpanMeters;rejectsWithoutMutation(bad);
    bad=encoded;bad["population"].erase("patchiness");rejectsWithoutMutation(bad);
    bad=encoded;bad["schemaVersion"]=island::IslandWorldRecipe::kSchemaVersion+1;rejectsWithoutMutation(bad);
    bad=encoded;bad["generatorVersion"]=6;rejectsWithoutMutation(bad);
    bad=encoded;bad["schemaVersion"]=2;bad["generatorVersion"]=7;
    for (auto field:{"coveDepthFraction","coveWidthRadians","coveDirectionRadians","lakeElongation","lakeDirectionRadians"})
        bad["terrain"].erase(field);
    rejectsWithoutMutation(bad);
    bad=encoded;bad["terrain"].erase("lakeElongation");rejectsWithoutMutation(bad);
    bad=encoded;bad["population"].erase("aquaticRockDensity");rejectsWithoutMutation(bad);
    bad=encoded;bad["population"]["aquaticRockGeneratorVersion"]=-1;rejectsWithoutMutation(bad);
    bad=encoded;bad["population"].erase("emergentGrassDensity");rejectsWithoutMutation(bad);
    bad=encoded;bad["population"]["emergentGrassGeneratorVersion"]=-1;rejectsWithoutMutation(bad);
    bad=encoded;bad["population"].erase("bankGrassGeneratorVersion");rejectsWithoutMutation(bad);
    for (const json version:{json(-1),json(0),json(3),json(2.0),json("2"),json(UINT64_C(4294967296))}) {
        bad=encoded;bad["population"]["bankGrassGeneratorVersion"]=version;rejectsWithoutMutation(bad);
    }
    bad=encoded;bad["material"].erase("lakeGravelCoverage");rejectsWithoutMutation(bad);
    bad=encoded;bad["material"].erase("generatorVersion");rejectsWithoutMutation(bad);
    for (const json version : {json(-1),json(2),json(5),json(3.0),json("3"),json(UINT64_C(4294967296))}) {
        bad=encoded;bad["material"]["generatorVersion"]=version;rejectsWithoutMutation(bad);
    }
    auto schema4=encoded;schema4["schemaVersion"]=4;schema4["material"].erase("generatorVersion");
    schema4["population"].erase("bankGrassGeneratorVersion");schema4["population"]["emergentGrassGeneratorVersion"]=1;
    const auto migrated4=schema4.get<island::IslandWorldRecipe>();
    auto legacyExpected=encoded;legacyExpected["material"]["generatorVersion"]=3;legacyExpected["population"]["bankGrassGeneratorVersion"]=1;
    legacyExpected["population"]["emergentGrassGeneratorVersion"]=1;
    require(json(migrated4)==legacyExpected,"schema4/gen8 must retain legacy placement and reconstitute material v3");
    auto schema5=legacyExpected;schema5["schemaVersion"]=5;
    schema5["population"].erase("bankGrassGeneratorVersion");
    require(json(schema5.get<island::IslandWorldRecipe>())==legacyExpected,
            "schema5/gen8 must retain both legacy placement rules");
    schema4["material"]["generatorVersion"]=2;rejectsWithoutMutation(schema4);
    auto old=encoded;old["schemaVersion"]=3;
    old["population"].erase("aquaticRockDensity");old["population"].erase("aquaticRockGeneratorVersion");
    for (auto field:{"meadowSpacingMeters","bankSpacingMeters","emergentGrassDensity",
                     "emergentGrassSpacingMeters","emergentGrassGeneratorVersion"}) old["population"].erase(field);
    old["material"].erase("lakeGravelCoverage");
    old["material"].erase("generatorVersion");
    const auto migrated=old.get<island::IslandWorldRecipe>();
    require(migrated.schemaVersion==6 && migrated.generatorVersion==8 && migrated.material.generatorVersion==3 &&
            migrated.population.aquaticRockDensity==0 && migrated.material.lakeGravelCoverage==0 &&
            migrated.population.bankGrassGeneratorVersion==1 && migrated.population.emergentGrassGeneratorVersion==1 &&
            migrated.population.emergentGrassDensity==0 && migrated.population.meadowSpacingMeters==1 &&
            migrated.population.bankSpacingMeters==1 && migrated.population.meadowGrassDensity==recipe.population.meadowGrassDensity,
            "schema3/gen8 must preserve old grass spacing and density and disable new habitat");
    old["generatorVersion"]=7;rejectsWithoutMutation(old);
}

void candidateContracts() {
    island::IslandWorldRecipe low,high=low;
    low.population.meadowGrassDensity=.2;high.population.meadowGrassDensity=.8;
    const auto layer=static_cast<std::uint64_t>(island::IslandStream::MeadowGrass);
    const auto acceptance=static_cast<std::uint64_t>(island::IslandStream::Acceptance);
    const auto position=static_cast<std::uint64_t>(island::IslandStream::Position);
    std::set<std::uint64_t> ids;
    unsigned distinctStreams=0;
    for(int z=-8;z<8;++z)for(int x=-8;x<8;++x) {
        const auto id=island::candidateId(low,layer,x,z,0);
        require(id==island::candidateId(high,layer,x,z,0),"density changed candidate identity");
        require(ids.insert(id).second,"distinct candidate cells produced duplicate IDs");
        const double rank=island::randomUnit(id,acceptance);
        require(rank>=0 && rank<1 && std::isfinite(rank),"candidate rank outside [0,1)");
        require(rank==island::randomUnit(island::candidateId(high,layer,x,z,0),acceptance),
                "density changed candidate acceptance rank");
        if(rank!=island::randomUnit(id,position))++distinctStreams;
    }
    require(distinctStreams>250,"position and acceptance streams should produce independent candidate ranks");
    const auto id=island::candidateId(low,layer,-1,3,0);
    require(id!=island::candidateId(low,layer,-1,3,1),"candidate ordinal should distinguish identity");
    require(id!=island::candidateId(low,static_cast<std::uint64_t>(island::IslandStream::Trees),-1,3,0),"layer should distinguish identity");
    auto other=low;other.seed++;
    require(id!=island::candidateId(other,layer,-1,3,0),"seed should distinguish identity");
    other=low;other.generatorVersion++;
    require(id!=island::candidateId(other,layer,-1,3,0),"generator version should distinguish identity");
}

void viewConeContracts() {
    const glm::vec3 eye{1,2,3},target{1,2,-47};
    constexpr float fov=1.08f;
    const auto cone=island::makeIslandViewCone(eye,target,fov,1920,1080);
    require(cone.enabled,"ordinary view must produce a culling cone");
    require(island::islandViewConeMayContain(cone,glm::vec3(1,2,-10),1),"front object was culled");
    require(!island::islandViewConeMayContain(cone,glm::vec3(1,2,100),1),"object behind the camera was not culled");
    require(island::islandViewConeMayContain(cone,glm::vec3(1,2,100),200),"large wind bound was culled");
    require(!island::makeIslandViewCone(eye,eye+glm::vec3(0,0,-1),fov,1920,1080).enabled,
            "short target must disable culling over the reuse envelope");
    require(island::islandPlantWindBound(2,3,-4,10)==island::islandPlantWindBound(2,3,4,10),
            "negative instance scale must preserve the same conservative bound");
    require(std::isinf(island::islandPlantWindBound(2,3,std::numeric_limits<double>::quiet_NaN(),10)),
            "invalid scale must disable culling");
    require(island::islandViewSelectionReusable(eye+glm::vec3(.99f,0,0),target+glm::vec3(0,.19f,0),fov,1920,1080,
            eye,target,fov,1920,1080),"selection should be reusable inside its pose envelope");
    require(!island::islandViewSelectionReusable(eye+glm::vec3(1.f,0,0),target,fov,1920,1080,
            eye,target,fov,1920,1080),"selection must expire at the eye movement limit");
    require(!island::islandViewSelectionReusable(eye,target,fov,960,540,eye,target,fov,1920,1080),
            "same-aspect resize must expire jitter-qualified selection");
    const glm::vec3 land{10,5,-5},mainEye{0,5,0},mainTarget{0,5,-20};
    const auto mainError=island::islandTerrainProjectedError(land,1,.1,mainEye,mainTarget,fov,1080,.1);
    const auto reflectionError=island::islandTerrainProjectedError(land,1,.1,
        glm::vec3(0,-5,0),glm::vec3(0,-5,-20),fov,1080,.1);
    require(std::isfinite(mainError) && reflectionError>mainError,
            "reflected terrain may need a stricter projected-error bound than the main view");
    require(std::isinf(island::islandTerrainProjectedError(mainEye,1,.1,mainEye,mainTarget,fov,1080,.1)),
            "near-plane overlap must retain the fine terrain");

    // Independent geometric witnesses: every generated point lies inside a
    // moved camera's rectangular frustum. Place a bounding sphere around it;
    // none may be rejected by the older selection's conservative cone.
    std::mt19937 random(0x1a51u);
    std::uniform_real_distribution<float> unit(-1.f,1.f),positive(0.f,1.f);
    for(unsigned i=0;i<20000;++i) {
        auto randomOffset=[&](float limit) {
            glm::vec3 v(unit(random),unit(random),unit(random));
            const float n=glm::length(v);
            return n>1.e-6f ? v/n*(limit*positive(random)) : glm::vec3(0);
        };
        const auto movedEye=eye+randomOffset(.999f),movedTarget=target+randomOffset(.199f);
        const auto forward=glm::normalize(movedTarget-movedEye);
        const auto right=glm::normalize(glm::cross(forward,glm::vec3(0,1,0)));
        const auto up=glm::normalize(glm::cross(right,forward));
        const float tangent=std::tan(fov*.5f),depth=.1f+positive(random)*800.f;
        const auto visible=movedEye+depth*(forward+right*(unit(random)*tangent*(1920.f/1080.f))+
                                           up*(unit(random)*tangent));
        const float radius=positive(random)*8.f;
        const auto center=visible+randomOffset(radius);
        require(island::islandViewConeMayContain(cone,center,radius),"visible sphere rejected during selection reuse");
    }
}

void componentContracts() {
    island::IslandWorldRecipe recipe;
    recipe.material.generatorVersion=3; // frozen legacy identity witness
    const auto base=island::fingerprintRecipe(recipe);
    // Schema 3 / generator 8 used exactly this FNV digest root and material
    // JSON. Disabled schema-4 features must preserve these cache identities.
    const auto digest=[](std::uint64_t h,const json& value) {
        for(unsigned char c:value.dump()) h=(h^c)*UINT64_C(1099511628211);
        return h;
    };
    const json j=recipe;
    auto legacyMaterial=j.at("material");legacyMaterial.erase("lakeGravelCoverage");
    legacyMaterial.erase("generatorVersion");
    const auto legacyRoot=island::stableHash(recipe.seed,8,3);
    require(base.terrain==digest(legacyRoot,j.at("terrain")) && base.materials==digest(legacyRoot,legacyMaterial),
            "disabled schema4 options must retain schema3 terrain/material fingerprints");
    require(!island::compareComponents(base,island::fingerprintRecipe(recipe)).any(),"unchanged recipe invalidated components");
    auto revision=recipe;revision.material.generatorVersion=4;
    require(island::validateRecipe(revision).empty(),"v4 material revision must be supported");
    const auto revisionChanges=island::compareComponents(base,island::fingerprintRecipe(revision));
    require(revisionChanges.materials && !revisionChanges.terrain && !revisionChanges.waterDomain &&
            !revisionChanges.rocks && !revisionChanges.trees && !revisionChanges.habitat &&
            !revisionChanges.shrubs && !revisionChanges.meadowGrass && !revisionChanges.bankGrass &&
            !revisionChanges.flowers && !revisionChanges.archetypes && !revisionChanges.emergentGrass,
            "material revision must affect only material fingerprint");
    auto edit=recipe;edit.population.meadowGrassDensity=.2;
    auto c=island::compareComponents(base,island::fingerprintRecipe(edit));
    require(c.meadowGrass && !c.terrain && !c.waterDomain && !c.rocks && !c.trees && !c.habitat &&
            !c.bankGrass && !c.shrubs && !c.flowers && !c.archetypes && !c.materials,
            "meadow density must only invalidate meadow population");
    edit=recipe;edit.population.bankGrassDensity=.2;
    c=island::compareComponents(base,island::fingerprintRecipe(edit));
    require(c.bankGrass && !c.terrain && !c.waterDomain && !c.rocks && !c.trees && !c.habitat &&
            !c.meadowGrass && !c.shrubs && !c.flowers && !c.archetypes && !c.materials && !c.emergentGrass,
            "bank density must only invalidate bank population");
    edit=recipe;edit.population.bankGrassGeneratorVersion=1;
    c=island::compareComponents(base,island::fingerprintRecipe(edit));
    require(c.bankGrass && !c.emergentGrass && !c.terrain && !c.waterDomain && !c.materials && !c.trees,
            "bank placement version must only affect bank population");
    edit=recipe;edit.population.emergentGrassGeneratorVersion=1;
    c=island::compareComponents(base,island::fingerprintRecipe(edit));
    require(c.emergentGrass && !c.bankGrass && !c.terrain && !c.waterDomain && !c.materials && !c.trees,
            "emergent placement version must only affect emergent population");
    edit=recipe;edit.population.bankWidthMeters+=1;
    c=island::compareComponents(base,island::fingerprintRecipe(edit));
    require(c.trees && c.habitat && c.bankGrass && c.meadowGrass && c.shrubs && c.flowers &&
            !c.terrain && !c.waterDomain && !c.rocks && !c.materials,
            "bank width changes tree suitability and downstream habitat, but not terrain or water identity");
    edit=recipe;edit.material.rockHue=.7;
    c=island::compareComponents(base,island::fingerprintRecipe(edit));
    require(c.materials && !c.terrain && !c.waterDomain && !c.rocks && !c.trees && !c.habitat &&
            !c.bankGrass && !c.meadowGrass && !c.shrubs && !c.flowers && !c.archetypes,
            "material hue must only invalidate materials");
    edit=recipe;edit.population.rockDensity=.6;
    c=island::compareComponents(base,island::fingerprintRecipe(edit));
    require(c.rocks && c.habitat && !c.waterDomain && !c.terrain,"uncoupled rock edit changed wrong domain");
    auto coupled=recipe;coupled.population.rocksAffectWater=true;
    auto coupledEdit=coupled;coupledEdit.population.rockDensity=.6;
    c=island::compareComponents(island::fingerprintRecipe(coupled),island::fingerprintRecipe(coupledEdit));
    require(c.rocks && c.waterDomain,"coupled rock edit must invalidate water domain");
    for (int field=0;field<2;++field) {
        edit=recipe;
        if (field==0) edit.population.patchiness=.2;
        else edit.population.patchScaleMeters+=1;
        c=island::compareComponents(base,island::fingerprintRecipe(edit));
        require(c.rocks && c.trees && c.habitat && c.bankGrass && c.meadowGrass && c.shrubs && c.flowers &&
                c.emergentGrass && !c.terrain && !c.waterDomain && !c.materials,
                "patch field must invalidate dependent populations while preserving uncoupled water");
        coupledEdit=coupled;
        if (field==0) coupledEdit.population.patchiness=.2;
        else coupledEdit.population.patchScaleMeters+=1;
        c=island::compareComponents(island::fingerprintRecipe(coupled),island::fingerprintRecipe(coupledEdit));
        require(c.waterDomain && c.rocks && c.trees && c.habitat && !c.terrain && !c.materials,
                "patch field must reset water when rocks are coupled");
    }
    edit=recipe;edit.terrain.lakeLevelMeters+=.25;
    c=island::compareComponents(base,island::fingerprintRecipe(edit));
    require(c.terrain && c.waterDomain && c.habitat,"terrain edit must invalidate dependent world components");
    edit=recipe;edit.terrain.coveDepthFraction=.03;
    c=island::compareComponents(base,island::fingerprintRecipe(edit));
    require(c.terrain && c.waterDomain && c.rocks && c.trees && c.habitat && c.shrubs && c.meadowGrass &&
            c.bankGrass && c.flowers && !c.materials && !c.archetypes,"cove edit must invalidate terrain dependents");
    edit=recipe;edit.terrain.lakeDirectionRadians=1;
    c=island::compareComponents(base,island::fingerprintRecipe(edit));
    require(c.terrain && c.waterDomain && c.habitat && !c.materials,"lake shape must invalidate terrain dependents");
    edit=recipe;edit.population.aquaticRockDensity=.2;
    c=island::compareComponents(base,island::fingerprintRecipe(edit));
    require(c.rocks && c.habitat && !c.terrain && !c.waterDomain && !c.materials,
            "uncoupled aquatic rocks must only invalidate rock-dependent populations");
    edit=recipe;edit.population.rocksAffectWater=true;
    auto aquatic=edit;aquatic.population.aquaticRockDensity=.2;
    c=island::compareComponents(island::fingerprintRecipe(edit),island::fingerprintRecipe(aquatic));
    require(c.rocks && c.waterDomain && !c.terrain,"coupled aquatic rocks must reset water without changing terrain");
    edit=recipe;edit.material.lakeGravelCoverage=.2;
    c=island::compareComponents(base,island::fingerprintRecipe(edit));
    require(c.materials && !c.terrain && !c.waterDomain && !c.rocks && !c.habitat,
            "rough lake substrate must preserve canonical terrain and water fingerprints");
    edit=recipe;edit.population.emergentGrassDensity=.2;
    c=island::compareComponents(base,island::fingerprintRecipe(edit));
    require(c.emergentGrass && !c.terrain && !c.waterDomain && !c.rocks && !c.trees && !c.habitat &&
            !c.bankGrass && !c.meadowGrass && !c.shrubs && !c.flowers && !c.archetypes && !c.materials,
            "emergent density must only invalidate its population");
    edit=recipe;edit.population.meadowSpacingMeters=.9;
    c=island::compareComponents(base,island::fingerprintRecipe(edit));
    require(c.meadowGrass && !c.emergentGrass && !c.bankGrass && !c.trees && !c.terrain && !c.waterDomain,
            "meadow spacing must not reseed other populations");

    const json before=recipe;
    const auto medium=island::presentationPolicy(island::IslandPresentationTier::Medium);
    const auto high=island::presentationPolicy(island::IslandPresentationTier::High);
    require(medium.tier!=high.tier && medium.protectShoreContact && high.protectShoreContact,
            "presentation tiers must retain shoreline protection");
    require(json(recipe)==before && !island::compareComponents(base,island::fingerprintRecipe(recipe)).any(),
            "presentation policy changed canonical world values");
}

void casterEnvelopeContracts() {
    // A caster outside the ordinary grass radius may still enter the frozen
    // directional cascade volume; a wind-expanded sphere must be retained.
    const auto cascade=island::islandCasterEnvelope({100,0,0},10,4);
    require(cascade.bounded && island::islandCasterMayIntersect(cascade,{115,0,0},2),
            "outside-camera caster intersecting cascade must be retained");
    require(!island::islandCasterMayIntersect(cascade,{120,0,0},1),
            "disjoint caster unnecessarily intersects finite envelope");
    const auto wind=island::islandPlantWindBound(1,2,1,10);
    require(island::islandCasterMayIntersect(cascade,{118,0,0},wind),
            "wind-expanded caster must be retained");
    const auto within=island::islandCasterEnvelope({102,0,0},11);
    const auto escaped=island::islandCasterEnvelope({103,0,0},12);
    require(island::islandCasterEnvelopeCovers(cascade,within) &&
            !island::islandCasterEnvelopeCovers(cascade,escaped),
            "retained selection must be invalidated when cascade coverage escapes");
    const island::IslandCasterEnvelope unknown;
    require(island::islandCasterMayIntersect(unknown,{10000,0,0},1) &&
            island::islandCasterMayIntersect(cascade,{10000,0,0},std::numeric_limits<double>::infinity()) &&
            !island::islandCasterEnvelopeCovers(cascade,unknown) &&
            island::islandCasterEnvelopeCovers(unknown,cascade),
            "unknown coverage or bounds must fail open");
}
}

int main() {
    try { recipeContracts();candidateContracts();viewConeContracts();componentContracts();casterEnvelopeContracts(); }
    catch(const std::exception& e) { std::cerr<<"Island01 value contract failure: "<<e.what()<<'\n';return 1; }
    std::cout<<"Island01 value contracts passed\n";
}
