// mgfx/pbr/RenderSchemaValidator.h — runtime contract enforcement.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// `RenderSchema.h` already locks the C++ side with `static_assert` on every
// UBO size and offset. That guarantees the C++ struct is bit-exact std140;
// it does NOT guarantee that the GLSL the shaders compile from agrees.
//
// This file closes that gap. At engine init we open every shader source,
// scan it as text, and verify:
//
//   1. Every binding the C++ side declares (atmosphere, lights, view,
//      material, albedo, …) appears at the right (set, binding) tuple.
//   2. The active-lights array is sized to `kMaxActiveLights` — divergence
//      here silently truncates lights (or runs off the end of the UBO).
//   3. The push-constant layout name matches what the pipeline expects.
//   4. Checked .spv files are present and at least as new as their sources
//      when a binary directory is supplied.
//
// Failures throw `std::runtime_error` with the exact mismatch and the file
// + line where the offending declaration lives. We surface this BEFORE the
// first frame so a broken contract can never make it to a GPU validation
// layer or — worse — silent wrong-pixel output.
//
// References:
//   src/rendering/vulkan/RenderSchemaShaderValidator.{h,cpp} (older engine)
// ───────────────────────────────────────────────────────────────────────────
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace mgfx::pbr {

struct ShaderValidationFailure {
    std::string shaderRelPath;   // "shaders/mesh.frag"
    std::string rule;            // "missing-binding", "wrong-set", "stale-spv", …
    std::string detail;          // human-readable mismatch
};

// Select freshness requirements for the named optional binary artifacts only.
// Source-schema checks still run, and all other checked binaries remain required.
// This is not a manifest or a complete runtime artifact-closure check.
struct ShaderArtifactRequirements {
    bool androidPostShaders = true; // mobile/post_quest.frag and bloom_quest.frag
    bool implicitGBuffer = true;   // implicit_gbuffer.frag
};

// Sources actually probed by the contract validator, not a glslc dependency
// file. Paths are relative to the shader root and its sibling include root,
// respectively. Missing probes are retained because their absence controls
// conditional checks and include lookup.
// Quoted includes are traversed lexically, without evaluating preprocessor
// branches; each must resolve within these roots. Missing files and cycles
// are errors even in inactive branches. This is intentionally stricter than
// the former expansion which silently substituted empty text.
struct ShaderContractReport {
    std::vector<ShaderValidationFailure> failures;
    std::vector<std::string> shaderSourcePaths;
    std::vector<std::string> includeSourcePaths;
    std::vector<std::string> absentShaderSourcePaths;
    std::vector<std::string> absentIncludeSourcePaths;
};

[[nodiscard]] ShaderContractReport inspectShaderContract(
    const std::filesystem::path& shaderSourceDir,
    const std::filesystem::path& spvDir = {},
    const ShaderArtifactRequirements& requirements = {});

[[nodiscard]] ShaderContractReport inspectShaderContractOrThrow(
    const std::filesystem::path& shaderSourceDir,
    const std::filesystem::path& spvDir = {},
    const ShaderArtifactRequirements& requirements = {});

// Scan one shader-source directory (e.g. CMAKE_CURRENT_SOURCE_DIR/shaders)
// against `RenderSchema.h`. Returns a list of failures; an empty vector
// means the contract holds.
//
// `spvDir` is optional; when provided, mtimes of `<spvDir>/<name>.spv` are
// compared against the source to catch the stale-build trap.
std::vector<ShaderValidationFailure> validateShaderContract(
    const std::filesystem::path& shaderSourceDir,
    const std::filesystem::path& spvDir = {});
std::vector<ShaderValidationFailure> validateShaderContract(
    const std::filesystem::path& shaderSourceDir,
    const std::filesystem::path& spvDir,
    const ShaderArtifactRequirements& requirements);

// Convenience: same as `validateShaderContract`, but throws `std::runtime_error`
// summarising every failure if the vector is non-empty.
void validateShaderContractOrThrow(
    const std::filesystem::path& shaderSourceDir,
    const std::filesystem::path& spvDir = {});
void validateShaderContractOrThrow(
    const std::filesystem::path& shaderSourceDir,
    const std::filesystem::path& spvDir,
    const ShaderArtifactRequirements& requirements);

}  // namespace mgfx::pbr
