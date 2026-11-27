#pragma once
//
// mgfx/vk/ShaderReflect.h — derive descriptor-set-layout bindings from a
// compiled SPIR-V module (via SPIRV-Reflect).
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// A render pass needs a VkDescriptorSetLayout whose bindings (numbers, types,
// stages) exactly match what its shader declares. Historically each pass hand-
// writes that table with DescriptorSetLayoutBuilder — and every time a shader's
// interface changes, the C++ table must be updated in lock-step or you get
// validation errors / silent corruption.
//
// reflectSetBindings() reads the truth straight from the compiled .spv, so the
// layout can't drift from the shader. It returns bindings for ONE descriptor
// set, sorted by binding number, with stageFlags forced to `stage` (the caller
// knows the pipeline's stage mask; for a shared vert+frag binding, OR the two
// modules' results). Reflection cannot recover immutable samplers — those stay
// nullptr and must be patched in by the caller if a binding needs them.
// ───────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <string>
#include <vector>

#include <vulkan/vulkan.h>

namespace mgfx::vk {

// Reflect the bindings of descriptor set `setNumber` from a SPIR-V blob.
// `stage` becomes each binding's stageFlags. Throws std::runtime_error if the
// SPIR-V is malformed. A set with no bindings yields an empty vector.
std::vector<VkDescriptorSetLayoutBinding> reflectSetBindings(
    const std::vector<char>& spirv,
    std::uint32_t            setNumber,
    VkShaderStageFlags       stage);

// Convenience: read a .spv file (path relative to cwd, same as Pipeline's
// shader loading) and reflect one set. Throws if the file can't be read.
std::vector<VkDescriptorSetLayoutBinding> reflectSetBindingsFromFile(
    const std::string& spvPath,
    std::uint32_t      setNumber,
    VkShaderStageFlags stage);

}  // namespace mgfx::vk
