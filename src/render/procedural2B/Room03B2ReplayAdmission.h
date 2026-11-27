#pragma once

#include <cstddef>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "mgfx/procedural2B/core/GenerationPolicy.h"

namespace mdojo::procedural2B {

// Counts are the adopted handle's cold replay upper bound, before view culling.
// Update in the same order as the presenter so failure retains the same state.
inline void admitRoom03B2ReplayIncrement(
    const mgfx::procedural2B::GenerationPolicy& policy,
    std::size_t& replayItems, std::size_t& livingGroups,
    std::size_t replayIncrement, bool incrementLiving,
    std::string_view domain, std::string_view bucket,
    std::optional<std::size_t> livingIndex = std::nullopt) {
    const auto addCount = [](std::size_t& total, std::size_t value) {
        if (value > std::numeric_limits<std::size_t>::max() - total)
            throw std::overflow_error("Room03B2 replay item count overflow");
        total += value;
    };
    const std::size_t previous = replayItems;
    addCount(replayItems, replayIncrement);
    if (incrementLiving) addCount(livingGroups, 1);
    try {
        mgfx::procedural2B::admitGenerationReplay(policy, replayItems, livingGroups);
    } catch (const mgfx::procedural2B::GenerationAdmissionError& error) {
        std::string context = std::string(error.what()) +
            " [domain=" + std::string(domain) + " bucket=" + std::string(bucket);
        if (livingIndex) context += " livingIndex=" + std::to_string(*livingIndex);
        context += " replayPrevious=" + std::to_string(previous) +
            " replayIncrement=" + std::to_string(replayIncrement) +
            " replaySubtotal=" + std::to_string(replayItems) +
            " replayLimit=" + std::to_string(policy.maxReplayItems) +
            " livingGroups=" + std::to_string(livingGroups) +
            " livingLimit=" + std::to_string(policy.maxLivingGroups) + "]";
        throw mgfx::procedural2B::GenerationAdmissionError(error.reason, context);
    }
}

} // namespace mdojo::procedural2B
