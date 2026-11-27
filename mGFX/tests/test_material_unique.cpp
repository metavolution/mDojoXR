#include "mgfx/MaterialLibrary.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
void require(bool condition,const char* message) {
    if(!condition)throw std::runtime_error(message);
}
}

// Native fixture: checks actual descriptor owners and cache/retirement paths.
// A display-capable Vulkan device is required by the current Context API.
int main() try {
    if(!std::getenv("DISPLAY") && !std::getenv("WAYLAND_DISPLAY")) {
        std::cout<<"SKIP: Vulkan Context requires a desktop display\n";
        return 77;
    }
    using namespace mgfx;
    vk::Context::CreateInfo config{};
    config.title="Material ownership qualification";
    config.enableValidation=false;
    config.windowVisible=false;
    vk::Context context(config);
    auto builder=vk::DescriptorSetLayoutBuilder().addBinding(pbr::kMaterialScalarsBinding,
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT);
    for(const auto& slot:pbr::kMaterialTextureSlots)
        if(slot.state==pbr::MaterialTextureSlotState::Implemented)
            builder.addBinding(slot.binding,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT);
    const auto layout=builder.build(context.device().logical());
    struct LayoutOwner { VkDevice device;VkDescriptorSetLayout layout;
        ~LayoutOwner(){vkDestroyDescriptorSetLayout(device,layout,nullptr);} } layoutOwner{context.device().logical(),layout};
    vk::DescriptorAllocator descriptors(context,32,{
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,32},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,32*pbr::kImplementedMaterialTextureSamplerCount}});
    MaterialLibrary materials(&context,&descriptors,{32,layout,1});
    pbr::Material material;material.roughness=.85f;
    const auto shared=materials.createMaterial(material);
    const auto duplicate=materials.createMaterial(material);
    const auto soil=materials.createUniqueMaterial(material);
    const auto bark=materials.createUniqueMaterial(material);
    const auto fresh=materials.createUniqueMaterial(material);
    require(shared==duplicate,"shared material lookup no longer deduplicates");
    require(soil!=bark && soil!=shared && bark!=shared,"unique material handles alias");

    vk::Image::CreateInfo info{};info.width=1;info.height=1;info.format=VK_FORMAT_R8G8B8A8_UNORM;
    auto first=std::make_shared<vk::Image>(context,info);
    auto second=std::make_shared<vk::Image>(context,info);
    const std::array<unsigned char,4> pixels{128,128,128,255};
    first->uploadStaged(pixels.data(),pixels.size());second->uploadStaged(pixels.data(),pixels.size());
    const MaterialImageBinding a{pbr::kAlbedoBinding,first->descriptorInfo(),first};
    const MaterialImageBinding b{pbr::kAlbedoBinding,second->descriptorInfo(),second};
    materials.updateMaterialImageBindings(soil,std::span(&a,1));
    materials.updateMaterialImageBindings(bark,std::span(&b,1));
    require(materials.get(soil).imageOwners[0]==first && materials.get(bark).imageOwners[0]==second &&
            !materials.get(shared).imageOwners[0],"independent owner binding was overwritten");
    materials.beginFrame(0,0);
    require(materials.getForDraw(soil).frames[0].imageOwners[0]==first,"first frame did not retain soil image");
    materials.updateMaterialImageBindings(soil,std::span(&b,1));
    require(materials.getForDraw(soil).frames[0].imageOwners[0]==first,
            "material edit changed an already frozen frame");
    materials.settleFrame(1);
    materials.beginFrame(0,1);
    require(materials.getForDraw(soil).frames[0].imageOwners[0]==second,
            "next frame did not receive the edited image");
    materials.settleFrame(2);

    // A unique entry cannot enter the shared cache after scalar or texture
    // edits, and releasing it must not erase an equal shared-key mapping.
    pbr::Material changed=material;changed.roughness=.6f;
    materials.updateMaterial(soil,changed);materials.updateMaterial(soil,material);
    materials.updateMaterialTextures(bark,MaterialTextureInputs{});
    materials.updateMaterial(fresh,changed);materials.updateMaterial(fresh,material);
    const auto sharedAgain=materials.createMaterial(material);
    require(sharedAgain==shared,"editing a unique entry replaced the shared cache mapping");
    materials.releaseMaterial(soil);materials.releaseMaterial(bark);materials.releaseMaterial(fresh);
    const auto sharedAfterRelease=materials.createMaterial(material);
    require(sharedAfterRelease==shared,"releasing a unique entry erased the shared cache mapping");
    const auto reused=materials.createMaterial(changed);
    const auto reusedAgain=materials.createMaterial(changed);
    require(reused==reusedAgain,"a recycled unique slot did not regain shared-cache behavior");
    materials.releaseMaterial(reusedAgain);materials.releaseMaterial(reused);
    materials.releaseMaterial(sharedAfterRelease);materials.releaseMaterial(sharedAgain);
    materials.releaseMaterial(duplicate);materials.releaseMaterial(shared);
    std::cout<<"Independent mutable material and shared-cache contracts passed\n";
    return 0;
} catch(const std::exception& e) {
    std::cerr<<"Material ownership qualification failed: "<<e.what()<<'\n';return 1;
}
