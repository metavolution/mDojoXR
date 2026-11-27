#pragma once
//
// mgfx/vk/ShaderVariant.h — deterministic path for a compiled shader variant.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// A shader can opt into build-time variants by adding `//!variant NAME=VAL ...`
// lines to its source. The CMake shader loop parses those directives and, for
// each one, runs glslc a second time with the corresponding `-D` defines,
// writing the result next to the base `.spv` under a deterministic name.
//
// This header is the ONE place that encodes that naming convention on the C++
// side, so runtime pipeline creation can ask for a variant by its defines
// instead of hard-coding a magic filename (which silently drifts from the
// build rule). CMake and shaderVariantPath() MUST agree on the suffix:
//
//   base file      : "shaders/mesh.frag"          → "shaders/mesh.frag.spv"
//   with A=1, B=0  : sort the "NAME=VAL" tokens    → ".A_1.B_0" suffix
//                    → "shaders/mesh.frag.A_1.B_0.spv"
//
// Tokens are sorted lexicographically (matching CMake's `list(SORT)`) so the
// order defines are passed in never changes the resulting path.
// ───────────────────────────────────────────────────────────────────────────

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace mgfx::vk {

// `baseFile` is the shader path WITHOUT the `.spv` suffix, e.g.
// "shaders/mesh.frag". `defines` are (NAME, VALUE) pairs matching the shader's
// `//!variant NAME=VALUE` directive. An empty `defines` list returns the base
// `<baseFile>.spv` — so callers that want the default variant pay nothing.
inline std::string shaderVariantPath(
    std::string baseFile,
    std::vector<std::pair<std::string, std::string>> defines = {}) {
    // Sort by the reconstructed "NAME=VALUE" token to match CMake's list(SORT),
    // which sorts the whole token string, not just the name.
    std::sort(defines.begin(), defines.end(),
              [](const auto& a, const auto& b) {
                  return (a.first + "=" + a.second) < (b.first + "=" + b.second);
              });
    std::string path = std::move(baseFile);
    for (const auto& [name, value] : defines) {
        // "NAME=VALUE" → ".NAME_VALUE" (filesystem-safe; '=' → '_').
        path += "." + name + "_" + value;
    }
    path += ".spv";
    return path;
}

}  // namespace mgfx::vk
