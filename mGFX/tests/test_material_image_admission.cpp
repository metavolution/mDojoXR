// Link unchanged MaterialLibrary.cpp and MaterialPack.cpp; intercept native sinks.
#include "mgfx/MaterialLibrary.h"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>
#include <type_traits>

// Compile the actual shader decoder as C++ to exercise exact float round trips.
using uint = std::uint32_t;
#include "../shaders/lib/material_flags.glsl"

namespace {
struct Effects {
    unsigned images=0, uploads=0, buffers=0, writes=0, sets=0, updates=0, frees=0;
    bool operator==(const Effects&) const = default;
} effects;
using Descriptors = std::array<VkDescriptorImageInfo, mgfx::pbr::kImplementedMaterialTextureSamplerCount>;
std::map<VkDescriptorSet, Descriptors> published;
unsigned checks=0;
void check(bool ok,const char* why) { ++checks; if(!ok)throw std::runtime_error(why); }
template<class H> H handle(void* pointer) { return reinterpret_cast<H>(pointer); }
}

// Real Image inline allocation facts and descriptorInfo remain in use. Only
// constructors/native sinks are doubles, so no Vulkan loader/device is required.
namespace mgfx::vk {
Image::Image(Context& context,const CreateInfo& info) : m_ctx(&context),m_info(info) {
    ++effects.images;
    m_image=::handle<VkImage>(this);m_view=::handle<VkImageView>(this);m_sampler=::handle<VkSampler>(this);
}
Image::~Image() = default;
void Image::uploadStaged(const void*,VkDeviceSize) { ++effects.uploads; }
Buffer::Buffer(Context& context,VkDeviceSize bytes,VkBufferUsageFlags,BufferLocation location,bool)
    : m_ctx(&context),m_buffer(::handle<VkBuffer>(this)),m_size(bytes),m_location(location) {
    ++effects.buffers;m_mapped=std::calloc(1,bytes);
    if(!m_mapped)throw std::bad_alloc();
}
Buffer::~Buffer() { std::free(m_mapped); }
void Buffer::write(const void* data,VkDeviceSize bytes,VkDeviceSize offset) {
    if(offset>m_size || bytes>m_size-offset)throw std::out_of_range("fixture buffer write");
    ++effects.writes;std::memcpy(static_cast<unsigned char*>(m_mapped)+offset,data,bytes);
}
DescriptorAllocator::DescriptorAllocator(Context& context,std::uint32_t,const std::vector<VkDescriptorPoolSize>&)
    : m_ctx(&context) {}
DescriptorAllocator::~DescriptorAllocator() = default;
VkDescriptorSet DescriptorAllocator::allocate(VkDescriptorSetLayout) {
    return reinterpret_cast<VkDescriptorSet>(static_cast<std::uintptr_t>(++effects.sets));
}
void DescriptorAllocator::free(VkDescriptorSet set) noexcept { ++effects.frees;published.erase(set); }
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice,std::uint32_t count,
    const VkWriteDescriptorSet* writes,std::uint32_t,const VkCopyDescriptorSet*) {
    ++effects.updates;
    check(count==1+mgfx::pbr::kImplementedMaterialTextureSamplerCount,"descriptor family changed");
    auto& images=published[writes[0].dstSet];
    for(std::size_t i=0;i<images.size();++i)images[i]=*writes[i+1].pImageInfo;
}

