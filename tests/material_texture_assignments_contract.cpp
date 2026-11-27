// Actual cold serializers, exercised without native owners or GPU linkage.
#include <cstdio>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string_view>

#include "app/MaterialTextureAssignmentsJson.h"
#include "app/SceneWorkloadIdentityJson.h"

namespace {
using Facts = mgfx::scene::MaterialTextureAssignments;
using Key = mgfx::scene::TextureSamplingKey;
using Json = nlohmann::json;

void require(bool good, const char* message) {
    if (!good) throw std::runtime_error(message);
}

std::shared_ptr<Facts> fixture() {
    auto facts = std::make_shared<Facts>();
    facts->known = true;
    Key nearest{VK_FORMAT_R8G8B8A8_UNORM, 1, {}};
    Key linear = nearest;
    linear.sampler.minFilter = VK_FILTER_LINEAR;
    // The last slot aliases the first sampler contract but retains its logical
    // index. Neither worker order nor native allocation addresses are evidence.
    facts->textures = {nearest, linear, nearest};
    Facts::Material first;
    first.fill(-1);
    first[0] = 0;
    first[3] = 1; // Emissive is binding 4; occlusion is binding 5.
    auto second = first;
    second[0] = 2;
    facts->materials = {first, second};
    facts->textureSlots = facts->textures.size();
    facts->materialSlots = facts->materials.size();
    return facts;
}

Json sceneFixture() {
    auto room = fixture();
    auto deck = std::make_shared<Facts>();
    deck->known = true; // Successful empty adoption is distinct from unknown.
    auto adoption = mdojo::makeSceneAdoptionFacts("room01s", false, true, false, false, false);
    adoption.roomMaterialTextures = room;
    adoption.deckMaterialTextures = deck;
    adoption.roomTextureSampling = mgfx::scene::TextureSamplingFacts::begin();
    for (const auto& key : room->textures) {
        adoption.roomTextureSampling->observe(&key.sampler, key.format, key.mipLevels);
    }
    adoption.deckTextureSampling = mgfx::scene::TextureSamplingFacts::begin();
    return mdojo::sceneWorkloadIdentityJson(
        mdojo::adoptedSceneWorkloadIdentity(std::move(adoption), {}));
}

void orderedAssignments() {
    const auto facts = fixture();
    const Json original = mdojo::materialTextureAssignmentsJson(facts);
    require(original["state"] == "known" && original["textureSlots"] == 3 &&
                original["materialSlots"] == 2 && original["materials"][0][3] == 1 &&
                original["materials"][0][4] == -1 && original["materials"][1][0] == 2 &&
                original["textures"][0] == original["textures"][2],
            "ordered material bindings or logical texture aliases were lost");
    auto changed = std::make_shared<Facts>(*facts);
    std::swap(changed->materials[0][0], changed->materials[0][3]);
    const Json swapped = mdojo::materialTextureAssignmentsJson(changed);
    require(swapped != original && swapped["textures"] == original["textures"] &&
                mdojo::materialTextureAssignmentsJson(facts) == original,
            "assignment permutation must change evidence without mutating its source");
}

void unknownAndInvalid() {
    const auto absent = mdojo::materialTextureAssignmentsJson(nullptr);
    require(absent["state"] == "unknown" && absent["textures"].empty() &&
                absent["materials"].empty(), "absent facts acquired assignment proof");
    for (int mutation = 0; mutation < 10; ++mutation) {
        auto facts = fixture();
        switch (mutation) {
            case 0: facts->known = false; break;
            case 1: facts->textureSlots = Facts::kMaxTextures + 1; break;
            case 2: facts->materialSlots = Facts::kMaxMaterials + 1; break;
            case 3: facts->textures.pop_back(); break;
            case 4: facts->materials[0][0] = 3; break;
            case 5: facts->materials[0][0] = -2; break;
            case 6: facts->materials[0].back() = 0; break;
            case 7: facts->textures[0].mipLevels = 33; break;
            case 8: facts->textures[0].format = VK_FORMAT_UNDEFINED; break;
            case 9: facts->textures[0].sampler.maxLod =
                        std::numeric_limits<float>::quiet_NaN(); break;
        }
        const Json value = mdojo::materialTextureAssignmentsJson(facts);
        require(value["state"] == "unknown" && value["textures"].empty() &&
                    value["materials"].empty() && value["textureSlots"] == facts->textureSlots &&
                    value["materialSlots"] == facts->materialSlots,
                "invalid or incomplete facts published partial assignment proof");
    }
}

void capacityAndEmpty() {
    auto facts = fixture();
    facts->textures.resize(Facts::kMaxTextures, facts->textures[0]);
    facts->materials.resize(Facts::kMaxMaterials, facts->materials[0]);
    facts->textureSlots = Facts::kMaxTextures;
    facts->materialSlots = Facts::kMaxMaterials;
    require(mdojo::materialTextureAssignmentsJson(facts)["state"] == "known",
            "exact snapshot capacity must remain representable");
    facts = std::make_shared<Facts>();
    facts->known = true;
    const auto empty = mdojo::materialTextureAssignmentsJson(facts);
    require(empty["state"] == "known" && empty["textures"].empty() && empty["materials"].empty(),
            "known empty adoption was confused with unknown");
}

void sharedSceneSerialization() {
    const auto scene = sceneFixture();
    const auto& adoption = scene["adoption"];
    require(scene["room"] == "room01s" &&
                adoption["materialTextureAssignments"]["schema"] ==
                    "adopted-room-deck-material-textures-v1" &&
                adoption["materialTextureAssignments"]["room"]["state"] == "known" &&
                adoption["materialTextureAssignments"]["deck"]["state"] == "known" &&
                adoption["textureSampling"]["room"]["textureSlots"] == 3 &&
                adoption["textureSampling"]["room"]["entries"].size() == 2,
            "shared scene serializer lost assignment scope or histogram coverage");
    mdojo::SceneWorkloadIdentity legacy;
    legacy.room = "room01s";
    legacy.adoption = mdojo::makeSceneAdoptionFacts("room01s", false, true, false, false, false);
    require(!mdojo::sceneWorkloadIdentityJson(legacy)["adoption"].contains("materialTextureAssignments"),
            "historical absence must not acquire assignment evidence");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--emit-scene") {
            std::puts(sceneFixture().dump().c_str());
            return 0;
        }
        orderedAssignments();
        unknownAndInvalid();
        capacityAndEmpty();
        sharedSceneSerialization();
        std::puts("material_texture_assignments_contract: PASS (4 behavioral groups)");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "material_texture_assignments_contract: FAIL: %s\n", error.what());
        return 1;
    }
}
