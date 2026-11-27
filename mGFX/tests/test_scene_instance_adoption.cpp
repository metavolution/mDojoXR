// Real scene adoption and validation with device-free native ownership boundaries.
#include "../src/scene_adopt/StaticBatchZoner.h"
#include "../src/scene_adopt/AdoptionTransaction.h"
#include "../src/scene_adopt/AdoptionJobWindow.h"
#include "mgfx/core/Log.h"
#include "mgfx/math/Bounds.h"
#include "mgfx/scene/AssetValidation.h"
#include "mgfx/scene/DynamicInstance.h"
#include "mgfx/scene/SceneDraw.h"
#include "mgfx/scene/TextureDecode.h"
#include "mgfx/vk/AsyncUploader.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Mesh.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace {
using namespace mgfx;
void check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
struct Upload { const vk::Buffer* dst; std::size_t offset; std::vector<unsigned char> bytes; VkPipelineStageFlags2 stage; VkAccessFlags2 access; };
std::mutex captureMutex;
std::vector<Upload> uploads;
bool near(float a, float b) { return std::abs(a-b) < 0.0001f; }
bool same(const math::vec4& a, const math::vec4& b) {
    return near(a.x,b.x) && near(a.y,b.y) && std::bit_cast<std::uint32_t>(a.z)==std::bit_cast<std::uint32_t>(b.z) && near(a.w,b.w);
}
bool same(const math::mat4& a, const math::mat4& b) {
    for (int c=0;c<4;++c) for (int r=0;r<4;++r) if (!near(a[c][r],b[c][r])) return false;
    return true;
}
bool same(const vk::InstanceData& a, const vk::InstanceData& b) {
    return same(a.model,b.model) && same(a.baseColorTint,b.baseColorTint) &&
           same(a.pbrOverride,b.pbrOverride) && same(a.velocity,b.velocity);
}
struct Submission {
    struct StaticCall {
        VkBuffer buffer;
        std::uint32_t count, first;
        math::BoundingSphere bounds;
        math::mat4 model;
        math::vec4 tint;
        DrawOptions options;
    };
    int staticCalls=0, dynamicCalls=0, directCalls=0;
    bool translucent=false;
    VkBuffer buffer=VK_NULL_HANDLE;
    std::uint32_t count=0, first=0;
    math::BoundingSphere bounds{};
    math::mat4 model{1}; math::vec4 tint{1};
    DrawOptions options{};
    std::vector<vk::InstanceData> instances;
    std::vector<StaticCall> staticSubmissions;
    void drawExternalInstancedBounded(const vk::Mesh&,MaterialHandle material,VkBuffer b,VkDeviceSize offset,
            std::uint32_t n,const math::BoundingSphere& bound,const math::mat4& m,const math::vec4& t,
            const DrawOptions& opt,std::uint32_t f,std::span<const math::BoundingSphere> chunks,bool affine64) {
        check(material==42 && offset==0 && chunks.empty() && !affine64,"unexpected static replay material or range");
        ++staticCalls; buffer=b; count=n; first=f; bounds=bound; model=m; tint=t; options=opt;
        staticSubmissions.push_back({b,n,f,bound,m,t,opt});
    }
    void dynamic(bool trans,std::span<const vk::InstanceData> records,const math::mat4& m,
                 const math::vec4& t,const DrawOptions& opt) {
        ++dynamicCalls; translucent=trans; instances.assign(records.begin(),records.end()); model=m; tint=t; options=opt;
    }
    void drawInstanced(const vk::Mesh&,MaterialHandle material,std::span<const vk::InstanceData> records,
                       const math::mat4& m,const math::vec4& t,const DrawOptions& opt) {
        check(material==42,"wrong dynamic replay material"); dynamic(false,records,m,t,opt);
    }
    void drawTranslucentInstanced(const vk::Mesh&,MaterialHandle material,std::span<const vk::InstanceData> records,
                       const math::mat4& m,const math::vec4& t,const DrawOptions& opt) {
        check(material==42,"wrong dynamic replay material"); dynamic(true,records,m,t,opt);
    }
    void direct(bool trans,MaterialHandle material,const math::mat4& m,const math::vec4& t,const DrawOptions& opt) {
        check(material==42,"wrong direct replay material");
        ++directCalls; translucent=trans; model=m; tint=t; options=opt;
    }
    void draw(const vk::Mesh&,MaterialHandle material,const math::mat4& m,const math::vec4& t,const DrawOptions& opt) {
        direct(false,material,m,t,opt);
    }
    void drawTranslucent(const vk::Mesh&,MaterialHandle material,const math::mat4& m,const math::vec4& t,const DrawOptions& opt) {
        direct(true,material,m,t,opt);
    }
};
const math::mat4 placement=glm::translate(math::mat4(1),math::vec3(7,8,9));
const math::vec4 presentationTint{0.3f,0.4f,0.5f,0.6f};
}
namespace mgfx::vk {
Buffer::Buffer(Context& ctx,VkDeviceSize size,VkBufferUsageFlags usage,BufferLocation location,bool)
    : m_ctx(&ctx),m_buffer(reinterpret_cast<VkBuffer>(this)),m_size(size),m_usage(usage),m_location(location) {}
Buffer::~Buffer() = default;
Mesh::Mesh(Context&,std::shared_ptr<Buffer> vbo,std::shared_ptr<Buffer> ibo,
           std::uint32_t vertices,std::uint32_t indices,const math::BoundingSphere& bounds,MeshVertexFormat format)
    : m_vbo(std::move(vbo)),m_ibo(std::move(ibo)),m_vertexCount(vertices),m_indexCount(indices),m_bounds(bounds),m_vertexFormat(format) {}
Mesh::Mesh(Context& ctx,const Vertex*,std::size_t vertices,const std::uint32_t*,
           std::size_t indices,MeshVertexFormat format,bool,std::vector<MeshChunk> chunks)
    : m_vbo(std::make_shared<Buffer>(ctx,vertices*(format==MeshVertexFormat::Rigid32 ? sizeof(RigidVertex32) : sizeof(Vertex)),
                                    VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,BufferLocation::DeviceLocal)),
      m_ibo(std::make_shared<Buffer>(ctx,indices*sizeof(std::uint32_t),VK_BUFFER_USAGE_INDEX_BUFFER_BIT,BufferLocation::DeviceLocal)),
      m_vertexCount(static_cast<std::uint32_t>(vertices)),m_indexCount(static_cast<std::uint32_t>(indices)),
      m_bounds{math::vec3(0),1},m_chunks(std::move(chunks)),m_vertexFormat(format) {}
Mesh::Mesh(Context&,std::shared_ptr<Buffer> vbo,std::shared_ptr<Buffer> ibo,
           const Vertex*,std::size_t vertices,const std::uint32_t*,std::size_t indices,
           std::int32_t,std::uint32_t,MeshVertexFormat format,std::vector<MeshChunk> chunks)
    : m_vbo(std::move(vbo)),m_ibo(std::move(ibo)),
      m_vertexCount(static_cast<std::uint32_t>(vertices)),m_indexCount(static_cast<std::uint32_t>(indices)),
      m_bounds{math::vec3(0),1},m_chunks(std::move(chunks)),m_vertexFormat(format) {}
AsyncUploader::AsyncUploader(const Context& ctx,const AsyncUploaderConfig& cfg) : m_ctx(ctx),m_cfg(cfg) {}
AsyncUploader::~AsyncUploader() = default;
void AsyncUploader::uploadBuffer(const Buffer& dst,std::size_t offset,std::size_t size,const void* data,
                                 VkPipelineStageFlags2 stage,VkAccessFlags2 access) {
    check(offset<=dst.size() && size<=dst.size()-offset,"unexpected upload range");
    const auto* p=static_cast<const unsigned char*>(data);
    std::lock_guard lock(captureMutex);
    uploads.push_back({&dst,offset,{p,p+size},stage,access});
}
}
namespace mgfx {
void MaterialLibrary::releaseMaterial(MaterialHandle) noexcept { std::abort(); }
}
namespace mgfx::scene {
void DecodedImage::Deleter::operator()(std::uint8_t* p) const noexcept { delete[] p; }
}
namespace {
scene::Scene source() {
    scene::Scene s;
    s.meshes.resize(1); s.materials.resize(1);
    auto& mesh=s.meshes[0]; mesh.vertices.resize(3); mesh.indices={0,1,2};
    mesh.vertices[0].position={0,0,0}; mesh.vertices[1].position={1,0,0}; mesh.vertices[2].position={0,1,0};
    for (auto& v:mesh.vertices) {
        v.normal={0,0,1}; v.uv={0,0}; v.color={1,1,1,1}; v.tangent={1,0,0,1};
        v.joints={0,0,0,0}; v.weights={0,0,0,0};
    }
    return s;
}
scene::SceneObject richObject() {
    scene::SceneObject o; o.mesh=0; o.material=0;
    o.transform=glm::translate(math::mat4(1),math::vec3(3,2,1))*glm::rotate(math::mat4(1),0.7f,math::vec3(0,0,1));
    o.baseColorTint={0.5f,0.75f,0.25f,0.8f};
    vk::InstanceData a,b;
    a.model=glm::translate(math::mat4(1),math::vec3(1,0,0))*glm::scale(math::mat4(1),math::vec3(2,1,1));
    b.model=glm::translate(math::mat4(1),math::vec3(0,2,0))*glm::rotate(math::mat4(1),0.3f,math::vec3(0,1,0));
    a.baseColorTint={0.2f,0.4f,0.6f,0.8f}; b.baseColorTint={0.7f,0.3f,0.8f,0.4f};
    a.pbrOverride={0.1f,0.2f,std::bit_cast<float>(0x7fc01234u),0.3f};
    b.pbrOverride={0.4f,0.5f,std::bit_cast<float>(37u),0.6f};
    a.velocity={1,2,3,4}; b.velocity={5,6,7,8};
    o.instanceAttributes={a,b};
    o.instanceTransforms={glm::translate(math::mat4(1),math::vec3(20,0,0))};
    o.instanceTints={{9,9,9,9}}; o.instancePbrOverrides={{9,9,9,9}};
    return o;
}
struct Adopted {
    vk::Context ctx;
    core::TaskGraph tasks{1};
    vk::AsyncUploader uploader{ctx};
    scene::SceneHandle handle;
    explicit Adopted(const scene::Scene& s) {
        { std::lock_guard lock(captureMutex); uploads.clear(); }
        handle.meshes.push_back(std::make_unique<vk::Mesh>(ctx,std::shared_ptr<vk::Buffer>{},std::shared_ptr<vk::Buffer>{},3,3,
            math::BoundingSphere{math::vec3(0),1.0f}));
        handle.materials.push_back(42);
        scene_adopt::AdoptionJobWindow jobs{4,1024,4096};
        std::exception_ptr error;
        try { scene_adopt::buildObjectsAndStaticBatches(s,ctx,tasks,uploader,false,1,handle,jobs); }
        catch (...) { error=std::current_exception(); }
        // The host uploader copies synchronously. Retire workers before their
        // futures and the borrowed handle or uploader can be destroyed.
        tasks.waitAll();
        jobs.drain();
        if (!error) error=jobs.failure();
        if (error) std::rethrow_exception(error);
    }
    std::vector<vk::InstanceData> uploaded() const {
        std::lock_guard lock(captureMutex);
        check(uploads.size()==1 && uploads[0].dst==handle.staticInstanceBuffer.get(),"wrong static upload destination");
        check(uploads[0].bytes.size()%sizeof(vk::InstanceData)==0,"wrong static upload size");
        check(uploads[0].stage==scene_adopt::kMeshConsumerStage && uploads[0].access==scene_adopt::kInstanceConsumerAccess,"wrong static upload synchronization");
        std::vector<vk::InstanceData> result(uploads[0].bytes.size()/sizeof(vk::InstanceData));
        std::memcpy(result.data(),uploads[0].bytes.data(),uploads[0].bytes.size()); return result;
    }
};
void staticRich(bool attributesOnly=false) {
    auto s=source(); auto o=richObject();
    if (attributesOnly) { o.instanceTransforms.clear(); o.instanceTints.clear(); o.instancePbrOverrides.clear(); }
    s.objects.push_back(o); Adopted a(s);
    check(a.handle.objects.size()==1 && a.handle.objects[0].staticBatched,"opaque object not static");
    check(a.handle.staticOpaqueBatches.size()==1 && a.handle.staticOpaqueBatches[0].instanceCount==2,"static rich count differs");
    auto actual=a.uploaded(); check(actual.size()==2 && sizeof(vk::InstanceData)==112,"static rich upload byte count differs");
    math::BoundingSphere expectedBounds{};
    for (std::size_t i=0;i<2;++i) {
        auto expected=o.instanceAttributes[i]; expected.model=o.transform*expected.model; expected.baseColorTint*=o.baseColorTint;
        check(same(actual[i],expected),"static rich record differs");
        const auto bound=math::transformBoundingSphereWithWindSway({math::vec3(0),1},expected.model,false);
        expectedBounds=i==0?bound:math::mergeBoundingSpheres(expectedBounds,bound);
        const auto& aggregate=a.handle.staticOpaqueBatches[0].bounds;
        for (int axis=0;axis<3;++axis) for (float sign:{-1.0f,1.0f}) {
            math::vec4 point(0,0,0,1); point[axis]=sign;
            const auto transformed=math::vec3(expected.model*point);
            check(glm::length(transformed-aggregate.center)<=aggregate.radius+0.0001f,
                  "static batch bound misses transformed sphere point");
        }
    }
    const auto& bound=a.handle.staticOpaqueBatches[0].bounds;
    check(glm::length(bound.center-expectedBounds.center)<0.0001f && near(bound.radius,expectedBounds.radius),"static batch bounds differ");
    Submission draw; scene::detail::submitSceneHandle(draw,a.handle,placement,presentationTint);
    check(draw.staticCalls==1 && draw.dynamicCalls==0 && draw.buffer==a.handle.staticInstanceBuffer->handle() &&
          draw.count==2 && draw.first==a.handle.staticOpaqueBatches[0].firstInstance,
          "static replay buffer or range differs");
    check(glm::length(draw.bounds.center-bound.center)<0.0001f && near(draw.bounds.radius,bound.radius) &&
          same(draw.model,placement) && same(draw.tint,presentationTint),"static replay placement, tint or bounds differs");
}
void dynamicRich(bool blend,bool skin,bool attributesOnly=false) {
    auto s=source(); s.materials[0].alphaMode=blend?scene::AlphaMode::Blend:scene::AlphaMode::Opaque;
    auto o=richObject();
    if (attributesOnly) { o.instanceTransforms.clear(); o.instanceTints.clear(); o.instancePbrOverrides.clear(); }
    o.hasSkinning=skin; o.jointOffset=13; s.objects.push_back(o); Adopted a(s);
    const auto& result=a.handle.objects.at(0);
    check(!result.staticBatched && result.translucent==blend && result.hasSkinning==skin,"wrong dynamic classification");
    check(same(result.transform,o.transform) && same(result.baseColorTint,o.baseColorTint),"dynamic group data differs");
    check(result.instances.size()==2,"dynamic rich count differs");
    for (std::size_t i=0;i<2;++i) {
        auto expected=o.instanceAttributes[i]; if(skin) expected.pbrOverride.z=std::bit_cast<float>(o.jointOffset);
        check(same(result.instances[i],expected),"dynamic rich record differs");
        check(same(scene::makeDynamicInstance(o,i),expected),"dynamic helper rich record differs");
    }
    Submission draw; scene::detail::submitSceneHandle(draw,a.handle,placement,presentationTint);
    check(draw.dynamicCalls==1 && draw.staticCalls==0 && draw.translucent==blend &&
          draw.options.hasSkinning==skin && same(draw.model,placement*o.transform) &&
          same(draw.tint,o.baseColorTint*presentationTint) && draw.instances.size()==2,
          "dynamic replay metadata differs");
    for (std::size_t i=0;i<2;++i)
        check(same(draw.instances[i],result.instances[i]),"dynamic replay record differs");
}
void legacy() {
    for (int mode=0;mode<3;++mode) for (bool blend:{false,true}) {
        auto s=source(); s.materials[0].alphaMode=blend?scene::AlphaMode::Blend:scene::AlphaMode::Opaque;
        scene::SceneObject o; o.mesh=0; o.material=0; o.transform=glm::translate(math::mat4(1),math::vec3(3,0,0));
        o.baseColorTint={0.5f,0.7f,0.9f,1};
        if(mode==1) o.instanceTransforms={glm::translate(math::mat4(1),math::vec3(0,2,0))};
        if(mode==2) { o.instanceTints={{0.2f,0.3f,0.4f,1}}; o.instancePbrOverrides={{0.5f,0.6f,std::bit_cast<float>(0x7fc01234u),0.7f}}; }
        s.objects.push_back(o); Adopted a(s); vk::InstanceData expected;
        if(mode==1) expected.model=o.instanceTransforms[0];
        if(mode==2) { expected.baseColorTint=o.instanceTints[0]; expected.pbrOverride=o.instancePbrOverrides[0]; }
        if(blend) {
            const auto& instances=a.handle.objects[0].instances;
            if(mode==0) check(instances.empty(),"legacy empty dynamic changed");
            else check(instances.size()==1 && same(instances[0],expected),"legacy dynamic record differs");
        } else {
            expected.model=o.transform*expected.model; expected.baseColorTint*=o.baseColorTint;
            const auto records=a.uploaded(); check(records.size()==1 && same(records[0],expected),"legacy static record differs");
        }
    }
}
void individualReplay() {
    auto s=source();
    // The invalid authored entry must not shift the identity of adopted entries.
    s.objects.emplace_back();
    auto ordinary=richObject();
    ordinary.instanceAttributes.resize(1);
    ordinary.instanceAttributes[0].velocity.x=1000;
    s.objects.push_back(ordinary);
    auto individual=richObject();
    individual.preserveIndividualReplay=true;
    individual.instanceAttributes.clear();
    for (int i=0;i<72;++i) {
        vk::InstanceData record;
        const float x=i<70 ? 1.0f+0.01f*static_cast<float>(i) : 100.0f*static_cast<float>(i-69);
        record.model=glm::translate(math::mat4(1),math::vec3(x,0,0));
        record.baseColorTint={0.2f+0.001f*static_cast<float>(i),0.4f,0.6f,0.8f};
        record.pbrOverride={0.1f,0.2f,std::bit_cast<float>(37u),0.3f};
        record.velocity={static_cast<float>(i),2,3,4};
        individual.instanceAttributes.push_back(record);
    }
    s.objects.push_back(individual);
    ordinary.instanceAttributes[0].velocity.x=1001;
    s.objects.push_back(ordinary);
    s.objects.emplace_back(); // An invalid object in the middle of the source range.
    auto other=richObject(); other.preserveIndividualReplay=true;
    other.instanceAttributes.resize(1); other.instanceAttributes[0].velocity.x=2000;
    s.objects.push_back(other);
    auto dynamic=richObject(); dynamic.hasSkinning=true; dynamic.jointOffset=13;
    s.objects.push_back(dynamic);

    Adopted a(s);
    const auto& h=a.handle;
    check(h.objects.size()==5,"invalid leading source object was adopted");
    const std::size_t sourceOrdinals[]={1,2,3,5,6};
    for (std::size_t i=0;i<h.objects.size();++i)
        check(h.objects[i].sourceObjectIndex==sourceOrdinals[i],"source object ordinal differs");
    const auto range=h.objectsInSourceRange(2,3);
    check(range.size()==2 && &range[0]==&h.objects[1] && &range[1]==&h.objects[2],
          "source range did not preserve adjacent adopted objects");
    const auto adjacent=h.objectsInSourceRange(5,1);
    check(adjacent.size()==1 && &adjacent[0]==&h.objects[3],"adjacent source range differs");
    check(h.objectsInSourceRange(0,1).empty() && h.objectsInSourceRange(4,1).empty() &&
          h.objectsInSourceRange(2,0).empty(),"empty source range differs");
    const auto wide=h.objectsInSourceRange(3,std::numeric_limits<std::size_t>::max());
    check(wide.size()==3 && &wide[0]==&h.objects[2] && &wide[2]==&h.objects[4] &&
          h.objectsInSourceRange(std::numeric_limits<std::size_t>::max(),
                                 std::numeric_limits<std::size_t>::max()).empty(),
          "overflow-safe source range differs");
    check(h.objects[0].staticBatched && h.objects[2].staticBatched &&
          h.objects[0].staticBatchCount==0 && h.objects[2].staticBatchCount==0,
          "ordinary static objects unexpectedly addressable");
    std::size_t ordinaryBatches=0;
    for (const auto& batch:h.staticOpaqueBatches)
        if (batch.instanceCount==2) ++ordinaryBatches;
    check(ordinaryBatches==1,"ordinary static objects did not merge");

    const auto& owned=h.objects[1];
    const auto& otherOwned=h.objects[3];
    check(owned.staticBatched && owned.staticBatchCount==4 &&
          owned.firstStaticBatch<=h.staticOpaqueBatches.size() &&
          owned.staticBatchCount<=h.staticOpaqueBatches.size()-owned.firstStaticBatch,
          "individual spatial batch range differs");
    check(otherOwned.staticBatched && otherOwned.staticBatchCount==1 &&
          otherOwned.firstStaticBatch<h.staticOpaqueBatches.size() &&
          (otherOwned.firstStaticBatch<owned.firstStaticBatch ||
           otherOwned.firstStaticBatch>=owned.firstStaticBatch+owned.staticBatchCount),
          "individual owners share batch ranges");
    const auto records=a.uploaded();
    check(records.size()==75,"individual static upload size differs");
    std::vector<bool> seen(individual.instanceAttributes.size());
    std::size_t ownedRecords=0;
    for (std::size_t i=0;i<owned.staticBatchCount;++i) {
        const auto& batch=h.staticOpaqueBatches[owned.firstStaticBatch+i];
        check(batch.instanceCount>0 && batch.instanceCount<=64 &&
              batch.firstInstance<=records.size() && batch.instanceCount<=records.size()-batch.firstInstance,
              "individual batch instance range invalid");
        for (std::size_t j=0;j<batch.instanceCount;++j) {
            const auto& record=records[batch.firstInstance+j];
            const auto id=static_cast<std::size_t>(record.velocity.x);
            check(id<seen.size() && !seen[id],"individual batch contains another owner or duplicate");
            seen[id]=true; ++ownedRecords;
            auto expected=individual.instanceAttributes[id];
            expected.model=individual.transform*expected.model;
            expected.baseColorTint*=individual.baseColorTint;
            check(same(record,expected),"individual static upload record differs");
            const auto sphere=math::transformBoundingSphereWithWindSway({math::vec3(0),1},expected.model,false);
            check(glm::length(sphere.center-batch.bounds.center)+sphere.radius<=batch.bounds.radius+0.0002f,
                  "individual static batch bound misses instance");
        }
    }
    check(ownedRecords==72,"individual batches omitted records");
    const auto& otherBatch=h.staticOpaqueBatches[otherOwned.firstStaticBatch];
    check(otherBatch.instanceCount==1 && otherBatch.firstInstance<records.size() &&
          near(records[otherBatch.firstInstance].velocity.x,2000),"other individual owner batch differs");

    ArcLengthPulseParams pulse{}; pulse.wavePhase=0.25f; pulse.pulseAmplitude=0.75f; pulse.solitonWidth=0.2f;
    Submission draw;
    check(scene::detail::submitSceneObject(draw,h,1,placement,presentationTint,2.5f,false,pulse),
          "individual static replay rejected");
    check(draw.staticCalls==4 && draw.dynamicCalls==0,"individual replay emitted wrong batch count");
    for (std::size_t i=0;i<draw.staticSubmissions.size();++i) {
        const auto& call=draw.staticSubmissions[i];
        const auto& batch=h.staticOpaqueBatches[owned.firstStaticBatch+i];
        check(call.buffer==h.staticInstanceBuffer->handle() && call.first==batch.firstInstance &&
              call.count==batch.instanceCount && same(call.model,placement) && same(call.tint,presentationTint) &&
              glm::length(call.bounds.center-batch.bounds.center)<0.0001f && near(call.bounds.radius,batch.bounds.radius),
              "individual replay range, placement, tint or bounds differs");
        check(!call.options.hasSkinning && !call.options.features.windSway && !call.options.features.shadows &&
              near(call.options.features.emissiveScale,2.5f) && call.options.features.arcLengthPulse &&
              near(call.options.features.arcLengthPulse->wavePhase,pulse.wavePhase) &&
              near(call.options.features.arcLengthPulse->pulseAmplitude,pulse.pulseAmplitude) &&
              near(call.options.features.arcLengthPulse->solitonWidth,pulse.solitonWidth),
              "individual replay options differ");
    }
    Submission otherDraw;
    check(scene::detail::submitSceneObject(otherDraw,h,3) && otherDraw.staticCalls==1 &&
          otherDraw.dynamicCalls==0 && otherDraw.first==otherBatch.firstInstance &&
          otherDraw.count==otherBatch.instanceCount,"other individual replay range differs");
    Submission rejected;
    check(!scene::detail::submitSceneObject(rejected,h,0) &&
          !scene::detail::submitSceneObject(rejected,h,2) &&
          !scene::detail::submitSceneObject(rejected,h,h.objects.size()) &&
          !scene::detail::submitSceneObject(rejected,h,std::numeric_limits<std::size_t>::max()) &&
          rejected.staticCalls==0 && rejected.dynamicCalls==0,
          "invalid or merged object replay submitted calls");
    const auto savedCount=a.handle.objects[1].staticBatchCount;
    a.handle.objects[1].staticBatchCount=std::numeric_limits<std::size_t>::max();
    check(!scene::detail::submitSceneObject(rejected,h,1) && rejected.staticCalls==0 &&
          rejected.dynamicCalls==0,"invalid individual batch range submitted calls");
    a.handle.objects[1].staticBatchCount=savedCount;
    Submission dynamicDraw;
    check(scene::detail::submitSceneObject(dynamicDraw,h,4,placement,presentationTint,2.5f,false,pulse) &&
          dynamicDraw.staticCalls==0 && dynamicDraw.dynamicCalls==1 && !dynamicDraw.translucent &&
          dynamicDraw.options.hasSkinning && !dynamicDraw.options.features.shadows &&
          near(dynamicDraw.options.features.emissiveScale,2.5f) && dynamicDraw.options.features.arcLengthPulse &&
          same(dynamicDraw.model,placement*dynamic.transform) && same(dynamicDraw.tint,presentationTint*dynamic.baseColorTint) &&
          dynamicDraw.instances.size()==dynamic.instanceAttributes.size(),"individual dynamic replay differs");
    for (std::size_t i=0;i<dynamicDraw.instances.size();++i) {
        auto expected=dynamic.instanceAttributes[i]; expected.pbrOverride.z=std::bit_cast<float>(dynamic.jointOffset);
        check(same(dynamicDraw.instances[i],expected),"individual dynamic replay record differs");
    }
    Submission whole;
    scene::detail::submitSceneHandle(whole,h);
    check(whole.staticSubmissions.size()==h.staticOpaqueBatches.size() && whole.dynamicCalls==1,
          "whole-scene replay duplicated or omitted owned batches");
    for (std::size_t i=0;i<h.staticOpaqueBatches.size();++i) {
        const auto& call=whole.staticSubmissions[i];
        const auto& batch=h.staticOpaqueBatches[i];
        check(call.first==batch.firstInstance && call.count==batch.instanceCount &&
              call.buffer==h.staticInstanceBuffer->handle(),"whole-scene batch range differs");
    }
}
void temporalSceneReplay() {
    vk::Context ctx;
    scene::SceneHandle h;
    h.meshes.push_back(std::make_unique<vk::Mesh>(ctx,std::shared_ptr<vk::Buffer>{},std::shared_ptr<vk::Buffer>{},3,3,
        math::BoundingSphere{math::vec3(0),1.0f}));
    h.materials.push_back(42);
    scene::SceneHandle::Object object{};
    object.meshIndex=0; object.materialIndex=0;
    object.transform=glm::translate(math::mat4(1),math::vec3(2,3,4));
    object.baseColorTint={0.7f,0.8f,0.9f,0.5f};
    object.temporalObject={91,7}; object.windSway=true; object.castShadows=false;
    h.objects.push_back(object);
    ArcLengthPulseParams pulse{}; pulse.wavePhase=0.3f; pulse.pulseAmplitude=0.5f;
    for (bool translucent:{false,true}) {
        h.objects[0].translucent=translucent;
        Submission out;
        check(scene::detail::submitSceneObject(out,h,0,placement,presentationTint,2.5f,true,pulse),"direct scene replay rejected");
        check(out.directCalls==1 && out.dynamicCalls==0 && out.staticCalls==0 && out.translucent==translucent,
              "wrong direct scene replay path");
        check(out.options.temporalObject==object.temporalObject && !out.options.hasSkinning &&
              out.options.features.windSway && !out.options.features.shadows &&
              near(out.options.features.emissiveScale,2.5f) && out.options.features.arcLengthPulse &&
              near(out.options.features.arcLengthPulse->wavePhase,pulse.wavePhase) &&
              same(out.model,placement*object.transform) && same(out.tint,presentationTint*object.baseColorTint),
              "direct scene replay lost identity or options");
        h.objects[0].hasSkinning=true;
        Submission skin;
        check(scene::detail::submitSceneObject(skin,h,0),"skinned scene replay rejected");
        check(skin.directCalls==1 && skin.options.hasSkinning && !skin.options.temporalObject.valid(),
              "skinned replay leaked rigid identity");
        h.objects[0].hasSkinning=false;
        h.objects[0].instances.emplace_back();
        Submission instances;
        check(scene::detail::submitSceneObject(instances,h,0),"instanced scene replay rejected");
        check(instances.dynamicCalls==1 && instances.translucent==translucent &&
              !instances.options.temporalObject.valid(),"instanced replay leaked rigid identity");
        h.objects[0].instances.clear();
    }
    h.staticInstanceBuffer=std::make_shared<vk::Buffer>(ctx,sizeof(vk::InstanceData),
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,vk::BufferLocation::HostVisible);
    scene::SceneHandle::StaticBatch batch{}; batch.instanceCount=1;
    h.staticOpaqueBatches.push_back(batch);
    h.objects[0].staticBatched=true; h.objects[0].firstStaticBatch=0; h.objects[0].staticBatchCount=1;
    Submission resident;
    check(scene::detail::submitSceneObject(resident,h,0),"static scene replay rejected");
    check(resident.staticCalls==1 && !resident.options.temporalObject.valid(),"static replay leaked rigid identity");
}
void exactUploadRanges() {
    auto s=source();
    s.meshes.push_back(s.meshes[0]);
    s.materials.resize(2);
    s.materials[1].analyticUnlitGuides=true;
    scene::SceneObject first; first.mesh=0; first.material=0;
    first.instanceTransforms={math::mat4(1)};
    scene::SceneObject second=first; second.mesh=1; second.material=0;
    scene::SceneObject standard=first; standard.material=1;
    s.objects={first,second,standard};
    vk::Context ctx; core::TaskGraph tasks{2}; vk::AsyncUploader uploader{ctx};
    scene::SceneHandle handle;
    scene_adopt::AdoptionJobWindow jobs{8,1024,4096};
    std::vector<BufferAcquire> acquires;
    { std::lock_guard lock(captureMutex); uploads.clear(); }
    scene_adopt::prepareCandidateMeshes(s,ctx,tasks,uploader,handle,jobs,true,&acquires);
    // The first two compact meshes share arenas; each has its own exact release.
    check(acquires.size()==4 && acquires[0].buffer==acquires[2].buffer &&
          acquires[1].buffer==acquires[3].buffer &&
          acquires[0].offset==0 && acquires[0].size==3*sizeof(vk::RigidVertex32) &&
          acquires[2].offset==acquires[0].size && acquires[2].size==acquires[0].size &&
          acquires[1].offset==0 && acquires[1].size==3*sizeof(std::uint32_t) &&
          acquires[3].offset==acquires[1].size && acquires[3].size==acquires[1].size,
          "shared mesh release ranges differ");
    scene_adopt::buildObjectsAndStaticBatches(s,ctx,tasks,uploader,false,1,handle,jobs,true,nullptr,&acquires);
    tasks.waitAll(); jobs.drain();
    if (jobs.failure()) std::rethrow_exception(jobs.failure());
    check(acquires.size()==6 && acquires[4].buffer==acquires[5].buffer &&
          acquires[4].buffer==handle.staticInstanceBuffer && acquires[4].offset==0 &&
          acquires[4].size==2*sizeof(vk::StaticAffineInstance64) &&
          acquires[5].offset==256 && acquires[5].size==sizeof(vk::InstanceData),
          "mixed instance releases must exclude alignment gap");
    auto sameFamily = scene_adopt::buildCrossQueueAcquires(s,ctx,{},handle,acquires);
    check(sameFamily.buffers.empty(),"same family must not acquire ownership");
    ctx.dev.families.transfer=1;
    auto crossFamily = scene_adopt::buildCrossQueueAcquires(s,ctx,{},handle,acquires);
    check(crossFamily.buffers.size()==acquires.size(),"cross-family handoff lost releases");
    for (std::size_t i=0; i<acquires.size(); ++i)
        check(crossFamily.buffers[i].buffer==acquires[i].buffer &&
              crossFamily.buffers[i].offset==acquires[i].offset &&
              crossFamily.buffers[i].size==acquires[i].size,
              "adoption changed an upload range");
    std::lock_guard lock(captureMutex);
    check(uploads.size()==acquires.size(),"release/acquire count differs");
    for (const auto& acquire:acquires) {
        const auto count=std::count_if(uploads.begin(),uploads.end(),[&](const Upload& upload) {
            return upload.dst==acquire.buffer.get() && upload.offset==acquire.offset &&
                   upload.bytes.size()==acquire.size && upload.stage==acquire.dstStageMask &&
                   upload.access==acquire.dstAccessMask;
        });
        check(count==1,"actual upload and acquire descriptor differ");
    }
}
void validation() {
    auto s=source(); s.objects.push_back(richObject());
    check(!scene::validateScene(s).hasErrors(),"finite rich baseline rejected");
    const float nan=std::numeric_limits<float>::quiet_NaN();
    for(int field=0;field<6;++field) {
        auto bad=s;
        auto& v=bad.objects[0].instanceAttributes[0];
        switch(field) { case 0:v.model[1][2]=nan;break; case 1:v.baseColorTint.x=nan;break;
          case 2:v.pbrOverride.x=nan;break; case 3:v.pbrOverride.y=nan;break;
          case 4:v.pbrOverride.w=nan;break; default:v.velocity.w=nan; }
        check(scene::validateScene(bad).hasErrors(),"invalid rich field accepted");
    }
    auto bad=s; bad.objects[0].baseColorTint.x=std::numeric_limits<float>::max();
    bad.objects[0].instanceAttributes[0].baseColorTint.x=2;
    check(scene::validateScene(bad).hasErrors(),"overflowing composed rich tint accepted");
    bool rejected=false;
    try { Adopted ignored(bad); } catch(const std::invalid_argument&) { rejected=true; }
    check(rejected,"builder accepted overflowing static rich tint");
    auto overflowModel=s; overflowModel.objects[0].transform=math::mat4(1);
    overflowModel.objects[0].transform[0][0]=std::numeric_limits<float>::max();
    overflowModel.objects[0].instanceAttributes[0].model=math::mat4(1);
    overflowModel.objects[0].instanceAttributes[0].model[0][0]=2;
    check(scene::validateScene(overflowModel).hasErrors(),"overflowing composed rich model accepted");
    auto late=s; late.objects[0].instanceAttributes[1].velocity.y=nan;
    check(scene::validateScene(late).hasErrors(),"invalid later rich record accepted");
    auto shadowed=s; shadowed.objects[0].instanceTransforms[0][0][0]=nan;
    shadowed.objects[0].instanceTints[0].x=nan; shadowed.objects[0].instancePbrOverrides[0].x=nan;
    check(!scene::validateScene(shadowed).hasErrors(),"shadowed legacy inputs rejected");
    shadowed.objects[0].instanceAttributes.clear();
    check(scene::validateScene(shadowed).hasErrors(),"invalid active legacy inputs accepted");
    auto legacy=s; legacy.objects[0].instanceAttributes.clear();
    legacy.objects[0].instancePbrOverrides[0].z=std::bit_cast<float>(0x7fc01234u);
    check(!scene::validateScene(legacy).hasErrors(),"reserved legacy palette bits rejected");
}
}
int main() {
    try {
        mgfx::log::setSink([](auto,auto,auto){});
        staticRich(); staticRich(true); dynamicRich(true,false); dynamicRich(true,false,true);
        dynamicRich(false,true); dynamicRich(true,true); legacy(); individualReplay(); temporalSceneReplay(); validation(); exactUploadRanges();
        std::cout << "scene instance adoption passed\n"; return 0;
    } catch(const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
