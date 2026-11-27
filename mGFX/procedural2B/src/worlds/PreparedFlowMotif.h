#pragma once

// Fixed, independently owned flow source shared by scene consumers. The source
// work/working-byte ceilings do not admit the consumer's combined live payload,
// texture bake, geometry, allocator overhead, or scene resources.
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "mgfx/procedural2B/core/CompilerAdmissionPolicy.h"
#include "mgfx/procedural2B/core/Proc2BTypes.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/patterns/FlowLines.h"

namespace mgfx::procedural2B::worlds {

inline constexpr std::size_t kPreparedFlowMaxPaths = 9u;
inline constexpr std::size_t kPreparedFlowMaxSamples = 441u;
inline constexpr std::size_t kPreparedFlowMaxEdges = 432u;
inline constexpr std::uint64_t kPreparedFlowMaxWorkUnits = 16'000'000u;
inline constexpr std::uint64_t kPreparedFlowWorkingBytes = 12ull * 1024ull * 1024ull;

struct PreparedFlowMotif {
    std::vector<math2B::SampledPath2D> paths;
    patterns::PatternGenerationStats stats;
    math2B::PatternDomain2D domain;
    std::string semanticSha256;
    std::size_t nodeCount = 0u;
    std::size_t edgeCount = 0u;
    std::string provenance;
};

namespace prepared_flow_detail {
// Versioned, deliberately small comparison recipe. The digest includes the
// ordered path contents, not the addresses or padding of the owning vectors.
inline std::string flowMotifDigest(const patterns::FlowLines& flow, std::uint64_t seed) {
    Sha256Hasher hash;
    const std::string_view version = "flow-realizations-metric-v1";
    hash.update(reinterpret_cast<const std::uint8_t*>(version.data()), version.size());
    const auto integer = [&](std::uint64_t value) {
        std::array<std::uint8_t, 8> bytes{};
        for (std::size_t i = 0; i < bytes.size(); ++i)
            bytes[i] = static_cast<std::uint8_t>(value >> (8u * i));
        hash.update(bytes.data(), bytes.size());
    };
    const auto scalar = [&](float value) {
        if (value == 0.0f) value = 0.0f;
        integer(std::bit_cast<std::uint32_t>(value));
    };
    integer(patterns::kFlowLinesAlgorithmVersion);
    integer(seed);
    integer(flow.paths.size());
    for (const auto& path : flow.paths) {
        integer(path.id); integer(path.closed ? 1u : 0u); integer(path.samples.size());
        scalar(path.domain.min.x); scalar(path.domain.min.y);
        scalar(path.domain.max.x); scalar(path.domain.max.y);
        for (const auto& sample : path.samples) {
            scalar(sample.position.x); scalar(sample.position.y);
            scalar(sample.halfWidth); scalar(sample.arcLength);
        }
    }
    return hash.finalizeHex();
}

} // namespace prepared_flow_detail

// masterSeed is the world seed; the recipe derives its existing child stream.
[[nodiscard]] inline PreparedFlowMotif prepareFlowMotif(std::uint64_t masterSeed) {
    patterns::PatternGenerationLimits limits{};
    limits.maxPathSamples = kPreparedFlowMaxSamples;
    limits.maxWorkUnits = kPreparedFlowMaxWorkUnits;
    limits.maxWorkingBytes = kPreparedFlowWorkingBytes;
    patterns::FlowLinesParams params{};
    params.domain.min = {-1.0f, -1.0f};
    params.domain.max = {1.0f, 1.0f};
    params.seedColumns = params.seedRows = 3u;
    params.maxStepsPerLine = 48u;
    params.halfWidth = 0.014f;
    params.endpointWidthFraction = 0.4f;
    const auto seed = SeedTree(masterSeed).child("pattern-study-flow-realizations-v1");
    auto prepared = patterns::generateFlowLines(params, seed, limits);
    if (!prepared) {
        AdmissionFailure reason = AdmissionFailure::InvalidInput;
        switch (prepared.error().reason) {
        case patterns::PatternGenerationFailure::InvalidInput: break;
        case patterns::PatternGenerationFailure::OutputLimit: reason = AdmissionFailure::GeometryBudget; break;
        case patterns::PatternGenerationFailure::WorkLimit:
        case patterns::PatternGenerationFailure::ScratchLimit: reason = AdmissionFailure::ScratchBudget; break;
        }
        throw GenerationAdmissionError(reason, "flow-realizations study: " + prepared.error().message);
    }
    if (prepared->paths.empty())
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "flow study produced no paths");

    // The graph bridge emits one node per sample and one edge per consecutive
    // pair in path order. Validate that neither geometry consumer will silently
    // discard short segments, and record that deterministic provenance mapping.
    std::size_t nodes = 0u, edges = 0u;
    std::string provenance;
    for (const auto& path : prepared->paths) {
        if (path.closed || path.samples.size() < 2u)
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "flow study requires open paths");
        for (std::size_t i = 0; i < path.samples.size(); ++i) {
            const auto& sample = path.samples[i];
            if (!std::isfinite(sample.position.x) || !std::isfinite(sample.position.y) ||
                !std::isfinite(sample.halfWidth) || sample.halfWidth < 0.001f ||
                !std::isfinite(sample.arcLength) || sample.arcLength < 0.0f ||
                (i && glm::length(sample.position - path.samples[i - 1u].position) < 0.0001f))
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid or degenerate flow sample");
        }
        if (!provenance.empty()) provenance += ";";
        provenance += std::to_string(path.id) + ":" + std::to_string(nodes) + "+" +
            std::to_string(path.samples.size()) + "," + std::to_string(edges) + "+" +
            std::to_string(path.samples.size() - 1u);
        nodes += path.samples.size();
        edges += path.samples.size() - 1u;
    }
    if (nodes > kPreparedFlowMaxSamples || edges > kPreparedFlowMaxEdges || prepared->paths.size() > kPreparedFlowMaxPaths)
        throw GenerationAdmissionError(AdmissionFailure::GeometryBudget, "flow study topology exceeds reservation");
    PreparedFlowMotif result{};
    result.semanticSha256 = prepared_flow_detail::flowMotifDigest(*prepared, seed.key());
    result.paths = std::move(prepared->paths);
    result.stats = prepared->stats;
    result.domain = params.domain;
    result.nodeCount = nodes;
    result.edgeCount = edges;
    result.provenance = std::move(provenance);
    return result;
}

} // namespace mgfx::procedural2B::worlds
