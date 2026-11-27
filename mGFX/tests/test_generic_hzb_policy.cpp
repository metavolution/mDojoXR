// Device-free checks of the production frame classifier's generic HZB policy.
#include "mgfx/FrameDrawIndex.h"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
using namespace mgfx;
using Index = FrameDrawIndex;
using Item = Drawable::Item;
using Policy = Index::GenericHzbPolicy;

void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

Item candidate(std::uint32_t indices = 10, std::uint32_t instances = 1) {
    Item item;
    item.bounds.radius = 1.0f;
    item.indexCount = indices;
    item.instanceCount = instances;
    return item;
}

void rebuild(Index& index, std::vector<Item>& items, std::uint32_t capacity, Policy policy) {
    index.rebuild(items, capacity, std::nullopt, false, false, policy);
}

std::size_t opaqueCount(const Index& index, OpaqueDrawPhase phase) {
    std::size_t count = 0;
    for (auto bucket : Index::opaqueBucketOrder()) count += index.opaqueIndices(phase, bucket).size();
    return count;
}

void basicAndThresholds() {
    Index index(16, 16);
    std::vector<Item> items{candidate(), candidate()};
    // An ordinary default rebuild remains eager.
    index.rebuild(items, 16);
    auto admission = index.cullingAdmission();
    require(admission.candidateDraws == 2 && admission.candidateIndices == 20 &&
            admission.admittedIndirectDraws == 2 && admission.policyBypassDraws == 0 &&
            admission.directFallbackDraws == 0 && opaqueCount(index, OpaqueDrawPhase::Late) == 2,
            "default eager policy changed");

    const Policy adaptive{true, 3, 100};
    rebuild(index, items, 16, adaptive);
    admission = index.cullingAdmission();
    require(admission.candidateDraws == 2 && admission.candidateIndices == 20 &&
            admission.policyBypassDraws == 2 && admission.admittedIndirectDraws == 0 &&
            admission.directFallbackDraws == 0 && !admission.overflowed(), "small frame not bypassed");
    require(opaqueCount(index, OpaqueDrawPhase::Early) == 2 &&
            opaqueCount(index, OpaqueDrawPhase::Late) == 0 && index.genericCullingIndices().empty(),
            "bypass must retain each early draw exactly once, with no late draw");
    for (const auto& item : items)
        require(item.cullingEligible && item.cullingIndex == Item::kNoCullingIndex,
                "bypass changed eligibility or assigned a culling slot");

    items.push_back(candidate());
    rebuild(index, items, 16, adaptive);
    require(index.cullingAdmission().admittedIndirectDraws == 3 &&
            index.cullingAdmission().policyBypassDraws == 0, "draw threshold equality must admit");
    items.resize(1);
    items[0] = candidate(25, 4);
    rebuild(index, items, 16, adaptive);
    admission = index.cullingAdmission();
    require(admission.candidateIndices == 100 && admission.admittedIndirectDraws == 1 &&
            admission.policyBypassDraws == 0, "weighted index threshold equality must admit");
    items[0].indexCount = 24;
    rebuild(index, items, 16, adaptive);
    require(index.cullingAdmission().candidateIndices == 96 &&
            index.cullingAdmission().policyBypassDraws == 1, "below both thresholds must bypass");
    rebuild(index, items, 16, Policy{false, 3, 100});
    require(index.cullingAdmission().admittedIndirectDraws == 1 &&
            index.cullingAdmission().policyBypassDraws == 0, "disabled adaptive policy must remain eager");

    rebuild(index, items, 0, Policy{true, 1, 100});
    admission = index.cullingAdmission();
    require(admission.candidateDraws == 1 && admission.directFallbackDraws == 1 &&
            admission.policyBypassDraws == 0 && admission.overflowed() &&
            opaqueCount(index, OpaqueDrawPhase::Early) == 1 &&
            opaqueCount(index, OpaqueDrawPhase::Late) == 0, "capacity fallback accounting changed");
    rebuild(index, items, 0, adaptive);
    admission = index.cullingAdmission();
    require(admission.policyBypassDraws == 1 && admission.directFallbackDraws == 0 &&
            !admission.overflowed(), "policy bypass must not be capacity overflow");
    items.clear();
    rebuild(index, items, 16, adaptive);
    admission = index.cullingAdmission();
    require(admission.candidateDraws == 0 && admission.candidateIndices == 0 &&
            admission.policyBypassDraws == 0 && admission.directFallbackDraws == 0 &&
            admission.admittedIndirectDraws == 0 && opaqueCount(index, OpaqueDrawPhase::Early) == 0,
            "rebuild failed to reset admission and buckets");
}

void exclusionsAndSaturation() {
    Index index(32, 32);
    std::vector<Item> items(10, candidate());
    items[1].viewMask = kDrawViewShadow;
    items[2].viewMask = 0;
    items[3].translucent = true;
    items[4].externalInstanceStream = true;
    items[5].externalVertexStream = true;
    items[6].isIndirect = true;
    items[7].hasSkinning = true;
    items[8].bounds.radius = 0;
    items[9].cullingEligible = false;
    items.push_back(candidate());
    items.back().alphaTestedShadow = true; // Existing generic eligibility includes masked draws.
    std::vector<bool> eligible;
    for (const auto& item : items) eligible.push_back(item.cullingEligible);
    rebuild(index, items, 32, Policy{true, 3, 100});
    const auto admission = index.cullingAdmission();
    require(admission.candidateDraws == 2 && admission.candidateIndices == 20 &&
            admission.policyBypassDraws == 2, "non-main or non-generic draws entered candidate totals");
    require(opaqueCount(index, OpaqueDrawPhase::Early) == 8 &&
            opaqueCount(index, OpaqueDrawPhase::Late) == 0 &&
            index.translucentIndices().size() == 1 && index.hasShadowCasters(),
            "policy changed opaque, translucent, or shadow classification");
    for (std::size_t i = 0; i < items.size(); ++i)
        require(items[i].cullingEligible == eligible[i] && items[i].cullingIndex == Item::kNoCullingIndex,
                "policy changed authored eligibility or assigned an excluded slot");

    const auto max = std::numeric_limits<std::uint32_t>::max();
    items.assign(2, candidate(max, max));
    rebuild(index, items, 32, Policy{true, 3, std::numeric_limits<std::uint64_t>::max()});
    require(index.cullingAdmission().candidateIndices == std::numeric_limits<std::uint64_t>::max() &&
            index.cullingAdmission().admittedIndirectDraws == 2,
            "weighted index sum must saturate and meet threshold");
}
}

int main() {
    try {
        basicAndThresholds();
        exclusionsAndSaturation();
        std::cout << "PASS: generic HZB classifier policy\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
