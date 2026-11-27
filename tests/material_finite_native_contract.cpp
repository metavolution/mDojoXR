// Real MaterialLibrary admission and publication with a headless Vulkan device.
#include "mgfx/MaterialLibrary.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
using namespace mgfx;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Layout {
    VkDevice device;
    VkDescriptorSetLayout handle;
    ~Layout() { if (handle) vkDestroyDescriptorSetLayout(device, handle, nullptr); }
};

void expectRejected(MaterialLibrary& library, const pbr::Material& material,
                    std::string_view expectedField) {
    try {
        library.createMaterial(material);
    } catch (const std::invalid_argument& error) {
        require(std::string_view(error.what()).find(expectedField) != std::string_view::npos,
                "non-finite rejection must identify the packed field");
        return;
    }
    throw std::runtime_error("non-finite material was not rejected");
}

void exercise(vk::Context& context) {
    auto builder = vk::DescriptorSetLayoutBuilder().addBinding(
        pbr::kMaterialScalarsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
    for (const auto& slot : pbr::kMaterialTextureSlots) {
        if (slot.state == pbr::MaterialTextureSlotState::Implemented)
            builder.addBinding(slot.binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                               VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
    }
    Layout layout{context.device().logical(), builder.build(context.device().logical())};
    vk::DescriptorAllocator pool(context, 1, {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, pbr::kImplementedMaterialTextureSamplerCount}});
    MaterialLibrary library(&context, &pool, {.maxMaterials = 1, .materialSetLayout = layout.handle});

    constexpr std::array badValues{
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity()};
    for (float bad : badValues) {
        pbr::Material invalid;
        invalid.clearcoatNormalScale = bad;
        expectRejected(library, invalid, "ccSheenAniso");
        require(library.count() == 0, "rejected material consumed a fresh slot");
    }

    pbr::Material valid;
    valid.baseColorFactor = {2.0f, 0.5f, 1.0f, 1.0f};
    valid.alphaCutoff = badValues[0]; // Opaque packing replaces the unused cutoff.
    const auto first = library.createMaterial(valid);
    require(library.count() == 1 && library.get(first).refCount == 1 &&
            library.get(first).cached && library.get(first).ubo && library.get(first).set,
            "valid material must publish one live entry");
    const auto savedKey = library.get(first).key;
    const auto savedSet = library.get(first).set;
    const auto* savedBuffer = library.get(first).ubo.get();
    for (float bad : badValues) {
        auto invalid = valid;
        invalid.parallaxHeightScale = bad;
        expectRejected(library, invalid, "attenuationColor");
        invalid = valid;
        invalid.alphaMode = pbr::AlphaMode::Mask;
        invalid.alphaCutoff = bad;
        expectRejected(library, invalid, "normalAlphaIor");
        const auto& retained = library.get(first);
        require(library.count() == 1 && retained.refCount == 1 && retained.cached &&
                retained.set == savedSet && retained.ubo.get() == savedBuffer &&
                std::memcmp(&retained.key, &savedKey, sizeof(savedKey)) == 0,
                "rejection changed the published entry");
    }

    const auto duplicate = library.createMaterial(valid);
    require(duplicate == first && library.get(first).refCount == 2,
            "rejection must not disrupt deduplication at capacity");
    library.releaseMaterial(first);
    library.releaseMaterial(duplicate);
    require(library.get(first).refCount == 0 && !library.get(first).cached,
            "released material must leave its slot reusable");
    auto invalid = valid;
    invalid.emissiveFactor.x = badValues[1];
    expectRejected(library, invalid, "emissive");
    require(library.get(first).refCount == 0 && !library.get(first).cached,
            "rejection must not publish the free slot");
    pbr::Material replacement;
    replacement.roughness = 0.25f;
    require(library.createMaterial(replacement) == first &&
            library.get(first).refCount == 1 && library.get(first).cached,
            "valid material must reuse the slot after rejection");
}
} // namespace

int main() {
    try {
        mgfx::vk::Context::CreateInfo info;
        info.appName = "MaterialFiniteAdmissionContract";
        info.nativeSurfaceMode = mgfx::vk::NativeSurfaceMode::None;
        mgfx::vk::Context context(info);
        std::printf("Vulkan device: %s; validation=%s\n", context.device().deviceName().c_str(),
                    context.instance().validationEnabled() ? "on" : "off");
        exercise(context);
        std::puts("material_finite_native_contract: PASS");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "material_finite_native_contract: FAIL: %s\n", error.what());
        return 1;
    }
}
