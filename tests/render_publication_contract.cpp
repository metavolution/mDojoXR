// Contract for the renderer's scene-publication and material-sampling boundary.
//
// This intentionally stays source-level/headless: it protects ordering and ABI
// invariants that otherwise require fault-injected Vulkan allocation/upload
// failures to reproduce. Device validation remains a separate acceptance gate.

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>

#include "mgfx/RenderQuality.h"

namespace {

std::string read(const std::filesystem::path& path) {
    std::ifstream stream(path);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

bool require(bool condition, std::string_view message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}

std::size_t pos(const std::string& text, std::string_view needle) {
    return text.find(needle);
}

}  // namespace

int main() {
    bool ok = true;

    static_assert(mgfx::materialSamplerAnisotropy(mgfx::QualityTier::Basic) == 0.0f);
    static_assert(mgfx::materialSamplerAnisotropy(mgfx::QualityTier::Mobile) == 2.0f);
    static_assert(mgfx::materialSamplerAnisotropy(mgfx::QualityTier::Standard) == 4.0f);
    static_assert(mgfx::materialSamplerAnisotropy(mgfx::QualityTier::High) == 8.0f);

    const std::string pack = read("mGFX/include/mgfx/pbr/MaterialPack.h");
    const std::string quality = read("mGFX/include/mgfx/RenderQuality.h");
    const std::string library = read("mGFX/src/MaterialLibrary.cpp");
    const std::string libraryHeader = read("mGFX/include/mgfx/MaterialLibrary.h");
    const std::string adopt = read("mGFX/src/Engine_Scene.cpp");
    const std::string shader = read("mGFX/shaders/mesh.frag");
    const std::string imageOwner = read("mGFX/src/vk/Image.cpp");

    ok &= require(!pack.empty() && !quality.empty() && !library.empty() && !libraryHeader.empty() &&
                      !adopt.empty() && !shader.empty() && !imageOwner.empty(),
                  "render publication contract sources must be readable from repo root");

    // Eighteen material samplers fit losslessly in the existing float UBO lane.
    // Keep the original two normal-map bits stable and append every other slot.
    ok &= require(pack.find("kMaterialTextureFlagNormal                = 1u << 0") != std::string::npos,
                  "base-normal presence bit ABI changed");
    ok &= require(pack.find("kMaterialTextureFlagClearcoatNormal       = 1u << 1") != std::string::npos,
                  "clearcoat-normal presence bit ABI changed");
    ok &= require(pack.find("kMaterialTextureFlagHeight                = 1u << 17") != std::string::npos &&
                      pack.find("kMaterialTextureFlagOcclusionSharesMrao   = 1u << 18") != std::string::npos &&
                      pack.find("kMaterialTextureFlagMask                  = (1u << 19) - 1u") != std::string::npos,
                  "material texture-presence word no longer covers all 18 slots");
    ok &= require(pack.find("kMaterialTextureFlagMask < (1u << 24)") != std::string::npos,
                  "float exact-integer safety fence for texture-presence bits is missing");

    for (std::string_view field : {
             "textures.albedo", "textures.normal", "textures.mrao", "textures.emissive",
             "textures.occlusion", "textures.transmission", "textures.specular",
             "textures.specularColor", "textures.thickness", "textures.iridescence",
             "textures.iridescenceThickness", "textures.sheenColor", "textures.sheenRoughness",
             "textures.clearcoat", "textures.clearcoatRoughness", "textures.clearcoatNormal",
             "textures.anisotropy", "textures.height"}) {
        ok &= require(library.find(field) != std::string::npos,
                      std::string("material presence packing lost slot: ") + std::string(field));
    }

    ok &= require(shader.find("hasMaterialTexture(materialTextureFlags, MAT_TEX_HEIGHT)") != std::string::npos &&
                      shader.find("hasMaterialTexture(materialTextureFlags, MAT_TEX_ALBEDO)") != std::string::npos &&
                      shader.find("hasMaterialTexture(materialTextureFlags, MAT_TEX_METALLIC_ROUGHNESS)") != std::string::npos &&
                      shader.find("hasMaterialTexture(materialTextureFlags, MAT_TEX_ANISOTROPY)") != std::string::npos &&
                      shader.find("hasMaterialTexture(materialTextureFlags, MAT_TEX_TRANSMISSION)") != std::string::npos,
                  "single-path PBR shader no longer gates representative absent-map samples");
    ok &= require(library.find("textures.mrao == textures.occlusion") != std::string::npos &&
                      shader.find("MAT_TEX_OCCLUSION_SHARES_MRAO") != std::string::npos &&
                      shader.find("occlusionTex = mrSample.r;") != std::string::npos,
                  "packed ORM textures must reuse the existing MRAO sample for occlusion");

    ok &= require(quality.find("case QualityTier::Basic:    return 0.0f") != std::string::npos &&
                      quality.find("case QualityTier::Mobile:   return 2.0f") != std::string::npos &&
                      quality.find("case QualityTier::Standard: return 4.0f") != std::string::npos &&
                      quality.find("case QualityTier::High:     return 8.0f") != std::string::npos &&
                      adopt.find("materialSamplerAnisotropy(m_cfg.quality.tier)") != std::string::npos &&
                      adopt.find("limits.maxSamplerAnisotropy") != std::string::npos,
                  "material sampler anisotropy must follow renderer quality and device capability");
    ok &= require(imageOwner.find("dev.supportsAnisotropy()") != std::string::npos &&
                      imageOwner.find("dev.properties().limits.maxSamplerAnisotropy") != std::string::npos &&
                      imageOwner.find("samplerAnisotropy") != std::string::npos,
                  "vk::Image must clamp every sampler anisotropy request at the device boundary");

    // Adoption must first quiesce + publish transfer work, then create globally
    // visible materials, then commit skinning state. The removed descriptor
    // rewrite API must not return: materials enter the library complete.
    const std::size_t flush = pos(adopt, "m_asyncUploader->flushAndWait();");
    const std::size_t materialPublish = pos(adopt, "h.m_matLib->createMaterial(pm, tex)");
    const std::size_t jointPublish = pos(adopt, "m_jointArena->allocate(");
    const std::size_t acquirePublish = pos(adopt, "m_transferAcquires.publish(");
    ok &= require(flush != std::string::npos && materialPublish != std::string::npos &&
                      jointPublish != std::string::npos && acquirePublish != std::string::npos &&
                      flush < materialPublish && materialPublish < jointPublish &&
                      jointPublish < acquirePublish,
                  "scene adoption publication order must be transfer -> materials -> joints -> acquires");
    ok &= require(adopt.find("UploadQuiescenceGuard") != std::string::npos,
                  "scene adoption must quiesce workers/transfers on exceptional exits");
    ok &= require(adopt.find("updateMaterialTextures") == std::string::npos &&
                      library.find("updateMaterialTextures") == std::string::npos &&
                      libraryHeader.find("updateMaterialTextures") == std::string::npos,
                  "post-publication material descriptor rewrite path must not return");
    ok &= require(library.find("MaterialLibrary::updateMaterial(") == std::string::npos &&
                      libraryHeader.find("updateMaterial(MaterialHandle") == std::string::npos,
                  "deduplicated material handles must remain immutable after publication");
    ok &= require(adopt.find("enqueueAcquire(") == std::string::npos &&
                      adopt.find("enqueueAcquireBuffer(") == std::string::npos,
                  "scene adoption must publish split-queue handoffs as one batch");

    // Deduplicated or recyclable material handles remain legal at nominal slab
    // capacity; only a genuinely new slot may fail the maxMaterials gate.
    const std::size_t cacheLookup = pos(library, "m_materialCache.find(key)");
    const std::size_t freeLookup = pos(library, "if (!m_freeList.empty())");
    const std::size_t capacityGate = pos(library, "m_materials.size() >= m_cfg.maxMaterials");
    ok &= require(cacheLookup < freeLookup && freeLookup < capacityGate,
                  "material capacity gate must follow cache and free-slot reuse");

    if (!ok) return 1;
    std::cout << "render publication contract: OK\n";
    return 0;
}
