#pragma once

#include <cmath>
#include <cstdint>
#include <functional>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include "mgfx/procedural2B/worlds/WorldAestheticScorer.h"

namespace mgfx::procedural2B::worlds {

template <typename Candidate>
struct SeedTournamentResult {
    std::uint64_t seed;
    Candidate candidate;
    WorldAestheticScore score;
};

// One selection algorithm for a single world or a complete domain composition.
// Callers own candidate generation and seed policy. Equal scores keep the first
// seed in the supplied order; a generator/scorer failure propagates to the caller.
// Only the winner and one challenger are retained, and the winner is never rebuilt.
template <typename Generate, typename Score>
[[nodiscard]] auto selectBestCandidate(
    std::span<const std::uint64_t> seeds, Generate&& generate, Score&& score) {
    using Candidate = std::decay_t<std::invoke_result_t<Generate&, std::uint64_t>>;
    if (seeds.empty()) throw std::invalid_argument("seed tournament requires a candidate");

    const auto evaluate = [&](std::uint64_t seed) {
        Candidate candidate = std::invoke(generate, seed);
        auto fitness = std::invoke(score, std::as_const(candidate));
        if (!fitness.valid || !std::isfinite(fitness.overallScore) ||
            fitness.overallScore < 0.0f || fitness.overallScore > 1.0f) {
            throw std::runtime_error("seed tournament received invalid fitness: " + fitness.summary);
        }
        return SeedTournamentResult<Candidate>{seed, std::move(candidate), std::move(fitness)};
    };

    auto best = evaluate(seeds.front());
    for (const auto seed : seeds.subspan(1)) {
        auto next = evaluate(seed);
        if (next.score.overallScore > best.score.overallScore) best = std::move(next);
    }
    return best;
}

} // namespace mgfx::procedural2B::worlds
