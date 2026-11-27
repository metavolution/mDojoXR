#pragma once

// Normalize the validator's observations for source staging. These inputs are
// deliberately distinct from the compiler's preprocessed dependency closure.
#include "mgfx/pbr/RenderSchemaValidator.h"

#include <algorithm>
#include <stdexcept>
#include <string_view>

namespace mgfx {

struct ShaderSourceRequirements {
    // Paths include their root name: shaders/... or include/....
    std::vector<std::string> present;
    std::vector<std::string> absent;
};

[[nodiscard]] inline ShaderSourceRequirements shaderSourceRequirements(
        const pbr::ShaderContractReport& report) {
    if (!report.failures.empty())
        throw std::runtime_error("shader source requirements need a successful inspection");
    ShaderSourceRequirements result;
    const auto append = [](auto& destination, std::string_view root, const auto& paths) {
        for (const auto& path : paths) {
            if (path.empty() || path.front() == '/' || path.find_first_of("\\\r\n\t ;") != std::string::npos)
                throw std::runtime_error("invalid shader source receipt path: " + path);
            std::size_t begin = 0;
            do {
                const auto end = path.find('/', begin);
                const std::string_view part(path.data() + begin,
                    (end == std::string::npos ? path.size() : end) - begin);
                if (part.empty() || part == "." || part == "..")
                    throw std::runtime_error("invalid shader source receipt path: " + path);
                if (end == std::string::npos) break;
                begin = end + 1;
            } while (begin <= path.size());
            destination.push_back(std::string(root) + '/' + path);
        }
    };
    append(result.present, "shaders", report.shaderSourcePaths);
    append(result.present, "include", report.includeSourcePaths);
    append(result.absent, "shaders", report.absentShaderSourcePaths);
    append(result.absent, "include", report.absentIncludeSourcePaths);
    for (auto* paths : {&result.present, &result.absent}) {
        std::sort(paths->begin(), paths->end());
        paths->erase(std::unique(paths->begin(), paths->end()), paths->end());
    }
    for (const auto& path : result.present) {
        if (std::binary_search(result.absent.begin(), result.absent.end(), path))
            throw std::runtime_error("shader source presence changed during inspection: " + path);
    }
    return result;
}

} // namespace mgfx