namespace {
using namespace mgfx;
struct Slot { const vk::Image* MaterialTextureInputs::*field;std::uint32_t binding; };
constexpr std::array slots{
    Slot{&MaterialTextureInputs::albedo,pbr::kAlbedoBinding},
    Slot{&MaterialTextureInputs::normal,pbr::kNormalBinding},
    Slot{&MaterialTextureInputs::mrao,pbr::kMraoBinding},
    Slot{&MaterialTextureInputs::emissive,pbr::kEmissiveBinding},
    Slot{&MaterialTextureInputs::occlusion,pbr::kOcclusionBinding},
    Slot{&MaterialTextureInputs::transmission,pbr::kTransmissionBinding},
    Slot{&MaterialTextureInputs::specular,pbr::kSpecularBinding},
    Slot{&MaterialTextureInputs::specularColor,pbr::kSpecularColorBinding},
    Slot{&MaterialTextureInputs::thickness,pbr::kThicknessBinding},
    Slot{&MaterialTextureInputs::iridescence,pbr::kIridescenceBinding},
    Slot{&MaterialTextureInputs::iridescenceThickness,pbr::kIridescenceThicknessBinding},
    Slot{&MaterialTextureInputs::sheenColor,pbr::kSheenColorBinding},
    Slot{&MaterialTextureInputs::sheenRoughness,pbr::kSheenRoughnessBinding},
    Slot{&MaterialTextureInputs::clearcoat,pbr::kClearcoatBinding},
    Slot{&MaterialTextureInputs::clearcoatRoughness,pbr::kClearcoatRoughnessBinding},
    Slot{&MaterialTextureInputs::clearcoatNormal,pbr::kClearcoatNormalBinding},
    Slot{&MaterialTextureInputs::anisotropy,pbr::kAnisotropyBinding},
    Slot{&MaterialTextureInputs::height,pbr::kHeightBinding},
};
static_assert(slots.size()==pbr::kImplementedMaterialTextureSamplerCount);
struct Fixture {
    vk::Context context,foreign;
    vk::DescriptorAllocator allocator{context,32,{}};
    MaterialLibrary library;
    pbr::Material material{};
    explicit Fixture(bool unlit=false)
        : library(&context,&allocator,{8,VK_NULL_HANDLE,2,unlit,false,false,unlit}) {}
    std::shared_ptr<vk::Image> image(unsigned fault=3) {
        vk::Image::CreateInfo info{};info.format=VK_FORMAT_R8G8B8A8_UNORM;
        if(fault==1)info.usage=VK_IMAGE_USAGE_STORAGE_BIT;
        if(fault==2)info.depth=2;
        if(fault==4)info.format=VK_FORMAT_R8G8B8A8_SRGB;
        return std::make_shared<vk::Image>(fault==0?foreign:context,info);
    }
};
using State=std::vector<unsigned char>;
template<class T> void append(State& state,const T& value) {
    static_assert(std::is_trivially_copyable_v<T>);
    const auto* bytes=reinterpret_cast<const unsigned char*>(&value);
    state.insert(state.end(),bytes,bytes+sizeof(value));
}
void scalarState(State& state,const pbr::PackedMaterialUBO& scalars) {
    const math::vec4* fields[]{&scalars.baseColorFactor,&scalars.mraoUnlit,&scalars.emissive,
        &scalars.normalAlphaIor,&scalars.specularColorClearcoat,&scalars.ccSheenAniso,
        &scalars.sheenColorRoughness,&scalars.iridescence,&scalars.transmissionVolume,
        &scalars.attenuationColor,&scalars.waterScatter,&scalars.waterOptics};
    for(const auto* v:fields){append(state,v->x);append(state,v->y);append(state,v->z);append(state,v->w);}
}
State scalarState(const pbr::PackedMaterialUBO& scalars) { State result;scalarState(result,scalars);return result; }
void imageState(State& state,const VkDescriptorImageInfo& image) {
    append(state,image.sampler);append(state,image.imageView);append(state,image.imageLayout);
}
// Observe actual desired state and per-slot published descriptor/UBO snapshots.
// Do not copy MaterialEntry (it owns unique buffers), or rely on struct padding.
State stateOf(const MaterialEntry& entry) {
    State state;
    const auto* key=reinterpret_cast<const unsigned char*>(&entry.key);
    state.insert(state.end(),key,key+sizeof(entry.key)); // Actual key uses bytewise equality.
    append(state,entry.revision);append(state,entry.refCount);append(state,entry.frozen);
    append(state,entry.cached);append(state,entry.cacheable);append(state,entry.pointerKeyComplete);
    append(state,entry.reusable);append(state,entry.releasedInFrame);append(state,entry.lastUseSubmission);
    append(state,entry.ubo);append(state,entry.set);scalarState(state,entry.publishedScalars);
    append(state,entry.publishedTextureFlags);append(state,entry.doubleSided);
    append(state,entry.alphaTestedShadow);append(state,entry.usesSceneRefraction);
    append(state,entry.terrainLayersComplete);append(state,entry.hasTerrainLayerBindings);
    append(state,entry.executionClass);append(state,entry.alphaMode);
    for(std::size_t i=0;i<entry.images.size();++i){
        imageState(state,entry.images[i]);append(state,entry.imageOwners[i].get());append(state,entry.terrainLayers[i]);
    }
    for(const auto& frame:entry.frames){
        append(state,frame.set);append(state,frame.revision);scalarState(state,frame.publishedScalars);
        append(state,frame.publishedTextureFlags);
        append(state,frame.terrainLayersComplete);append(state,frame.hasTerrainLayerBindings);
        append(state,frame.executionClass);
        for(const auto& owner:frame.imageOwners)append(state,owner.get());
        const auto* bytes=static_cast<const unsigned char*>(frame.ubo->mapped());
        state.insert(state.end(),bytes,bytes+frame.ubo->size());
        for(const auto& image:published.at(frame.set))imageState(state,image);
    }
    return state;
}
void rejected(const std::function<void()>& operation,const char* why) {
    bool invalid=false;
    try{operation();}catch(const std::invalid_argument&){invalid=true;}
    check(invalid,why);
}
// Compare named scalar components, including the actual mapped UBO payload.
void checkPublication(const MaterialEntry& e,std::size_t slot,MaterialExecutionClass family,
                      std::uint32_t flags,float color,float emission,const vk::Image* albedo,
                      const vk::Image* owner,bool unlit=false) {
    const auto& frame=e.frames[slot];
    pbr::PackedMaterialUBO uploaded{};
    std::memcpy(&uploaded,frame.ubo->mapped(),sizeof(uploaded));
    check(scalarState(frame.publishedScalars)==scalarState(uploaded) &&
          scalarState(e.publishedScalars)==scalarState(uploaded),
          "published scalar mirror differs from uploaded payload");
    check(e.ubo==frame.ubo.get() && e.set==frame.set &&
          e.executionClass==family && frame.executionClass==family,
          "selected publication has wrong slot or execution class");
    check(e.publishedTextureFlags==flags && frame.publishedTextureFlags==flags &&
          static_cast<std::uint32_t>(uploaded.transmissionVolume.w)==flags,
          "published texture flags differ from uploaded payload");
    check(uploaded.baseColorFactor.x==color && uploaded.emissive.x==emission,
          "uploaded scalar values differ from expected material");
    check(uploaded.mraoUnlit.w==(unlit?1.0f:0.0f),"uploaded unlit intent differs from expected material");
    if(albedo)check(published.at(frame.set)[0].imageView==albedo->view(),"wrong albedo descriptor");
    check(frame.imageOwners[0].get()==owner,"wrong published albedo owner");
}
State selectedState(const MaterialEntry& e,std::size_t slot) {
    State state;const auto& frame=e.frames[slot];
    append(state,e.ubo);append(state,e.set);scalarState(state,e.publishedScalars);
    append(state,e.publishedTextureFlags);append(state,e.executionClass);
    append(state,frame.revision);scalarState(state,frame.publishedScalars);
    append(state,frame.publishedTextureFlags);append(state,frame.executionClass);
    for(const auto& owner:frame.imageOwners)append(state,owner.get());
    const auto* bytes=static_cast<const unsigned char*>(frame.ubo->mapped());
    state.insert(state.end(),bytes,bytes+frame.ubo->size());
    for(const auto& image:published.at(frame.set))imageState(state,image);
    return state;
}
void frozenPublication() {
    Fixture f(true);auto albedo=f.image();
    auto a=f.material;a.baseColorFactor.x=0.25f;a.emissiveFactor.x=0.125f;
    const auto h=f.library.createUniqueMaterial(a);
    f.library.beginFrame(0,0);
    const auto& e=f.library.getForDraw(h);
    checkPublication(e,0,MaterialExecutionClass::CorePbr,0u,0.25f,0.125f,nullptr,nullptr);
    const auto frozen=selectedState(e,0);
    auto b=a;b.unlit=true;b.sceneDepthWater=true;b.baseColorFactor.x=0.75f;b.emissiveFactor.x=0.5f;
    f.library.updateMaterial(h,b);
    check(e.key.executionClass==MaterialExecutionClass::OpaqueUnlit &&
          e.executionClass==MaterialExecutionClass::CorePbr,
          "scalar unlit edit changed frozen family or missed desired family");
    MaterialTextureInputs textures{};textures.albedo=albedo.get();
    f.library.updateMaterialTextures(h,textures);
    const MaterialImageBinding owned{pbr::kAlbedoBinding,albedo->descriptorInfo(),albedo};
    f.library.updateMaterialImageBindings(h,std::span(&owned,1));
    check(e.key.executionClass==MaterialExecutionClass::OpaqueUnlitTextured &&
          e.key.ubo.baseColorFactor.x==0.75f && e.imageOwners[0]==albedo,
          "desired material B did not advance");
    const auto revision=e.revision;auto before=effects;
    f.library.updateMaterial(h,b);
    f.library.updateMaterialImageBindings(h,std::span(&owned,1));
    check(e.revision==revision && effects==before,"identical scalar/native edits changed revision");
    const auto state=stateOf(e);
    auto bad=b;bad.baseColorFactor.x=std::numeric_limits<float>::quiet_NaN();
    rejected([&]{f.library.updateMaterial(h,bad);},"non-finite scalar admitted");
    auto invalid=owned;invalid.image.imageView=VK_NULL_HANDLE;
    rejected([&]{f.library.updateMaterialImageBindings(h,std::span(&invalid,1));},"invalid image admitted");
    check(stateOf(e)==state && effects==before,"invalid edits changed desired or published state");
    f.library.getForDraw(h);
    check(selectedState(e,0)==frozen,"frozen material publication changed");
    checkPublication(e,0,MaterialExecutionClass::CorePbr,0u,0.25f,0.125f,nullptr,nullptr);

    // Rejection releases this attempt's freeze; all B facts publish together.
    f.library.settleFrame(0);f.library.beginFrame(0,0);f.library.getForDraw(h);
    checkPublication(e,0,MaterialExecutionClass::OpaqueUnlitTextured,96u,0.75f,0.5f,albedo.get(),albedo.get(),true);
    f.library.settleFrame(9);
    bool busy=false;try{f.library.beginFrame(0,8);}catch(const std::logic_error&){busy=true;}
    check(busy,"accepted slot reused before completion");
    f.library.beginFrame(1,8);
    checkPublication(e,1,MaterialExecutionClass::CorePbr,0u,0.25f,0.125f,nullptr,nullptr);
    f.library.getForDraw(h);
    checkPublication(e,1,MaterialExecutionClass::OpaqueUnlitTextured,96u,0.75f,0.5f,albedo.get(),albedo.get(),true);
    f.library.settleFrame(0);
    f.library.beginFrame(0,9);before=effects;f.library.getForDraw(h);
    check(effects==before,"matching revision caused UBO or descriptor writes");
    checkPublication(e,0,MaterialExecutionClass::OpaqueUnlitTextured,96u,0.75f,0.5f,albedo.get(),albedo.get(),true);
    f.library.settleFrame(0);f.library.releaseMaterial(h);
    auto c=f.material;c.baseColorFactor.x=0.375f;c.emissiveFactor.x=0.25f;
    const auto reused=f.library.createUniqueMaterial(c);
    check(reused==h,"completed material handle was not reused");
    checkPublication(e,0,MaterialExecutionClass::CorePbr,0u,0.375f,0.25f,nullptr,nullptr);
    for(const auto& frame:e.frames){
        pbr::PackedMaterialUBO uploaded{};
        std::memcpy(&uploaded,frame.ubo->mapped(),sizeof(uploaded));
        check(uploaded.baseColorFactor.x==0.375f && uploaded.emissive.x==0.25f &&
              uploaded.transmissionVolume.w==0.0f && frame.publishedTextureFlags==0u &&
              scalarState(frame.publishedScalars)==scalarState(uploaded) &&
              frame.executionClass==MaterialExecutionClass::CorePbr &&
              std::none_of(frame.imageOwners.begin(),frame.imageOwners.end(),
                           [](const auto& owner){return static_cast<bool>(owner);}) &&
              published.at(frame.set)[0].imageView!=albedo->view(),
              "handle reuse exposed a stale frame backing");
    }
    for(std::size_t slot=0;slot<2;++slot){
        // Both slots are idle after completion 9; standalone access is caller-qualified.
        const auto& fresh=f.library.getForDraw(reused,static_cast<std::uint32_t>(slot));
        checkPublication(fresh,slot,MaterialExecutionClass::CorePbr,0u,0.375f,0.25f,nullptr,nullptr);
        check(published.at(fresh.set)[0].imageView!=albedo->view(),"reused descriptor retained old albedo");
    }
    c.baseColorFactor.x=0.625f;f.library.updateMaterial(reused,c);
    const auto& fallback=f.library.getForDraw(reused,999);
    checkPublication(fallback,0,MaterialExecutionClass::CorePbr,0u,0.625f,0.25f,nullptr,nullptr);
}
void executionEdits() {
    Fixture f(true);auto image=f.image();const auto h=f.library.createUniqueMaterial(f.material);
    f.library.beginFrame(0,0);const auto& e=f.library.getForDraw(h);
    MaterialTextureInputs textures{};textures.specular=image.get();
    f.library.updateMaterialTextures(h,textures);
    check(e.key.executionClass==MaterialExecutionClass::ExtendedPbr &&
          e.executionClass==MaterialExecutionClass::CorePbr,"pointer specular changed frozen family or missed extension");
    const auto rev=e.revision;f.library.updateMaterialTextures(h,textures);
    check(e.revision==rev,"identical pointer edit changed revision");
    f.library.settleFrame(0);f.library.beginFrame(0,0);f.library.getForDraw(h);
    checkPublication(e,0,MaterialExecutionClass::ExtendedPbr,2048u,1.0f,0.0f,nullptr,nullptr);
    check(published.at(e.set)[6].imageView==image->view(),"pointer specular descriptor missing");
    f.library.settleFrame(0);textures={};f.library.updateMaterialTextures(h,textures);
    check(e.key.executionClass==MaterialExecutionClass::CorePbr,"removing pointer specular retained extension");
    const MaterialImageBinding native{pbr::kSpecularBinding,image->descriptorInfo(),image};
    f.library.updateMaterialImageBindings(h,std::span(&native,1));
    auto edited=f.material;edited.baseColorFactor.x=0.5f;f.library.updateMaterial(h,edited);
    check(e.key.executionClass==MaterialExecutionClass::ExtendedPbr,"scalar edit lost native specular requirement");
    f.library.beginFrame(1,0);f.library.getForDraw(h);
    checkPublication(e,1,MaterialExecutionClass::ExtendedPbr,2048u,0.5f,0.0f,nullptr,nullptr);
    check(e.frames[1].imageOwners[6]==image && published.at(e.set)[6].imageView==image->view(),
          "native specular descriptor or owner missing");
    f.library.settleFrame(0);
}
void creationAndCache() {
    for(std::size_t slot=0;slot<slots.size();++slot)for(unsigned fault=0;fault<3;++fault){
        Fixture f;auto bad=f.image(fault);MaterialTextureInputs inputs{};inputs.*slots[slot].field=bad.get();
        auto before=effects;
        rejected([&]{f.library.createMaterial(f.material,inputs);},"invalid pointer image admitted");
        check(f.library.count()==0 && effects==before,"invalid creation consumed slot/native work");
        const auto base=f.library.createMaterial(f.material);
        const auto spare=f.library.createUniqueMaterial(f.material);f.library.releaseMaterial(spare);
        const auto state=stateOf(f.library.get(base));before=effects;
        rejected([&]{f.library.createMaterial(f.material,inputs);},"invalid pointer image admitted");
        check(stateOf(f.library.get(base))==state && effects==before && f.library.count()==2,
              "invalid creation changed live state");
        check(f.library.createUniqueMaterial(f.material)==spare,"invalid creation consumed reusable slot");
    }
    // Fault injection only: reconstruct an Image at the same address to keep an
    // existing pointer cache key while changing its controlled allocation facts.
    // Real Image has immutable allocation facts; this tests admission ordering.
    for(std::size_t slot=0;slot<slots.size();++slot)for(unsigned fault=0;fault<3;++fault){
        Fixture f;auto image=f.image();MaterialTextureInputs inputs{};inputs.*slots[slot].field=image.get();
        const auto h=f.library.createMaterial(f.material,inputs);
        check(f.library.get(h).key.textures[slot]==image.get(),"canonical texture slot mapping changed");
        const auto snapshot=stateOf(f.library.get(h));
        vk::Image::CreateInfo info{};info.format=VK_FORMAT_R8G8B8A8_UNORM;
        if(fault==1)info.usage=VK_IMAGE_USAGE_STORAGE_BIT;
        if(fault==2)info.depth=2;
        std::destroy_at(image.get());std::construct_at(image.get(),fault==0?f.foreign:f.context,info);
        const auto before=effects;
        rejected([&]{f.library.createMaterial(f.material,inputs);},"invalid cache-key image admitted");
        check(stateOf(f.library.get(h))==snapshot && effects==before && f.library.count()==1,
              "invalid cache hit changed references or state");
    }
}
void editsAndFreeze() {
    for(std::size_t slot=0;slot<slots.size();++slot)for(unsigned fault=0;fault<3;++fault)
        for(bool ownedInitially:{false,true}){
        Fixture f;auto old=f.image(),good=f.image(),bad=f.image(fault);
        MaterialTextureInputs original{};original.*slots[slot].field=old.get();
        const auto h=f.library.createMaterial(f.material,original);
        if(ownedInitially){
            const MaterialImageBinding initial{slots[slot].binding,old->descriptorInfo(),old};
            f.library.updateMaterialImageBindings(h,std::span(&initial,1));
        }
        f.library.beginFrame(0,0);const auto& entry=f.library.getForDraw(h);
        const auto beforeState=stateOf(entry);auto before=effects;
        auto replacement=original;replacement.*slots[slot].field=bad.get();
        rejected([&]{f.library.updateMaterialTextures(h,replacement);},"invalid replacement image admitted");
        check(stateOf(entry)==beforeState && effects==before,"pointer rejection changed desired/frozen state");
        const auto other=(slot+1)%slots.size();
        const std::array mixed{
            MaterialImageBinding{slots[other].binding,good->descriptorInfo(),good},
            MaterialImageBinding{slots[slot].binding,bad->descriptorInfo(),bad}};
        rejected([&]{f.library.updateMaterialImageBindings(h,mixed);},"invalid owned image admitted");
        check(stateOf(entry)==beforeState && effects==before,"mixed edit changed desired/frozen state");
        const auto alias=f.library.createMaterial(f.material,original);
        check(ownedInitially ? (alias!=h && entry.refCount==1) : (alias==h && entry.refCount==2),
              "rejected edit changed cache membership");
        f.library.releaseMaterial(alias);

        // Successful desired edits stay separate from the already selected frame.
        const auto frozenSet=entry.frames[0].set;
        const auto frozen=published.at(frozenSet);
        const auto frozenRevision=entry.frames[0].revision;
        const MaterialImageBinding valid{slots[slot].binding,good->descriptorInfo(),good};
        f.library.updateMaterialImageBindings(h,std::span(&valid,1));
        check(entry.imageOwners[slot]==good && entry.revision==frozenRevision+1,
              "valid owned edit did not update desired state");
        check(entry.frames[0].imageOwners[slot].get()==(ownedInitially?old.get():nullptr) &&
              entry.frames[0].revision==frozenRevision,
              "valid edit changed frozen owners/revision");
        f.library.getForDraw(h);
        check(published.at(frozenSet)[slot].imageView==frozen[slot].imageView,
              "valid edit changed frozen descriptor");
        f.library.settleFrame(1);f.library.beginFrame(0,1);f.library.getForDraw(h);
        check(entry.frames[0].imageOwners[slot]==good &&
              published.at(frozenSet)[slot].imageView==good->view(),"next frame missed desired owned edit");
        f.library.settleFrame(2);
        const MaterialImageBinding raw{slots[slot].binding,old->descriptorInfo(),{}};
        f.library.updateMaterialImageBindings(h,std::span(&raw,1));
        check(!entry.imageOwners[slot] && entry.images[slot].imageView==old->view(),
              "caller-attested raw binding changed");
        f.library.updateMaterialTextures(h,original);
        check(entry.pointerKeyComplete && !entry.imageOwners[slot] &&
              entry.images[slot].imageView==old->view(),"valid pointer replacement changed");
    }
}
void materialFlagSemantics() {
    using namespace mgfx::pbr;
    Fixture f;
    auto albedo=f.image(), normal=f.image(), mrao=f.image(), replacement=f.image(), world=f.image();
    MaterialTextureInputs inputs{}; inputs.albedo=albedo.get();
    // Literal shader-visible words catch accidental reassignment as well as
    // incorrect producer behavior. The shader includes the same ABI header.
    static_assert(kMaterialTextureFlagAlbedo == 64u);
    static_assert((kMaterialTextureFlagNormal | kMaterialTextureFlagNormalMean) == 5u);
    static_assert((kMaterialTextureFlagMrao | kMaterialTextureFlagOcclusion |
                   kMaterialTextureFlagOcclusionSharesMrao) == 8388992u);
    static_assert(kMaterialFlagSceneDepthWater == 32u);
    const auto aliasNormal = kMaterialTextureFlagOcclusionSharesMrao | kMaterialTextureFlagNormal;
    check(decodeMaterialFlags(static_cast<float>(aliasNormal)) == aliasNormal,
          "shader decoder changed low bit alongside alias");
    check(decodeMaterialFlags(static_cast<float>(0xffffffu)) == 0xffffffu,
          "shader decoder changed maximum material word");
    auto h=f.library.createMaterial(f.material,inputs);
    auto flags=[&]{return static_cast<std::uint32_t>(f.library.get(h).key.ubo.transmissionVolume.w);};
    check(flags()==kMaterialTextureFlagAlbedo,"albedo-only flags");
    f.material.sceneDepthWater=true;f.library.updateMaterial(h,f.material);
    check(flags()==(kMaterialFlagSceneDepthWater|kMaterialTextureFlagAlbedo),"albedo/water flags");
    f.library.beginFrame(0,0);
    const auto& publishedEntry=f.library.getForDraw(h);
    const auto* uploaded=static_cast<const PackedMaterialUBO*>(publishedEntry.ubo->mapped());
    check(static_cast<std::uint32_t>(uploaded->transmissionVolume.w)==flags(),"published material flags");
    f.library.settleFrame(1);
    inputs.albedo=nullptr;inputs.normal=normal.get();inputs.normalEncoding=NormalMapEncoding::Rgba8Mean;
    inputs.mrao=mrao.get();inputs.occlusion=mrao.get();inputs.mraoAlpha=MraoAlphaMeaning::Wetness;
    inputs.height=world.get();inputs.heightMeaning=HeightMapMeaning::WorldWetness;
    f.library.updateMaterialTextures(h,inputs);
    const auto authored=kMaterialTextureFlagNormal|kMaterialTextureFlagNormalMean|
        kMaterialTextureFlagMrao|kMaterialTextureFlagOcclusion|kMaterialTextureFlagOcclusionSharesMrao|
        kMaterialTextureFlagMraoAlphaWetness|kMaterialTextureFlagWorldWetness;
    check(flags()==(authored|kMaterialFlagSceneDepthWater),"replacement texture meanings/alias");
    f.material.sceneDepthWater=false;f.library.updateMaterial(h,f.material);
    check(flags()==authored,"material update preserves texture meanings");
    MaterialImageBinding edit{kOcclusionBinding,replacement->descriptorInfo(),replacement};
    f.library.updateMaterialImageBindings(h,std::span(&edit,1));
    check(flags()==(authored & ~kMaterialTextureFlagOcclusionSharesMrao),"native replacement clears stale alias");
    edit.image=mrao->descriptorInfo();edit.owner=mrao;
    f.library.updateMaterialImageBindings(h,std::span(&edit,1));
    check(flags()==authored,"native replacement restores alias");
    const std::array edits{MaterialImageBinding{kMraoBinding,replacement->descriptorInfo(),replacement,
                               NormalMapEncoding::Direction,MraoAlphaMeaning::Unused},
                           MaterialImageBinding{kOcclusionBinding,replacement->descriptorInfo(),replacement}};
    f.library.updateMaterialImageBindings(h,edits);
    check(flags()==(authored & ~kMaterialTextureFlagMraoAlphaWetness),"batch alias and wetness update");
    inputs={}; f.library.updateMaterialTextures(h,inputs);
    check(flags()==0u,"empty replacement clears texture meanings");
}
void controls() {
    Fixture f;
    const auto h=f.library.createMaterial(f.material);
    const auto same=f.library.createMaterial(f.material);
    check(h==same && f.library.get(h).refCount==2,"valid stub cache sharing changed");
    for(const auto& image:f.library.get(h).images)
        check(image.imageView && image.sampler,"null texture did not resolve a stub");
    auto image=f.image();
    const auto state=stateOf(f.library.get(h));const auto before=effects;
    MaterialImageBinding mismatch{pbr::kAlbedoBinding,image->descriptorInfo(),image};
    mismatch.image.imageView=reinterpret_cast<VkImageView>(std::uintptr_t{1});
    rejected([&]{f.library.updateMaterialImageBindings(h,std::span(&mismatch,1));},"descriptor mismatch admitted");
    check(stateOf(f.library.get(h))==state && effects==before,"descriptor mismatch changed state");
}

void terrainSnapshots() {
    Fixture f;
    const auto h = f.library.createUniqueMaterial(f.material);
    std::array<std::shared_ptr<vk::Image>, 12> images;
    std::array<MaterialImageBinding, 12> bindings{};
    for (std::size_t i = 0; i < images.size(); ++i) {
        images[i] = f.image();
        bindings[i].binding = slots[i].binding;
        bindings[i].image = images[i]->descriptorInfo();
        bindings[i].owner = images[i];
        if (i == 1 || (i >= 3 && (i - 3) % 3 == 1))
            bindings[i].normalEncoding = NormalMapEncoding::Rgba8Mean;
        if (i >= 3) bindings[i].terrainLayer = static_cast<TerrainLayerRole>(i - 2);
    }
    auto bad = bindings[4];
    bad.normalEncoding = NormalMapEncoding::Direction;
    const auto before = stateOf(f.library.get(h));
    rejected([&] { f.library.updateMaterialImageBindings(h, std::span(&bad, 1)); },
             "terrain direction normal admitted");
    check(stateOf(f.library.get(h)) == before, "bad terrain edit mutated material");
    f.library.updateMaterialImageBindings(h, std::span(bindings).first(4));
    f.library.beginFrame(0, 0);
    const auto& first = f.library.getForDraw(h);
    check(first.hasTerrainLayerBindings && !first.terrainLayersComplete &&
          first.executionClass == MaterialExecutionClass::ExtendedPbr,
          "partial terrain snapshot not isolated");
    f.library.updateMaterialImageBindings(h, std::span(bindings).subspan(4));
    check(f.library.hasTerrainLayers(h) && !first.terrainLayersComplete,
          "desired terrain changed frozen slot");
    f.library.settleFrame(1);
    f.library.beginFrame(1, 0);
    const auto& ready = f.library.getForDraw(h);
    check(ready.terrainLayersComplete && ready.hasTerrainLayerBindings &&
          ready.executionClass == MaterialExecutionClass::ExtendedPbr,
          "complete terrain snapshot not admitted");
    auto replacement = bindings[4];
    replacement.terrainLayer = TerrainLayerRole::None;
    replacement.normalEncoding = NormalMapEncoding::Direction;
    f.library.updateMaterialImageBindings(h, std::span(&replacement, 1));
    check(!f.library.hasTerrainLayers(h) && ready.terrainLayersComplete &&
          ready.frames[1].imageOwners[4] == images[4],
          "replacement changed accepted frame snapshot");
    f.library.settleFrame(2);
    f.library.beginFrame(0, 1);
    const auto& partial = f.library.getForDraw(h);
    check(!partial.terrainLayersComplete && partial.hasTerrainLayerBindings &&
          partial.executionClass == MaterialExecutionClass::ExtendedPbr,
          "replaced role retained terrain readiness");
    f.library.settleFrame(3);
    f.library.updateMaterialImageBindings(h, std::span(&bindings[4], 1));
    check(f.library.hasTerrainLayers(h), "terrain role restoration failed");
    auto material = f.material;
    material.alphaMode = pbr::AlphaMode::Mask;
    material.alphaCutoff = 0.5f;
    f.library.updateMaterial(h, material);
    check(!f.library.hasTerrainLayers(h), "masked terrain admitted");
    material = f.material; material.clearcoatFactor = 1.0f;
    f.library.updateMaterial(h, material);
    check(!f.library.hasTerrainLayers(h), "unsupported terrain lobe admitted");
    f.library.updateMaterial(h, f.material);
    auto badLayout = bindings[0]; badLayout.image.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    f.library.updateMaterialImageBindings(h, std::span(&badLayout, 1));
    check(!f.library.hasTerrainLayers(h), "terrain with incompatible layout admitted");
    f.library.updateMaterialImageBindings(h, std::span(&bindings[0], 1));
    check(f.library.hasTerrainLayers(h), "terrain layout restoration failed");
    auto nonlinearMrao = bindings[2];
    nonlinearMrao.owner = f.image(4);
    nonlinearMrao.image = nonlinearMrao.owner->descriptorInfo();
    f.library.updateMaterialImageBindings(h, std::span(&nonlinearMrao, 1));
    check(!f.library.hasTerrainLayers(h), "sRGB soil MRAO admitted as linear data");
    f.library.updateMaterialImageBindings(h, std::span(&bindings[2], 1));
    check(f.library.hasTerrainLayers(h), "linear soil MRAO restoration failed");
    auto wetImage = f.image();
    MaterialImageBinding wet{pbr::kHeightBinding,wetImage->descriptorInfo(),wetImage};
    wet.heightMeaning=HeightMapMeaning::WorldWetness;
    f.library.updateMaterialImageBindings(h,std::span(&wet,1));
    check(f.library.hasTerrainLayers(h), "owned world wetness must coexist with terrain layers");
    f.library.beginFrame(1,3);
    const auto& wetReady=f.library.getForDraw(h);
    check(wetReady.terrainLayersComplete && wetReady.frames[1].imageOwners.back()==wetImage,
          "terrain wetness publication lost readiness or owner");
    wet.image.imageLayout=VK_IMAGE_LAYOUT_GENERAL;
    f.library.updateMaterialImageBindings(h,std::span(&wet,1));
    check(!f.library.hasTerrainLayers(h) && wetReady.terrainLayersComplete,
          "invalid wetness layout must reject desired terrain without mutating frozen terrain");
    wet.image=wetImage->descriptorInfo();wet.owner.reset();
    f.library.updateMaterialImageBindings(h,std::span(&wet,1));
    check(!f.library.hasTerrainLayers(h), "borrowed terrain wetness admitted");
    wet.owner=wetImage;wet.heightMeaning=HeightMapMeaning::Parallax;
    f.library.updateMaterialImageBindings(h,std::span(&wet,1));
    check(!f.library.hasTerrainLayers(h), "parallax must remain excluded from terrain layers");
    wet.heightMeaning=HeightMapMeaning::WorldWetness;
    f.library.updateMaterialImageBindings(h,std::span(&wet,1));
    check(f.library.hasTerrainLayers(h), "world wetness meaning restoration failed");
    f.library.settleFrame(4);
}
}
int main() try {
    frozenPublication();executionEdits();creationAndCache();editsAndFreeze();controls();materialFlagSemantics();terrainSnapshots();
    std::cout<<checks<<" material-image admission checks passed\n";
    return 0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
