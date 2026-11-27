// Device-free integration of decoded and prepared texture adoption and material publication.
#include "../src/scene_adopt/TextureAdoptionPlan.h"
#include "../src/scene_adopt/MaterialClassifier.h"
#include "../src/scene_adopt/AdoptionJobWindow.h"
#include "../src/scene_adopt/ScenePayloadAdmission.h"
#include "../src/scene_adopt/AdoptionTransaction.h"
#include "../src/scene_adopt/StaticBatchZoner.h"
#include "mgfx/TransferAcquireQueue.h"
#include "mgfx/RenderQuality.h"
#include "mgfx/core/TaskGraph.h"
#include "mgfx/core/Sha256.h"
#include "mgfx/scene/TextureDecode.h"
#include "mgfx/scene/EmbeddedImageStore.h"
#include "mgfx/scene/EmbeddedSceneSourcesGuard.h"
#include "mgfx/vk/AsyncUploader.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Image.h"
#include "mgfx/vk/Mesh.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <future>
#include <iostream>
#include <map>
#include <mutex>
#include <stdexcept>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace mgfx;
template<class H> H native(void* p) { return reinterpret_cast<H>(p); }
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }
struct Upload {
    const vk::Image* image;
    std::vector<std::uint8_t> bytes;
    std::vector<vk::ImageUploadRegion> regions;
    VkPipelineStageFlags2 stage;
    VkAccessFlags2 access;
};
struct BufferUpload {
    const vk::Buffer* buffer;
    std::vector<std::uint8_t> bytes;
    VkPipelineStageFlags2 stage;
    VkAccessFlags2 access;
};
struct MixedStageControl {
    std::promise<void> imageEntered, meshEntered, meshStage, staticStage;
    std::promise<void> releaseImage, releaseMesh;
    std::shared_future<void> imageGate=releaseImage.get_future().share();
    std::shared_future<void> meshGate=releaseMesh.get_future().share();
    std::atomic<bool> imageFinished{false}, meshFinished{false};
    std::atomic<bool> earlyMesh{false}, earlyStatic{false};
    std::vector<BufferUpload> bufferUploads;
};
std::atomic<MixedStageControl*> mixedControl{nullptr};
thread_local bool constructingMesh=false;
std::mutex captureMutex;
std::vector<Upload> uploads;
std::map<const vk::Image*, vk::Image::CreateInfo> imageInfos;
using Descriptors = std::array<VkDescriptorImageInfo, pbr::kImplementedMaterialTextureSamplerCount>;
std::map<VkDescriptorSet, Descriptors> descriptors;
std::map<VkDescriptorSet, VkDescriptorBufferInfo> scalarDescriptors;
std::uintptr_t nextSet = 0;
}

// Native boundaries only; actual image getters, task scheduling and material code run.
namespace mgfx::vk {
Image::Image(Context& ctx, const CreateInfo& info) : m_ctx(&ctx), m_info(info) {
    m_image=::native<VkImage>(this); m_view=::native<VkImageView>(this);
    m_sampler=::native<VkSampler>(this);
    m_mipLevels=info.explicitMipLevels ? info.explicitMipLevels : 1;
    SamplerState sampler{};
    sampler.magFilter=info.magFilter; sampler.minFilter=info.minFilter;
    sampler.mipmapMode=info.mipmapMode; sampler.addressU=info.addressU;
    sampler.addressV=info.addressV; sampler.addressW=info.addressW;
    sampler.anisotropyEnabled=info.maxAnisotropy>0.0f;
    sampler.maxAnisotropy=sampler.anisotropyEnabled ? info.maxAnisotropy : 1.0f;
    sampler.maxLod=info.maxLod;
    m_samplerState=sampler;
    std::lock_guard lock(captureMutex); imageInfos[this]=info;
}
Image::~Image() { std::lock_guard lock(captureMutex); imageInfos.erase(this); }
void Image::uploadStaged(const void*, VkDeviceSize) {}
AsyncUploader::AsyncUploader(const Context& ctx,const AsyncUploaderConfig& cfg) : m_ctx(ctx),m_cfg(cfg) {}
AsyncUploader::~AsyncUploader() = default;
void AsyncUploader::uploadImageRegions(const Image& image,const void* data,std::size_t size,
    std::span<const ImageUploadRegion> regions,VkPipelineStageFlags2 stage,VkAccessFlags2 access) {
    const auto* bytes=static_cast<const std::uint8_t*>(data);
    { std::lock_guard lock(captureMutex);
      uploads.push_back({&image,{bytes,bytes+size},{regions.begin(),regions.end()},stage,access}); }
    if(auto* control=mixedControl.load()) {
        control->imageEntered.set_value();
        if(control->imageGate.wait_for(std::chrono::seconds(10))!=std::future_status::ready)
            throw std::runtime_error("mixed texture gate timed out");
        control->imageFinished=true;
    }
}
Buffer::Buffer(Context& ctx,VkDeviceSize size,VkBufferUsageFlags usage,BufferLocation location,bool)
    : m_ctx(&ctx),m_buffer(::native<VkBuffer>(this)),m_size(size),m_usage(usage),m_location(location) {
    if(auto* control=mixedControl.load(); control && location==BufferLocation::DeviceLocal &&
       !constructingMesh && !control->meshFinished.load()) control->earlyStatic=true;
    m_mapped=std::calloc(1,size); if(!m_mapped)throw std::bad_alloc();
}
Buffer::~Buffer() { std::free(m_mapped); }
Mesh::Mesh(Context& ctx,const Vertex*,std::size_t vertexCount,const std::uint32_t*,
           std::size_t indexCount,bool async,std::vector<MeshChunk> chunks)
    : m_vertexCount(static_cast<std::uint32_t>(vertexCount)),
      m_indexCount(static_cast<std::uint32_t>(indexCount)),
      m_bounds{math::vec3(0),1.0f},m_chunks(std::move(chunks)) {
    check(async,"mixed fixture expected asynchronous mesh construction");
    if(auto* control=mixedControl.load(); control && !control->imageFinished.load())
        control->earlyMesh=true;
    struct MeshConstructionScope {
        MeshConstructionScope() { constructingMesh=true; }
        ~MeshConstructionScope() { constructingMesh=false; }
    } scope;
    m_vbo=std::make_shared<Buffer>(ctx,vertexCount*sizeof(Vertex),
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,BufferLocation::DeviceLocal);
    m_ibo=std::make_shared<Buffer>(ctx,indexCount*sizeof(std::uint32_t),
        VK_BUFFER_USAGE_INDEX_BUFFER_BIT,BufferLocation::DeviceLocal);
}
void AsyncUploader::uploadBuffer(const Buffer& buffer,std::size_t offset,std::size_t size,
    const void* data,VkPipelineStageFlags2 stage,VkAccessFlags2 access) {
    auto* control=mixedControl.load();
    check(control && offset==0 && size==buffer.size(),"unexpected mixed buffer upload");
    const bool vertex=(buffer.usage() & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)!=0 &&
                      access==scene_adopt::kMeshConsumerAccess;
    const bool index=(buffer.usage() & VK_BUFFER_USAGE_INDEX_BUFFER_BIT)!=0;
    if(vertex) {
        control->meshEntered.set_value();
        if(control->meshGate.wait_for(std::chrono::seconds(10))!=std::future_status::ready)
            throw std::runtime_error("mixed mesh gate timed out");
    }
    const auto* bytes=static_cast<const std::uint8_t*>(data);
    { std::lock_guard lock(captureMutex);
      control->bufferUploads.push_back({&buffer,{bytes,bytes+size},stage,access}); }
    if(index) control->meshFinished=true;
}
void Buffer::write(const void* data,VkDeviceSize size,VkDeviceSize offset) {
    if(offset>m_size || size>m_size-offset)throw std::out_of_range("buffer write");
    std::memcpy(static_cast<std::uint8_t*>(m_mapped)+offset,data,size);
}
DescriptorAllocator::DescriptorAllocator(Context& ctx,std::uint32_t,const std::vector<VkDescriptorPoolSize>&)
    : m_ctx(&ctx) {}
DescriptorAllocator::~DescriptorAllocator() = default;
VkDescriptorSet DescriptorAllocator::allocate(VkDescriptorSetLayout) {
    return reinterpret_cast<VkDescriptorSet>(++nextSet);
}
void DescriptorAllocator::free(VkDescriptorSet set) noexcept {
    descriptors.erase(set); scalarDescriptors.erase(set);
}
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice,std::uint32_t count,
    const VkWriteDescriptorSet* writes,std::uint32_t copies,const VkCopyDescriptorSet*) {
    check(copies==0 && count==1+pbr::kImplementedMaterialTextureSamplerCount,
          "unexpected descriptor count");
    const auto set=writes[0].dstSet;
    auto& result=descriptors[set];
    std::array<bool,1+pbr::kImplementedMaterialTextureSamplerCount> seen{};
    for(std::uint32_t i=0;i<count;++i) {
        const auto& write=writes[i];
        check(write.dstSet==set && write.descriptorCount==1 && write.dstArrayElement==0 &&
              write.dstBinding<seen.size(),"invalid descriptor destination");
        check(!seen[write.dstBinding],"duplicate descriptor binding");
        seen[write.dstBinding]=true;
        if(write.dstBinding==pbr::kMaterialScalarsBinding) {
            check(write.descriptorType==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER && write.pBufferInfo,
                  "invalid material scalar descriptor");
            scalarDescriptors[set]=*write.pBufferInfo;
        } else {
            check(write.descriptorType==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && write.pImageInfo,
                  "invalid material image descriptor");
            result[write.dstBinding-1]=*write.pImageInfo;
        }
    }
}

