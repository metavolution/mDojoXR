#pragma once

#include "mgfx/CommittedShaderArtifacts.h"
#include "mgfx/MeshShaderRecipe.h"
#include "mgfx/PostProcessShaderRecipe.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <string_view>

namespace mgfx::demo {

// Fixed application demand, including native slots whose modules are shared.
struct PostDuotoneShaderProfile {
    static constexpr std::string_view name = "post-duotone-v1";
    std::string_view implementation = "smoothstep";
    bool composedFxaa = false;
    bool implicitGBuffer = false;

    [[nodiscard]] RenderQuality quality() const {
#if defined(__ANDROID__)
        throw std::invalid_argument("post-duotone-v1 does not support Android");
#endif
        if (implementation != "smoothstep" && implementation != "linear" && implementation != "off")
            throw std::invalid_argument("post-duotone-v1 implementation must be smoothstep, linear, or off");
        auto result = RenderQuality::basic();
        result.presentationPath = PresentationPath::HdrComposite;
        result.textOverlayEnabled = false;
        result.antialiasingFXAA = composedFxaa;
        result.composedImageFXAA = composedFxaa;
        result.duotoneEnabled = implementation != "off";
        result.duotoneImplementation = implementation == "linear"
            ? DuotoneImplementation::LinearLuminance
            : DuotoneImplementation::ExperimentalSmoothstep;
        result.validateProductionPolicy();
        return result;
    }

    [[nodiscard]] CommittedShaderArtifacts artifacts() const {
        const auto selectedQuality = quality();
        CommittedShaderArtifacts result{};
        MeshOpaqueFamilySelection selection{};
        selection.writeNormalGBufferConstraint = false;
        selection.directOutput = false;
        selection.compactInstancePipelines = false;
        for (const auto& family : meshOpaqueShaderFamilies(implicitGBuffer)) {
            for (std::size_t key = 0; key < kMeshOpaqueVariantCount; ++key) {
                if (!admitsMeshOpaqueVariant(selection, key)) continue;
                const auto variant = meshOpaqueVariant(key);
                MeshShaderRecipe recipe{};
                recipe.writeNormalGBuffer = variant.writeNormalGBuffer;
                recipe.compact = variant.compact;
                recipe.coreMaterial = family.coreMaterial;
                recipe.implicit = family.implicit;
                const auto modules = meshShaderModules(recipe);
                ++result.pipelineCount;
                result.paths.push_back(modules.vertex);
                result.paths.push_back(modules.fragment);
            }
        }
        for (const auto& recipe : postProcessShaderRecipes(selectedQuality, false)) {
            ++result.pipelineCount;
            result.paths.emplace_back(recipe.vertexShaderPath);
            result.paths.emplace_back(recipe.fragmentShaderPath);
        }
        std::sort(result.paths.begin(), result.paths.end());
        result.paths.erase(std::unique(result.paths.begin(), result.paths.end()), result.paths.end());
        return result;
    }

    void requireMatches(const CommittedShaderArtifacts& actual) const {
        const auto expected = artifacts();
        auto actualPaths = actual.paths;
        std::sort(actualPaths.begin(), actualPaths.end());
        actualPaths.erase(std::unique(actualPaths.begin(), actualPaths.end()), actualPaths.end());
        std::string differences;
        if (expected.pipelineCount != actual.pipelineCount) {
            differences += " slots expected=" + std::to_string(expected.pipelineCount) +
                " actual=" + std::to_string(actual.pipelineCount) + ";";
        }
        for (const auto& path : expected.paths) {
            if (!std::binary_search(actualPaths.begin(), actualPaths.end(), path))
                differences += " missing=" + path + ";";
        }
        for (const auto& path : actualPaths) {
            if (!std::binary_search(expected.paths.begin(), expected.paths.end(), path))
                differences += " unexpected=" + path + ";";
        }
        if (!differences.empty())
            throw std::runtime_error("post-duotone-v1 shader requirements differ:" + differences);
    }
};

} // namespace mgfx::demo
