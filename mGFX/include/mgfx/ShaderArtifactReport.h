#pragma once

// Cold delivery coverage, separate from render scheduling. A shader-free owner
// is present but needs no modules; Absent means no owner was constructed.
// An unreported owner is an explicit coverage gap.
// Neither a complete current-owner report nor its paths bound future lazy work.
#include "mgfx/CommittedShaderArtifacts.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace mgfx {

enum class ShaderArtifactState { Committed, ShaderFree, Absent, Unreported };

struct ShaderArtifactOwner {
    std::string name;
    ShaderArtifactState state = ShaderArtifactState::Unreported;
    CommittedShaderArtifacts artifacts;
};

struct ShaderArtifactReport {
    std::vector<ShaderArtifactOwner> owners;

    void add(std::string_view name, CommittedShaderArtifacts artifacts = {}) {
        if ((artifacts.pipelineCount == 0) != artifacts.paths.empty())
            throw std::logic_error("inconsistent shader artifact owner: " + std::string(name));
        const auto state = artifacts.pipelineCount != 0
            ? ShaderArtifactState::Committed : ShaderArtifactState::ShaderFree;
        owners.push_back({std::string(name), state, std::move(artifacts)});
    }

    // Until an active owner implements its own committed report, it must not
    // disappear from delivery simply because the caller cannot enumerate it.
    void addUnreported(std::string_view name) {
        owners.push_back({std::string(name), ShaderArtifactState::Unreported, {}});
    }

    void addAbsent(std::string_view name) {
        owners.push_back({std::string(name), ShaderArtifactState::Absent, {}});
    }

    void append(ShaderArtifactReport other) {
        for (auto& owner : other.owners) owners.push_back(std::move(owner));
    }

    [[nodiscard]] bool complete() const noexcept {
        return std::all_of(owners.begin(), owners.end(), [](const auto& owner) {
            return owner.state != ShaderArtifactState::Unreported;
        });
    }

    // Pipeline slots are summed, even when their modules are shared. Paths are
    // requirements only: byte identity, source freshness and registration are
    // separate obligations. Refuse a partial union rather than silently prune.
    [[nodiscard]] CommittedShaderArtifacts requirements() const {
        CommittedShaderArtifacts result;
        for (const auto& owner : owners) {
            if (owner.state == ShaderArtifactState::Unreported)
                throw std::logic_error("unreported shader artifact owner: " + owner.name);
            if (owner.artifacts.pipelineCount >
                std::numeric_limits<std::uint32_t>::max() - result.pipelineCount)
                throw std::overflow_error("shader artifact pipeline count overflow");
            result.pipelineCount += owner.artifacts.pipelineCount;
            result.paths.insert(result.paths.end(), owner.artifacts.paths.begin(), owner.artifacts.paths.end());
        }
        std::sort(result.paths.begin(), result.paths.end());
        result.paths.erase(std::unique(result.paths.begin(), result.paths.end()), result.paths.end());
        return result;
    }
};

} // namespace mgfx