namespace {
using namespace mgfx;
using Cache=scene_adopt::TextureCachePublicationGuard::Cache;
struct Fixture {
    vk::Context context;
    vk::DescriptorAllocator allocator{context,32,{}};
    MaterialLibrary library{&context,&allocator,{8,VK_NULL_HANDLE,2,false,false,false,false}};
    vk::AsyncUploader uploader{context};
    core::TaskGraph graph{2};
    Cache cache;
    Fixture() { context.dev.physicalProps.limits.maxImageDimension2D=4096; }
};
scene_adopt::TextureAdoptionState prepare(Fixture& f,const scene::Scene& source,
                                           scene::SceneHandle& handle, bool adoptNormalMeanMips=true,
                                           std::span<const scene::ImageProbe> probes={},
                                           std::uint32_t maxJobs=4) {
    scene_adopt::AdoptionJobWindow jobs{maxJobs,1024,4096};
    scene_adopt::TextureAdoptionState state;
    std::exception_ptr error;
    try {
        state=scene_adopt::prepareCandidateTextures(source,f.context,f.graph,f.uploader,
            QualityTier::High,{1024,4096,adoptNormalMeanMips},f.cache,handle,jobs,probes);
    } catch(...) { error=std::current_exception(); }
    // The host uploader copies synchronously; wait for worker wrappers before
    // releasing the futures and any borrowed fixture resources.
    f.graph.waitAll();
    jobs.drain();
    if(!error)error=jobs.failure();
    if(error)std::rethrow_exception(error);
    return state;
}
std::shared_ptr<const scene::TexturePayload> payload(scene::TextureNormalEncoding encoding) {
    return std::make_shared<scene::TexturePayload>(scene::TexturePayload::fromPreparedMipData(
        scene::TexturePayloadFormat::Rgba8Unorm,scene::TextureSource::Role::Normal,2,2,
        {242,128,185,255,13,128,185,255,242,128,185,255,13,128,185,255,128,128,185,255},
        {{0,2,2,0,16},{1,1,1,16,4}},encoding));
}
scene::TextureSource source(const std::shared_ptr<const scene::TexturePayload>& p) {
    scene::TextureSource s{};
    s.role=scene::TextureSource::Role::Normal; s.sRGB=false;
    s.wrapU=scene::TextureSource::Wrap::ClampToEdge;
    s.wrapV=scene::TextureSource::Wrap::MirrorRepeat;
    s.mag=scene::TextureSource::Filter::Nearest;
    s.min=scene::TextureSource::Filter::Linear;
    s.mip=scene::TextureSource::MipFilter::Linear;
    s.preparedPayload=p; s.verifiedContentSha256=std::string(p->contentSha256());
    return s;
}
void validateUpload(const Upload& u,const scene::TexturePayload& p,const vk::Image& image,
                    const vk::Context& context) {
    check(u.image==&image && u.bytes==std::vector<std::uint8_t>(p.bytes().begin(),p.bytes().end()),
          "prepared upload bytes or destination differ");
    check(u.stage==scene_adopt::kTextureConsumerStage && u.access==scene_adopt::kTextureConsumerAccess,
          "prepared upload consumer scope differs");
    check(u.regions.size()==p.mips().size(),"prepared upload region count differs");
    for(std::size_t i=0;i<u.regions.size();++i) {
        const auto& r=u.regions[i]; const auto& m=p.mips()[i];
        check(r.dataOffset==m.offset && r.dataSize==m.size && r.mipLevel==m.level &&
              r.extent.width==m.width && r.extent.height==m.height && r.extent.depth==1 &&
              r.baseArrayLayer==0 && r.layerCount==1,"prepared upload region differs");
    }
    const auto& info=imageInfos.at(&image);
    check(image.belongsTo(context) && image.width()==2 && image.height()==2 && image.depth()==1 &&
          image.format()==VK_FORMAT_R8G8B8A8_UNORM && image.mipLevels()==2 &&
          image.usage()==(VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT) &&
          !info.generateMips && info.explicitMipLevels==2,"prepared image allocation differs");
    const auto* sampler=image.samplerState();
    check(sampler && sampler->magFilter==VK_FILTER_NEAREST && sampler->minFilter==VK_FILTER_LINEAR &&
          sampler->mipmapMode==VK_SAMPLER_MIPMAP_MODE_LINEAR &&
          sampler->addressU==VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE &&
          sampler->addressV==VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT &&
          sampler->addressW==VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE && !sampler->anisotropyEnabled,
          "prepared image sampler differs");
}
void assertMaterial(Fixture& f,scene::SceneHandle& h,std::size_t index,std::uint32_t expected,
                    const vk::Image* base,const vk::Image* coat) {
    const auto& entry=f.library.getForDraw(h.materials[index]);
    pbr::PackedMaterialUBO packed{}; std::memcpy(&packed,entry.ubo->mapped(),sizeof(packed));
    const auto& scalar=scalarDescriptors.at(entry.set);
    check(scalar.buffer==entry.ubo->handle() && scalar.offset==0 && scalar.range==sizeof(packed),
          "published scalar descriptor differs");
    check(static_cast<std::uint32_t>(packed.transmissionVolume.w)==expected &&
          entry.publishedTextureFlags==expected,"base/coat published flags differ");
    const auto& d=descriptors.at(entry.set);
    if(base)check(d[pbr::kNormalBinding-1].imageView==base->view() &&
                  d[pbr::kNormalBinding-1].sampler==base->sampler(),"base normal descriptor differs");
    if(coat)check(d[pbr::kClearcoatNormalBinding-1].imageView==coat->view() &&
                  d[pbr::kClearcoatNormalBinding-1].sampler==coat->sampler(),"coat normal descriptor differs");
    if(!base && coat)check(d[pbr::kNormalBinding-1].imageView!=coat->view(),"missing base normal descriptor differs");
    if(!coat && base)check(d[pbr::kClearcoatNormalBinding-1].imageView!=base->view(),"missing coat normal descriptor differs");
}

void mixedStageAdoption() {
    using namespace std::chrono_literals;
    Fixture f;
    const auto prepared=payload(scene::TextureNormalEncoding::Rgba8Mean);
    scene::Scene input;
    input.textures={source(prepared)};
    input.materials.resize(1); input.materials[0].normal=0;
    input.meshes.resize(1);
    auto& mesh=input.meshes[0];
    mesh.vertices.resize(3); mesh.indices={0,1,2};
    mesh.vertices[0].position={0,0,0}; mesh.vertices[1].position={1,0,0};
    mesh.vertices[2].position={0,1,0};
    input.objects.resize(1); input.objects[0].mesh=0; input.objects[0].material=0;
    input.objects[0].transform[3]={3,2,1,1};
    input.objects[0].baseColorTint={0.25f,0.5f,0.75f,1};
    scene::SceneHandle handle;
    scene_adopt::TextureAdoptionState textureState;
    scene_adopt::AdoptionJobWindow jobs{1,1024,4096};
    MixedStageControl control;
    auto imageEntered=control.imageEntered.get_future();
    auto meshEntered=control.meshEntered.get_future();
    auto meshStage=control.meshStage.get_future();
    auto staticStage=control.staticStage.get_future();
    uploads.clear();
    mixedControl.store(&control);
    std::future<void> owner;
    try {
        owner=std::async(std::launch::async,[&] {
            std::exception_ptr error;
            try {
                textureState=scene_adopt::prepareCandidateTextures(
                    input,f.context,f.graph,f.uploader,QualityTier::High,
                    {1024,4096,true},f.cache,handle,jobs);
                control.meshStage.set_value();
                scene_adopt::prepareCandidateMeshes(input,f.context,f.graph,f.uploader,handle,jobs);
                control.staticStage.set_value();
                scene_adopt::buildObjectsAndStaticBatches(
                    input,f.context,f.graph,f.uploader,false,1,handle,jobs);
            } catch(...) { error=std::current_exception(); }
            f.graph.waitAll();
            jobs.drain();
            if(!error) error=jobs.failure();
            if(error) std::rethrow_exception(error);
        });
    } catch(...) {
        mixedControl.store(nullptr);
        throw;
    }

    bool imageReleased=false, meshReleased=false;
    std::exception_ptr error;
    try {
        check(imageEntered.wait_for(3s)==std::future_status::ready,
              "mixed texture upload did not enter gate");
        check(meshStage.wait_for(3s)==std::future_status::ready,
              "mixed mesh stage did not start");
        // Allow the owner an opportunity to hit its allocation boundary while
        // the predecessor remains gated. The allocation witness is the oracle.
        (void)owner.wait_for(50ms);
        control.releaseImage.set_value(); imageReleased=true;
        check(meshEntered.wait_for(3s)==std::future_status::ready,
              "mixed mesh upload did not enter gate");
        check(staticStage.wait_for(3s)==std::future_status::ready,
              "mixed static stage did not start");
        (void)owner.wait_for(50ms);
        control.releaseMesh.set_value(); meshReleased=true;
    } catch(...) { error=std::current_exception(); }
    // Always unblock both workers and join the owner before fixture inputs,
    // handle, window or callbacks can be destroyed.
    if(!imageReleased) control.releaseImage.set_value();
    if(!meshReleased) control.releaseMesh.set_value();
    try { owner.get(); } catch(...) { if(!error) error=std::current_exception(); }
    mixedControl.store(nullptr);
    if(error) std::rethrow_exception(error);

    check(!control.earlyMesh.load(),"mesh allocation preceded texture upload completion");
    check(!control.earlyStatic.load(),"static allocation preceded mesh upload completion");
    check(control.imageFinished && control.meshFinished && !jobs.failure(),
          "mixed upload jobs did not finish successfully");
    scene_adopt::finalizeAdoptedTextures(textureState,handle);
    check(handle.textures && handle.textures->size()==1 && (*handle.textures)[0] &&
          handle.meshes.size()==1 && handle.meshes[0] && handle.staticInstanceBuffer &&
          handle.staticOpaqueBatches.size()==1 && handle.staticOpaqueBatches[0].instanceCount==1,
          "mixed adoption outputs incomplete");
    check(uploads.size()==1,"mixed texture upload count differs");
    validateUpload(uploads[0],*prepared,*(*handle.textures)[0],f.context);
    const auto vertex=handle.meshes[0]->vertexBufferLifetime();
    const auto index=handle.meshes[0]->indexBufferLifetime();
    check(control.bufferUploads.size()==3,"mixed buffer upload count differs");
    const auto verify=[&](std::size_t slot,const vk::Buffer* destination,const void* bytes,
                          std::size_t size,VkAccessFlags2 access) {
        const auto& upload=control.bufferUploads[slot];
        check(upload.buffer==destination && upload.bytes.size()==size &&
              upload.stage==scene_adopt::kMeshConsumerStage && upload.access==access &&
              std::memcmp(upload.bytes.data(),bytes,size)==0,
              "mixed buffer upload bytes or scope differ");
    };
    verify(0,vertex.get(),mesh.vertices.data(),mesh.vertices.size()*sizeof(scene::Vertex),
           scene_adopt::kMeshConsumerAccess);
    verify(1,index.get(),mesh.indices.data(),mesh.indices.size()*sizeof(std::uint32_t),
           scene_adopt::kMeshConsumerAccess);
    auto instance=vk::kIdentityInstance;
    instance.model=input.objects[0].transform;
    instance.baseColorTint=input.objects[0].baseColorTint;
    verify(2,handle.staticInstanceBuffer.get(),&instance,sizeof(instance),
           scene_adopt::kInstanceConsumerAccess);
}

void adoptionAndPublication() {
    Fixture f;
    auto mean=payload(scene::TextureNormalEncoding::Rgba8Mean);
    auto direction=payload(scene::TextureNormalEncoding::Direction);
    check(mean->contentSha256()==direction->contentSha256(),"same-byte payload digest differs");
    scene::Scene scene;
    scene.textures={source(mean),source(mean),source(direction)};
    scene::MaterialDef a; a.normal=0; a.clearcoatNormalTex=2;
    scene::MaterialDef b; b.normal=2; b.clearcoatNormalTex=1;
    scene::MaterialDef c; c.clearcoatNormalTex=1;
    scene::MaterialDef d; d.normal=1;
    scene.materials={a,b,c,d};
    scene::SceneHandle h;
    uploads.clear();
    auto state=prepare(f,scene,h);
    check(uploads.size()==2 && state.textureAliasOf[1]==0 && state.textureAliasOf[2]<0,
          "candidate alias or semantic separation differs");
    check(state.textureCacheKeys[0]==state.textureCacheKeys[1] &&
          state.textureCacheKeys[0]!=state.textureCacheKeys[2],"semantic cache keys differ incorrectly");
    scene_adopt::finalizeAdoptedTextures(state,h);
    auto first=(*h.textures)[0], alias=(*h.textures)[1], dir=(*h.textures)[2];
    check(first && first==alias && dir && first!=dir,"alias image propagation differs");
    check((*state.textureNormalEncodings)[0]==scene::TextureNormalEncoding::Rgba8Mean &&
          (*state.textureNormalEncodings)[1]==scene::TextureNormalEncoding::Rgba8Mean &&
          (*state.textureNormalEncodings)[2]==scene::TextureNormalEncoding::Direction,
          "alias normal semantics differ");
    check(h.textureContent && h.textureContent->valid() && h.textureContent->textures.size()==3 &&
          std::string_view(h.textureContent->textures[0].sha256.data(),64)==mean->contentSha256() &&
          h.textureContent->textures[0].sha256==h.textureContent->textures[1].sha256,
          "alias content facts differ");
    check(std::count_if(uploads.begin(),uploads.end(),[&](const Upload& u){return u.image==first.get();})==1 &&
          std::count_if(uploads.begin(),uploads.end(),[&](const Upload& u){return u.image==dir.get();})==1,
          "prepared upload destinations differ");
    for(const auto& upload:uploads) {
        const auto* expected=upload.image==first.get() ? first.get() : dir.get();
        validateUpload(upload,*mean,*expected,f.context);
    }
    check(h.textureSampling.known && h.textureSampling.textureSlots==3,"sampling facts incomplete");
    scene_adopt::publishAdoptedMaterials(scene,&f.library,h,*state.textureNormalEncodings);
    f.library.beginFrame(0,0);
    using namespace pbr;
    const auto base=kMaterialTextureFlagNormal, coat=kMaterialTextureFlagClearcoatNormal;
    const auto bm=kMaterialTextureFlagNormalMean, cm=kMaterialTextureFlagClearcoatNormalMean;
    assertMaterial(f,h,0,base|coat|bm,alias.get(),dir.get());
    assertMaterial(f,h,1,base|coat|cm,dir.get(),alias.get());
    assertMaterial(f,h,2,coat|cm,nullptr,alias.get());
    assertMaterial(f,h,3,base|bm,alias.get(),nullptr);
    f.library.settleFrame(0);

    // The cache is weak; keep the original scene alive through the hit.
    { scene_adopt::TextureCachePublicationGuard guard(f.cache); guard.publish(state.textureCacheKeys[0],first); guard.dismiss(); }
    scene::Scene single; single.textures={source(mean)}; scene::MaterialDef m; m.normal=0; single.materials={m};
    { auto temporary=std::make_shared<vk::Image>(f.context,vk::Image::CreateInfo{});
      f.cache["unrelated-expired-a"]=temporary;
      f.cache["unrelated-expired-b"]=temporary; }
    // A malformed admitted-probe vector must fail before the sweep mutates cache.
    { scene::SceneHandle invalid; const std::array<scene::ImageProbe,2> probes{};
      bool rejected=false;
      try { (void)prepare(f,single,invalid,true,probes); }
      catch(const std::invalid_argument&) { rejected=true; }
      check(rejected && f.cache.contains("unrelated-expired-a") &&
            f.cache.contains("unrelated-expired-b") &&
            f.cache.at(state.textureCacheKeys[0]).lock()==first,
            "invalid probe shape changed cache before rejection"); }
    { scene::SceneHandle warm; const auto before=uploads.size(); auto hit=prepare(f,single,warm);
      scene_adopt::finalizeAdoptedTextures(hit,warm);
      check(!f.cache.contains("unrelated-expired-a") &&
            !f.cache.contains("unrelated-expired-b"),
            "unrelated expired cache entries survived sweep");
      check(f.cache.at(state.textureCacheKeys[0]).lock()==first,
            "live cache entry lost during sweep");
      check(uploads.size()==before && (*warm.textures)[0]==first,"live cache did not skip upload");
      scene_adopt::publishAdoptedMaterials(single,&f.library,warm,*hit.textureNormalEncodings);
      f.library.beginFrame(0,0);
      assertMaterial(f,warm,0,base|bm,first.get(),nullptr);
      f.library.settleFrame(0); }
    Cache expired; { auto temporary=std::make_shared<vk::Image>(f.context,vk::Image::CreateInfo{});
      expired[state.textureCacheKeys[0]]=temporary; }
    f.cache=std::move(expired);
    { scene::SceneHandle replacement; const auto before=uploads.size(); auto next=prepare(f,single,replacement);
      scene_adopt::finalizeAdoptedTextures(next,replacement);
      check(uploads.size()==before+1 && (*replacement.textures)[0]!=first,"expired cache did not replace image");
      scene_adopt::TextureCachePublicationGuard guard(f.cache);
      guard.publish(next.textureCacheKeys[0],(*replacement.textures)[0]); guard.dismiss();
      check(f.cache.at(next.textureCacheKeys[0]).lock()==(*replacement.textures)[0],"replacement cache entry differs");
      scene_adopt::publishAdoptedMaterials(single,&f.library,replacement,*next.textureNormalEncodings);
      f.library.beginFrame(0,0);
      assertMaterial(f,replacement,0,base|bm,(*replacement.textures)[0].get(),nullptr);
      f.library.settleFrame(0); }
}

void cacheCommitSettlement() {
    Fixture f;
    auto live=std::make_shared<vk::Image>(f.context,vk::Image::CreateInfo{});
    auto priorQueued=std::make_shared<vk::Image>(f.context,vk::Image::CreateInfo{});
    auto first=std::make_shared<vk::Image>(f.context,vk::Image::CreateInfo{});
    auto second=std::make_shared<vk::Image>(f.context,vk::Image::CreateInfo{});
    f.cache.emplace("existing-live",live);
    scene::Scene source; // No joints: isolate cache and queue publication.
    scene::SceneHandle handle;
    *handle.textures={first,first,second};
    const std::vector<std::string> keys{"existing-live","candidate-a","candidate-b"};
    const std::vector<std::uint8_t> uploaded{1,1,1};
    const auto acquire=[](const std::shared_ptr<vk::Image>& image) {
        return ImageAcquire{image,scene_adopt::kTextureConsumerStage,
                            scene_adopt::kTextureConsumerAccess};
    };
    TransferAcquireQueue full({2,0});
    full.publish(std::vector<ImageAcquire>{acquire(priorQueued)}, {});
    scene_adopt::CandidateQueueAcquires rejectedAcquires;
    rejectedAcquires.images.push_back(acquire(first));
    rejectedAcquires.images.push_back(acquire(second));
    bool rejected=false;
    try {
        scene_adopt::commitSkinningAndTransferAcquires(
            source,nullptr,f.cache,keys,uploaded,std::move(rejectedAcquires),full,handle);
    } catch(const TransferAcquireCapacityError& error) {
        rejected=error.kind()==TransferAcquireCapacityError::Kind::Images &&
                 error.requested()==2 && error.available()==1;
    }
    check(rejected,"cache commit did not propagate queue capacity rejection");
    check(!f.cache.contains("candidate-a") && !f.cache.contains("candidate-b"),
          "rejected commit retained candidate cache entries");
    check(f.cache.at("existing-live").lock()==live,"rejected commit changed live cache entry");
    std::vector<ImageAcquire> queuedImages; queuedImages.reserve(2);
    std::vector<BufferAcquire> queuedBuffers;
    check(full.drain(queuedImages,queuedBuffers) && queuedImages.size()==1 &&
          queuedImages[0].image==priorQueued && queuedBuffers.empty(),
          "rejected commit changed prior queue contents");
    full.resolve(true,queuedImages,queuedBuffers);

    TransferAcquireQueue available({2,0});
    scene_adopt::CandidateQueueAcquires acceptedAcquires;
    acceptedAcquires.images.push_back(acquire(first));
    acceptedAcquires.images.push_back(acquire(second));
    scene_adopt::commitSkinningAndTransferAcquires(
        source,nullptr,f.cache,keys,uploaded,std::move(acceptedAcquires),available,handle);
    check(f.cache.at("existing-live").lock()==live &&
          f.cache.at("candidate-a").lock()==first &&
          f.cache.at("candidate-b").lock()==second,
          "accepted commit did not retain published cache entries");
    queuedImages.clear();
    check(available.drain(queuedImages,queuedBuffers) && queuedImages.size()==2 &&
          queuedImages[0].image==first && queuedImages[1].image==second && queuedBuffers.empty(),
          "accepted commit did not publish queue handoff");
    available.resolve(true,queuedImages,queuedBuffers);
}
// The same opposing tilted normals are encoded both as raw RGBA and PNG.
constexpr std::array<std::uint8_t,16> tiltedPixels{
    242,128,185,255, 13,128,185,255, 242,128,185,255, 13,128,185,255};
constexpr std::array<std::uint8_t,75> tiltedPng{
    137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,2,
    8,6,0,0,0,114,182,13,36,0,0,0,18,73,68,65,84,120,156,99,248,212,
    176,243,63,47,16,51,192,24,0,98,5,10,223,111,227,108,89,0,0,0,0,
    73,69,78,68,174,66,96,130};
std::string rawImage(std::uint32_t width,std::uint32_t height,
                     std::span<const std::uint8_t> pixels) {
    std::vector<std::uint8_t> bytes(8+pixels.size());
    std::memcpy(bytes.data(),&width,4); std::memcpy(bytes.data()+4,&height,4);
    std::copy(pixels.begin(),pixels.end(),bytes.begin()+8);
    return scene::EmbeddedImageStore::instance().store("image/x-mgfx-raw-rgba",bytes.data(),bytes.size());
}
scene::TextureSource rawSource(std::string uri) {
    scene::TextureSource result{};
    result.uri=std::move(uri); result.role=scene::TextureSource::Role::Normal;
    result.sRGB=false; result.mip=scene::TextureSource::MipFilter::Linear;
    return result;
}
const Upload& captured(const vk::Image* image) {
    const auto it=std::find_if(uploads.begin(),uploads.end(),[&](const Upload& u){return u.image==image;});
    check(it!=uploads.end(),"decoded upload missing");
    return *it;
}
int normalLengthSquared(const Upload& upload) {
    check(upload.regions.size()==2 && upload.regions[1].dataOffset==16 &&
          upload.regions[1].dataSize==4 && upload.regions[1].mipLevel==1 &&
          upload.regions[1].extent.width==1 && upload.regions[1].extent.height==1 &&
          upload.bytes.size()==20,"decoded mip upload shape differs");
    int result=0;
    for(std::size_t i=16;i<19;++i) { const int c=2*int(upload.bytes[i])-255; result+=c*c; }
    return result;
}

void capturedAdmissionInputs() {
    auto& store=scene::EmbeddedImageStore::instance();
    const auto initialEntries=store.entryCount(), initialBytes=store.totalBytes();
    Fixture f;

    // Each future remains in its capacity-one window through waitAll and the
    // weak-owner check. No test-owned strong lease survives unregistration.
    for(const bool png : {false,true}) {
        scene::Scene scene;
        auto uri=png ? store.store("image/png",tiltedPng.data(),tiltedPng.size())
                     : rawImage(2,2,tiltedPixels);
        auto texture=rawSource(uri);
        texture.mip=scene::TextureSource::MipFilter::Disabled;
        scene.textures.push_back(texture);
        std::weak_ptr<const scene::EmbeddedImageData> owner=store.acquire(uri);
        auto admitted=scene_adopt::admitScenePayload(scene,false,16,{1024,4096});
        const auto probe=admitted.textureInputs[0].probe;
        check(probe.valid && probe.width==2 && probe.height==2 && probe.rgbaBytes==16,
              "captured admission probe differs");
        store.release(uri);
        check(!store.acquire(uri) && !owner.expired() && store.entryCount()==initialEntries &&
              store.totalBytes()==initialBytes,"captured source registration differs");
        scene::SceneHandle handle;
        scene_adopt::AdoptionJobWindow jobs{1,1024,4096};
        uploads.clear();
        auto state=scene_adopt::prepareAdmittedCandidateTextures(scene,f.context,f.graph,f.uploader,
            QualityTier::High,{1024,4096,true},f.cache,handle,jobs,std::move(admitted.textureInputs));
        f.graph.waitAll();
        check(!jobs.failure() && handle.textures->size()==1 && (*handle.textures)[0] &&
              uploads.size()==1,"captured source worker did not upload");
        const auto& image=(*handle.textures)[0];
        const auto& upload=captured(image.get());
        check(image->width()==2 && image->height()==2 && image->mipLevels()==1 &&
              upload.bytes==std::vector<std::uint8_t>(tiltedPixels.begin(),tiltedPixels.end()) &&
              upload.regions.size()==1 && upload.regions[0].extent.width==2 &&
              upload.regions[0].extent.height==2 && upload.regions[0].dataSize==16 &&
              (*state.decodeFailures)[0]==0 && state.textureContent->textures[0].sourceDecodeSucceeded,
              "captured source original pixels or extent differ");
        check(owner.expired(),"completed future retained captured source owner");
        jobs.drain();
        check(!jobs.failure(),"captured source drain failed");
        scene_adopt::finalizeAdoptedTextures(state,handle);
        check(handle.failedTextureDecodes==0 && handle.textureContent &&
              handle.textureContent->textures[0].sourceDecodeSucceeded,
              "captured source finalized decode facts differ");
    }

    // Reserve the next monotonically assigned URI only after admission has
    // captured its absence; then register real data at exactly that URI.
    const auto marker=rawImage(2,2,tiltedPixels);
    store.release(marker);
    const auto nextId=std::stoull(marker.substr(std::string("embedded://").size()))+1;
    scene::Scene missing;
    auto missingTexture=rawSource("embedded://"+std::to_string(nextId));
    missingTexture.mip=scene::TextureSource::MipFilter::Disabled;
    missing.textures.push_back(missingTexture);
    auto missingAdmission=scene_adopt::admitScenePayload(missing,false,4,{1024,4096});
    check(!missingAdmission.textureInputs[0].probe.valid,"missing source probe unexpectedly valid");
    const auto later=rawImage(2,2,tiltedPixels);
    check(later==missingTexture.uri && store.acquire(later),"missing source registration setup differs");
    scene::SceneHandle missingHandle;
    scene_adopt::AdoptionJobWindow missingJobs{1,1024,4096};
    uploads.clear();
    auto missingState=scene_adopt::prepareAdmittedCandidateTextures(missing,f.context,f.graph,f.uploader,
        QualityTier::High,{1024,4096,true},f.cache,missingHandle,missingJobs,
        std::move(missingAdmission.textureInputs));
    f.graph.waitAll();
    missingJobs.drain();
    check(!missingJobs.failure(),"missing captured input worker failed");
    scene_adopt::finalizeAdoptedTextures(missingState,missingHandle);
    check(missingHandle.failedTextureDecodes==1 && (*missingHandle.textures)[0] &&
          (*missingHandle.textures)[0]->width()==1 && (*missingHandle.textures)[0]->height()==1 &&
          captured((*missingHandle.textures)[0].get()).bytes==std::vector<std::uint8_t>({128,128,255,255}) &&
          !missingHandle.textureContent->textures[0].sourceDecodeSucceeded,
          "missing captured input did not remain fallback");
    store.release(later);

    // Admission itself reports the typed capacity error. Separately lower the
    // worker limit after a valid admission to force the real decoder to throw.
    scene::Scene rejected;
    const auto rejectedUri=rawImage(2,2,tiltedPixels);
    auto rejectedTexture=rawSource(rejectedUri);
    rejectedTexture.mip=scene::TextureSource::MipFilter::Disabled;
    rejected.textures.push_back(rejectedTexture);
    bool rejectedAtAdmission=false;
    try { (void)scene_adopt::admitScenePayload(rejected,false,16,{4,4096}); }
    catch(const scene::TextureDecodeCapacityError&) { rejectedAtAdmission=true; }
    check(rejectedAtAdmission,"decoder admission capacity error lost its type");
    std::weak_ptr<const scene::EmbeddedImageData> rejectedOwner=store.acquire(rejectedUri);
    auto rejectedAdmission=scene_adopt::admitScenePayload(rejected,false,16,{1024,4096});
    store.release(rejectedUri);
    check(!store.acquire(rejectedUri) && !rejectedOwner.expired() &&
          store.entryCount()==initialEntries && store.totalBytes()==initialBytes,
          "rejected source registration differs");
    scene::SceneHandle rejectedHandle;
    scene_adopt::AdoptionJobWindow rejectedJobs{1,1024,4096};
    uploads.clear();
    (void)scene_adopt::prepareAdmittedCandidateTextures(rejected,f.context,f.graph,f.uploader,
        QualityTier::High,{4,4096,true},f.cache,rejectedHandle,rejectedJobs,
        std::move(rejectedAdmission.textureInputs));
    f.graph.waitAll();
    check(rejectedOwner.expired(),"throwing decoder retained captured source owner");
    check(!rejectedJobs.failure() && uploads.empty() && !(*rejectedHandle.textures)[0] &&
          rejectedHandle.materials.empty() && !rejectedHandle.textureContent,
          "throwing decoder published native state before drain");
    rejectedJobs.drain();
    bool typedFailure=false;
    try { if(rejectedJobs.failure()) std::rethrow_exception(rejectedJobs.failure()); }
    catch(const scene::TextureDecodeCapacityError&) { typedFailure=true; }
    check(typedFailure && uploads.empty() && !(*rejectedHandle.textures)[0] &&
          rejectedHandle.materials.empty() && !rejectedHandle.textureContent,
          "throwing decoder failure was not drained with its type");
    check(store.entryCount()==initialEntries && store.totalBytes()==initialBytes,
          "captured admission registrations did not return to baseline");
}

void decodedAdoptionAndPublication() {
    auto& store=scene::EmbeddedImageStore::instance();
    const auto initialEntries=store.entryCount();
    {
        Fixture f;
        scene::Scene scene;
        scene.textures.resize(7);
        // Guard is established before probe/decode readers and remains alive
        // until prepare has waited for graph wrappers and retired all futures.
        scene::EmbeddedSceneSourcesGuard sources(scene);
        scene.textures[0]=rawSource(rawImage(2,2,tiltedPixels));
        scene.textures[1]=rawSource(rawImage(2,2,tiltedPixels));
        scene.textures[2]=rawSource(rawImage(2,2,tiltedPixels));
        scene.textures[2].mip=scene::TextureSource::MipFilter::Disabled;
        constexpr std::array<std::uint8_t,4> onePixel{128,128,255,255};
        scene.textures[3]=rawSource(rawImage(1,1,onePixel));
        scene.textures[4]=rawSource("embedded://18446744073709551615");
        // The PNG header probes successfully, but truncated compressed data cannot decode.
        scene.textures[5]=rawSource(store.store("image/png",tiltedPng.data(),41));
        scene.textures[6]=rawSource(store.store("image/png",tiltedPng.data(),tiltedPng.size()));
        scene::MaterialDef a; a.normal=0; a.clearcoatNormalTex=1;
        scene::MaterialDef b; b.normal=1; b.clearcoatNormalTex=6; b.baseColor=1;
        scene::MaterialDef c; c.normal=2; c.clearcoatNormalTex=3;
        scene::MaterialDef d; d.normal=4; d.clearcoatNormalTex=5;
        scene.materials={a,b,c,d};
        std::vector<scene::ImageProbe> probes;
        for(const auto& texture:scene.textures) probes.push_back(scene::probeImage(texture.uri,{1024,4096}));
        check(probes[0].valid && probes[0].width==2 && probes[0].height==2 &&
              probes[6].valid && probes[6].width==2 && probes[6].height==2 &&
              !probes[4].valid && probes[5].valid && probes[5].width==2,"decoded admission probes differ");
        scene::SceneHandle h; uploads.clear();
        auto state=prepare(f,scene,h,true,probes,1);
        scene_adopt::finalizeAdoptedTextures(state,h);
        check(uploads.size()==7 && h.failedTextureDecodes==2 && h.textureContent &&
              h.textureContent->known && h.textureContent->textures.size()==7,
              "decoded finalized failure facts differ");
        const auto& facts=h.textureContent->textures;
        check(h.textureContent->valid(),"decoded content facts invalid");
        for(std::size_t i=0;i<facts.size();++i) {
            const auto& image=(*h.textures)[i];
            check(image && state.textureCacheKeys[i].empty() && state.textureAliasOf[i]<0 &&
                  state.textureUploaded[i]==1,"decoded input unexpectedly cached or aliased");
            const auto& upload=captured(image.get());
            const auto& fact=facts[i];
            const auto extent=(i==0 || i==1 || i==2 || i==6) ? 2u : 1u;
            check(std::count_if(uploads.begin(),uploads.end(),[&](const Upload& u){return u.image==image.get();})==1 &&
                  fact.valid() && std::string_view(fact.sha256.data(),fact.sha256.size())==core::sha256Hex(upload.bytes) &&
                  fact.byteCount==upload.bytes.size() && fact.width==extent && fact.height==extent &&
                  fact.width==image->width() && fact.height==image->height() &&
                  fact.format==VK_FORMAT_R8G8B8A8_UNORM && fact.format==image->format() &&
                  fact.mipLevels==image->mipLevels() && fact.mipLevels==upload.regions.size() &&
                  fact.role==static_cast<std::int32_t>(scene::TextureSource::Role::Normal) &&
                  fact.sourceDecodeSucceeded==(i!=4 && i!=5),"decoded content record differs from upload");
            std::uint32_t width=extent,height=extent; std::size_t offset=0;
            for(std::size_t level=0;level<upload.regions.size();++level) {
                const auto& region=upload.regions[level]; const std::size_t size=std::size_t(width)*height*4;
                check(region.dataOffset==offset && region.dataSize==size && region.mipLevel==level &&
                      region.extent.width==width && region.extent.height==height && region.extent.depth==1 &&
                      region.baseArrayLayer==0 && region.layerCount==1,"decoded upload region differs");
                offset+=size; width=std::max(1u,width/2); height=std::max(1u,height/2);
            }
            check(offset==upload.bytes.size(),"decoded upload region bytes differ");
        }
        check(facts[0].sourceDecodeSucceeded && facts[6].sourceDecodeSucceeded &&
              !facts[4].sourceDecodeSucceeded && !facts[5].sourceDecodeSucceeded &&
              facts[4].width==1 && facts[5].height==1,
              "decoded content failure facts differ");
        const auto& enc=*state.textureNormalEncodings;
        using Encoding=scene::TextureNormalEncoding;
        check(enc[0]==Encoding::Rgba8Mean && enc[6]==Encoding::Rgba8Mean,
              "decoded mean mip lost variance");
        check(enc[1]==Encoding::Direction && enc[2]==Encoding::Direction &&
              enc[3]==Encoding::Direction && enc[4]==Encoding::Direction && enc[5]==Encoding::Direction,
              "decoded direction fallback encoding differs");
        const auto& mean=captured((*h.textures)[0].get());
        const auto& direction=captured((*h.textures)[1].get());
        const auto& png=captured((*h.textures)[6].get());
        constexpr std::array<std::uint8_t,16> normalizedBase{
            241,128,185,255, 14,128,185,255, 241,128,185,255, 14,128,185,255};
        check(mean.bytes.size()==20 && std::equal(normalizedBase.begin(),normalizedBase.end(),mean.bytes.begin()) &&
              mean.bytes==png.bytes,"decoded raw and PNG mip bytes differ");
        check(normalLengthSquared(mean)*2 < normalLengthSquared(direction),
              "decoded mean mip lost variance");
        check(direction.bytes[18]>245 && mean.bytes[18]<200,"decoded direction and mean mip values differ");
        const auto& disabled=captured((*h.textures)[2].get());
        check(disabled.bytes==std::vector<std::uint8_t>(tiltedPixels.begin(),tiltedPixels.end()) &&
              disabled.regions.size()==1 && (*h.textures)[2]->mipLevels()==1 &&
              (*h.textures)[2]->samplerState()->maxLod==0.0f,
              "decoded mip-disabled upload differs");
        check(captured((*h.textures)[3].get()).bytes==std::vector<std::uint8_t>(onePixel.begin(),onePixel.end()) &&
              (*h.textures)[3]->mipLevels()==1,"decoded one-pixel upload differs");
        for(const auto i:{4,5}) {
            const auto& fallback=captured((*h.textures)[i].get());
            check(fallback.bytes==std::vector<std::uint8_t>({128,128,255,255}) &&
                  fallback.regions.size()==1 && (*h.textures)[i]->mipLevels()==1,
                  "decoded failure fallback upload differs");
        }
        for(const auto& upload:uploads) {
            check(upload.stage==scene_adopt::kTextureConsumerStage &&
                  upload.access==scene_adopt::kTextureConsumerAccess,
                  "decoded upload consumer scope differs");
        }
        scene_adopt::publishAdoptedMaterials(scene,&f.library,h,enc);
        f.library.beginFrame(0,0);
        using namespace pbr;
        const auto base=kMaterialTextureFlagNormal, coat=kMaterialTextureFlagClearcoatNormal;
        const auto bm=kMaterialTextureFlagNormalMean, cm=kMaterialTextureFlagClearcoatNormalMean;
        assertMaterial(f,h,0,base|coat|bm,(*h.textures)[0].get(),(*h.textures)[1].get());
        assertMaterial(f,h,1,base|coat|cm|kMaterialTextureFlagAlbedo,(*h.textures)[1].get(),(*h.textures)[6].get());
        assertMaterial(f,h,2,base|coat,(*h.textures)[2].get(),(*h.textures)[3].get());
        assertMaterial(f,h,3,base|coat,(*h.textures)[4].get(),(*h.textures)[5].get());
        f.library.settleFrame(0);
        const auto directionBytes=direction.bytes;
        // Raw inputs have no verified prepared-payload cache key.
        scene::Scene optOut; optOut.textures.resize(1);
        scene::EmbeddedSceneSourcesGuard optOutSources(optOut);
        optOut.textures[0]=rawSource(rawImage(2,2,tiltedPixels));
        scene::MaterialDef normal; normal.normal=0; optOut.materials={normal};
        scene::SceneHandle optOutHandle;
        auto optOutState=prepare(f,optOut,optOutHandle,false,{},1);
        scene_adopt::finalizeAdoptedTextures(optOutState,optOutHandle);
        check((*optOutState.textureNormalEncodings)[0]==Encoding::Direction &&
              captured((*optOutHandle.textures)[0].get()).bytes==directionBytes,
              "decoded mean opt-out must use direction mip");
        scene_adopt::publishAdoptedMaterials(optOut,&f.library,optOutHandle,*optOutState.textureNormalEncodings);
        f.library.beginFrame(0,0);
        assertMaterial(f,optOutHandle,0,base,(*optOutHandle.textures)[0].get(),nullptr);
        f.library.settleFrame(0);

        // A stale admission shape has the same byte footprint and a generous
        // dimension cap, so the worker must reject the decoded extent itself.
        scene::Scene stale; stale.textures.resize(1);
        scene::EmbeddedSceneSourcesGuard staleSources(stale);
        stale.textures[0]=rawSource(rawImage(2,2,tiltedPixels));
        stale.materials={normal};
        const std::array<scene::ImageProbe,1> staleProbe{{{1,4,16,true}}};
        scene::SceneHandle staleHandle; const auto before=uploads.size();
        bool rejected=false;
        try { (void)prepare(f,stale,staleHandle,true,staleProbe,1); }
        catch(const scene::TextureDecodeCapacityError&) { rejected=true; }
        check(rejected && uploads.size()==before && !(*staleHandle.textures)[0] &&
              staleHandle.materials.empty() && !staleHandle.textureContent,
              "changed decoded extent was admitted");
    }
    check(store.entryCount()==initialEntries,"decoded embedded sources were not released");
}
void rejectionDrains() {
    Fixture f; auto mean=payload(scene::TextureNormalEncoding::Rgba8Mean);
    scene::Scene scene; scene.textures={source(mean),source(mean)};
    scene::MaterialDef m; m.normal=0; m.baseColor=1;
    scene::MaterialDef conflict; conflict.normal=1; scene.materials={m,conflict};
    scene::SceneHandle h; uploads.clear(); bool rejected=false;
    try { (void)prepare(f,scene,h); } catch(const std::invalid_argument&) { rejected=true; }
    check(rejected,"conflicting prepared mean was admitted");
    check(uploads.size()==1 && (*h.textures)[0] && !(*h.textures)[1],"rejection did not drain issued task");
    check(h.materials.empty() && !h.textureContent,"rejected candidate published materials or facts");
    scene::Scene nonNormal; nonNormal.textures={source(mean)};
    scene::MaterialDef color; color.baseColor=0; nonNormal.materials={color};
    scene::SceneHandle rejectedHandle; const auto before=uploads.size(); rejected=false;
    try { (void)prepare(f,nonNormal,rejectedHandle); } catch(const std::invalid_argument&) { rejected=true; }
    check(rejected && uploads.size()==before && rejectedHandle.materials.empty(),
          "non-normal prepared mean was uploaded or published");
    scene::Scene workerFailure; workerFailure.textures={source(mean)};
    scene::MaterialDef normal; normal.normal=0; workerFailure.materials={normal};
    scene::SceneHandle failedHandle; f.context.dev.textureFormatSupported=false;
    bool failed=false;
    try { (void)prepare(f,workerFailure,failedHandle); } catch(const std::runtime_error&) { failed=true; }
    check(failed && uploads.size()==before && !(*failedHandle.textures)[0] &&
          failedHandle.materials.empty() && !failedHandle.textureContent,
          "worker failure was accepted or published");
}
}
int main() try {
    adoptionAndPublication(); cacheCommitSettlement(); mixedStageAdoption();
    capturedAdmissionInputs(); decodedAdoptionAndPublication(); rejectionDrains();
    std::cout << "decoded and prepared texture adoption and material publication checks passed\n";
    return 0;
} catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
