#include "mgfx/vk/ShaderReflect.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <stdexcept>

#include <spirv_reflect.h>

namespace mgfx::vk {

namespace {

// A small RAII wrapper so any early return / throw releases the module.
struct ReflectModule {
    SpvReflectShaderModule mod{};
    bool valid = false;
    ~ReflectModule() {
        if (valid) spvReflectDestroyShaderModule(&mod);
    }
};

}  // namespace

std::vector<VkDescriptorSetLayoutBinding> reflectSetBindings(
    const std::vector<char>& spirv,
    std::uint32_t            setNumber,
    VkShaderStageFlags       stage) {
    if (spirv.size() < 4 || (spirv.size() % 4) != 0) {
        throw std::runtime_error("mgfx::vk::reflectSetBindings: SPIR-V blob is empty or not word-aligned");
    }

    ReflectModule rm;
    if (spvReflectCreateShaderModule(spirv.size(), spirv.data(), &rm.mod) != SPV_REFLECT_RESULT_SUCCESS) {
        throw std::runtime_error("mgfx::vk::reflectSetBindings: spvReflectCreateShaderModule failed");
    }
    rm.valid = true;

    std::uint32_t setCount = 0;
    if (spvReflectEnumerateDescriptorSets(&rm.mod, &setCount, nullptr) != SPV_REFLECT_RESULT_SUCCESS) {
        throw std::runtime_error("mgfx::vk::reflectSetBindings: enumerate descriptor sets failed");
    }
    std::vector<SpvReflectDescriptorSet*> sets(setCount);
    if (spvReflectEnumerateDescriptorSets(&rm.mod, &setCount, sets.data()) != SPV_REFLECT_RESULT_SUCCESS) {
        throw std::runtime_error("mgfx::vk::reflectSetBindings: enumerate descriptor sets (fill) failed");
    }

    std::vector<VkDescriptorSetLayoutBinding> out;
    for (const SpvReflectDescriptorSet* set : sets) {
        if (set == nullptr || set->set != setNumber) continue;
        out.reserve(set->binding_count);
        for (std::uint32_t i = 0; i < set->binding_count; ++i) {
            const SpvReflectDescriptorBinding* b = set->bindings[i];
            if (b == nullptr) continue;

            // SpvReflectDescriptorType enumerators are defined to share values
            // with VkDescriptorType, so the cast is exact (see spirv_reflect.h).
            VkDescriptorSetLayoutBinding lb{};
            lb.binding         = b->binding;
            lb.descriptorType  = static_cast<VkDescriptorType>(b->descriptor_type);
            // b->count is the flattened array length (product of dims); 1 for a
            // scalar binding. This is exactly VkDescriptorSetLayoutBinding::count.
            lb.descriptorCount = b->count;
            lb.stageFlags      = stage;
            lb.pImmutableSamplers = nullptr;
            out.push_back(lb);
        }
    }

    std::sort(out.begin(), out.end(),
              [](const VkDescriptorSetLayoutBinding& a, const VkDescriptorSetLayoutBinding& b) {
                  return a.binding < b.binding;
              });
    return out;
}

std::vector<VkDescriptorSetLayoutBinding> reflectSetBindingsFromFile(
    const std::string& spvPath,
    std::uint32_t      setNumber,
    VkShaderStageFlags stage) {
    std::ifstream f(spvPath, std::ios::ate | std::ios::binary);
    if (!f.is_open()) {
        throw std::runtime_error("mgfx::vk::reflectSetBindingsFromFile: cannot open " + spvPath);
    }
    const auto size = static_cast<std::size_t>(f.tellg());
    std::vector<char> bytes(size);
    f.seekg(0);
    f.read(bytes.data(), static_cast<std::streamsize>(size));
    return reflectSetBindings(bytes, setNumber, stage);
}

}  // namespace mgfx::vk
