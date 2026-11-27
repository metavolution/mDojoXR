#include <iostream>
#include <string>
#include <string_view>

#include "render/Proc2BGenerationIdentity.h"

namespace {
int checks = 0, failures = 0;
void require(bool value, const char* label) {
    ++checks;
    if (!value) { ++failures; std::cerr << "FAIL: " << label << '\n'; }
}

mdojo::SceneAdoptionFacts fixture(std::string request, std::string effective,
                                 std::string room, std::string tier) {
    mdojo::SceneAdoptionFacts adoption;
    adoption.requestedRoom = adoption.effectiveRoom = std::move(room);
    adoption.roomAdopted = true;
    adoption.requestedProceduralUri = request;
    adoption.room03b2.emplace();
    adoption.room03b2->requestedUri = std::move(request);
    adoption.room03b2->uri = std::move(effective);
    adoption.room03b2->tierName = std::move(tier);
    return adoption;
}
} // namespace

int main() {
    using mdojo::proc2BGenerationIdentityMatches;
    const std::string request = "procedural2B://room05b?version=1&seed=42&density=1";
    const auto high = request + "&tier=high";
    const auto low = request + "&tier=low";
    auto baseline = fixture(request, high, "room05b", "high");
    require(proc2BGenerationIdentityMatches(request, request, baseline), "Bridge baseline admits");
    auto lowFacts = fixture(request, low, "room05b", "low");
    require(proc2BGenerationIdentityMatches(request, request, lowFacts),
            "omitted request tier permits a quality-resolved tier change");
    require(!proc2BGenerationIdentityMatches(request, high, baseline),
            "quality replacement cannot add an explicit tier to the request");
    require(!proc2BGenerationIdentityMatches(request, request + "&seed=43", baseline),
            "quality replacement cannot change candidate config");
    for (const auto& uri : {std::string("procedural2B://room05b?version=1&seed=43&density=1&tier=high"),
                            std::string("procedural2B://room05b?version=1&seed=42&density=0.5&tier=high"),
                            std::string("procedural2B://room05c?version=1&seed=42&density=1&tier=high"),
                            request}) {
        auto changed = baseline;
        changed.room03b2->uri = uri;
        require(!proc2BGenerationIdentityMatches(request, request, changed),
                "changed effective seed, density, host or omitted tier rejects");
    }
    for (int mutation = 0; mutation < 8; ++mutation) {
        auto changed = baseline;
        switch (mutation) {
        case 0: changed.roomAdopted = false; break;
        case 1: changed.requestedRoom = "room05c"; break;
        case 2: changed.effectiveRoom = "room05c"; break;
        case 3: changed.requestedProceduralUri = high; break;
        case 4: changed.room03b2->requestedUri = high; break;
        case 5: changed.room03b2->tierName = "med"; break;
        case 6: changed.requestedProceduralUri.reset(); break;
        case 7: changed.room03b2.reset(); break;
        }
        require(!proc2BGenerationIdentityMatches(request, request, changed),
                "incomplete, substituted or inconsistent adoption rejects");
    }
    auto explicitFacts = fixture(high, high, "room05b", "high");
    require(proc2BGenerationIdentityMatches(high, high, explicitFacts), "explicit tier admits when unchanged");
    explicitFacts.room03b2->uri = low;
    explicitFacts.room03b2->tierName = "low";
    require(!proc2BGenerationIdentityMatches(high, high, explicitFacts), "explicit tier cannot change");
    const std::string sanctuary = "procedural2B://room05c?version=1&seed=42&density=1&tier=med";
    require(proc2BGenerationIdentityMatches(sanctuary, sanctuary,
                fixture(sanctuary, sanctuary, "room05c", "med")),
            "existing Flow Sanctuary descriptor admits");
    const auto* oldDescriptor = mdojo::findProc2BModernRoomById("room03b2");
    const auto old = oldDescriptor->resolveCanonicalUri("procedural2B://room03b2?tier=high");
    require(proc2BGenerationIdentityMatches(old, old, fixture(old, old, "room03b2", "high")),
            "existing Room03b2 descriptor admits");
    const std::string malformed = "procedural2B://room05b?seed=nope";
    require(!proc2BGenerationIdentityMatches(malformed, malformed, baseline),
            "malformed same-host candidate rejects");
    std::cout << "Proc2B generation identity: " << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
