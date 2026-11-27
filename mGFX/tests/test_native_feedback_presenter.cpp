// Real presenter and Image/Buffer/Pipeline declarations, backed by deterministic
// host doubles. Callback settlement models queue acceptance, not GPU fences.
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>
#include "mgfx/vk/Context.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/vk/Swapchain.h"
#define private public
#include "mgfx/vk/Image.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Pipeline.h"
#undef private
#include "epi/presentation/vulkan_feedback_presenter.hpp"
#include <cassert>
#include <iostream>

using namespace epi;
using namespace epi::presentation;
template<class T> T handle(std::uintptr_t n) { return reinterpret_cast<T>(n); }
static std::uintptr_t nextHandle = 100;
static unsigned copies = 0, writes = 0, draws = 0, clears = 0, bindings = 0;
static constexpr VkFormatFeatureFlags fullFeatures = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
    VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
static VkFormatFeatureFlags features16 = fullFeatures, features32 = fullFeatures;
static VkImageView lastView{};
static VkSampler lastSampler{};

namespace mgfx::vk {
[[noreturn]] void throwVk(const char*, VkResult, const char*, int) { throw std::runtime_error("Vulkan stub failure"); }
Image::Image(Context& ctx, const CreateInfo& info) : m_ctx(&ctx), m_info(info) {
 m_image=::handle<VkImage>(nextHandle++); m_view=::handle<VkImageView>(nextHandle++);
 m_sampler=info.createSampler ? ::handle<VkSampler>(nextHandle++) : VK_NULL_HANDLE;
 m_mipLevels=info.explicitMipLevels ? info.explicitMipLevels : 1;
 if (info.createSampler) m_samplerState = SamplerState{
     .magFilter=info.magFilter, .minFilter=info.minFilter, .mipmapMode=info.mipmapMode,
     .addressU=info.addressU, .addressV=info.addressV, .addressW=info.addressW,
     .maxLod=info.maxLod};
}
Image::~Image() = default;
Buffer::Buffer(Context& ctx, VkDeviceSize size, VkBufferUsageFlags usage, BufferLocation location, bool)
 : m_ctx(&ctx), m_buffer(::handle<VkBuffer>(nextHandle++)), m_size(size), m_usage(usage), m_location(location) {}
Buffer::~Buffer() = default;
void Buffer::write(const void*, VkDeviceSize, VkDeviceSize) { ++writes; }
Pipeline::Pipeline(Context& ctx, const CreateInfo&) : m_ctx(&ctx) {
 m_pipeline=::handle<VkPipeline>(nextHandle++); m_pipelineLayout=::handle<VkPipelineLayout>(nextHandle++);
}
Pipeline::~Pipeline() = default;
void Pipeline::bindAndSetViewport(VkCommandBuffer, VkExtent2D, VkOffset2D) const {}
}
extern "C" {
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice, VkFormat format, VkFormatProperties* p) { *p={}; p->optimalTilingFeatures=format==VK_FORMAT_R16G16B16A16_SFLOAT ? features16 : format==VK_FORMAT_R32G32B32A32_SFLOAT ? features32 : 0; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo*, const VkAllocationCallbacks*, VkDescriptorSetLayout* out) { *out=::handle<VkDescriptorSetLayout>(nextHandle++); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout, const VkAllocationCallbacks*) {}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorPool(VkDevice, const VkDescriptorPoolCreateInfo*, const VkAllocationCallbacks*, VkDescriptorPool* out) { *out=::handle<VkDescriptorPool>(nextHandle++); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorPool(VkDevice, VkDescriptorPool, const VkAllocationCallbacks*) {}
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateDescriptorSets(VkDevice, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* sets) { for(unsigned i=0;i<info->descriptorSetCount;++i) sets[i]=::handle<VkDescriptorSet>(nextHandle++); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, uint32_t count, const VkWriteDescriptorSet* info, uint32_t, const VkCopyDescriptorSet*) { assert(count==1 && info->pImageInfo); ++bindings; lastView=info->pImageInfo->imageView; lastSampler=info->pImageInfo->sampler; }
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo*) {}
VKAPI_ATTR void VKAPI_CALL vkCmdCopyBufferToImage(VkCommandBuffer, VkBuffer, VkImage, VkImageLayout, uint32_t, const VkBufferImageCopy*) { ++copies; }
VKAPI_ATTR void VKAPI_CALL vkCmdBeginRendering(VkCommandBuffer, const VkRenderingInfo* info) { assert(info->pColorAttachments->loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR); ++clears; }
VKAPI_ATTR void VKAPI_CALL vkCmdEndRendering(VkCommandBuffer) {}
VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t, uint32_t, const VkDescriptorSet*, uint32_t, const uint32_t*) {}
VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags, uint32_t, uint32_t, const void*) {}
VKAPI_ATTR void VKAPI_CALL vkCmdDraw(VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) { ++draws; }
}

namespace {
using namespace mgfx::vk;
const FeedbackPresentationIntent intent{};
FrameContext frame(unsigned slot=0) { return {::handle<VkCommandBuffer>(1),::handle<VkImage>(2),::handle<VkImageView>(3),{128,128},slot}; }
Image::CreateInfo info(VkFormat format=VK_FORMAT_R16G16B16A16_SFLOAT) {
 Image::CreateInfo v; v.width=8; v.height=4; v.format=format; return v;
}
NativeFeedbackImage nativeWithInfo(Context& ctx, const Image::CreateInfo& create) {
 return {std::make_shared<Image>(ctx,create), {0, 7, 8, 4, 0.0f,
   create.format==VK_FORMAT_R16G16B16A16_SFLOAT ? FeedbackFieldFormat::Rgba16Linear : FeedbackFieldFormat::Rgba32Linear, "native"}};
}
NativeFeedbackImage native(Context& ctx, VkFormat format=VK_FORMAT_R16G16B16A16_SFLOAT) {
 return nativeWithInfo(ctx,info(format));
}
FeedbackFieldDelivery host() {
 FeedbackFieldDelivery f; f.descriptor={1,7,8,4,0.0f,FeedbackFieldFormat::Rgba32Linear,"host"};
 f.hostLinearRgba.resize(8*4*4); return f;
}
void basic() {
 Context ctx; Swapchain swap; FrameLoop loop; VulkanFeedbackPresenter p(ctx,swap,loop,{"fixture"});
 for(auto format : {VK_FORMAT_R16G16B16A16_SFLOAT,VK_FORMAT_R32G32B32A32_SFLOAT}) {
  auto image=native(ctx,format); auto copyBefore=copies; auto writeBefore=writes;
  auto r=p.record_native(frame(),&image,intent);
  assert(r.status==FeedbackRecordStatus::Selected && r.generation==0 && r.resetEpoch==7);
  assert(lastView==image.owner->view() && lastSampler==image.owner->sampler());
  assert(copies==copyBefore && writes==writeBefore && p.submittedUploads()==0);
  loop.settle(true);
 }
}
void lifetimeForOutcome(bool accepted) {
 Context ctx; Swapchain swap; FrameLoop loop; VulkanFeedbackPresenter p(ctx,swap,loop,{"fixture"});
 auto n=native(ctx); std::weak_ptr<Image> weak=n.owner;
 assert(p.record_native(frame(),&n,intent).status==FeedbackRecordStatus::Selected);
 n.owner.reset(); loop.settle(accepted); assert(!weak.expired());
 assert(p.record_native(frame(1),nullptr,intent).status==FeedbackRecordStatus::NoDelivery);
 loop.settle(true); assert(!weak.expired());
 assert(p.record_native(frame(),nullptr,intent).status==FeedbackRecordStatus::NoDelivery);
 loop.settle(true); assert(weak.expired());
}
struct RecordCounts {
 unsigned bindings, draws, clears;
};
RecordCounts recordCounts() { return {bindings, draws, clears}; }
void assertUnchanged(RecordCounts before, const std::weak_ptr<Image>& owner) {
 assert(!owner.expired() && "rejected admission retained native owner");
 assert(bindings==before.bindings && draws==before.draws && clears==before.clears);
}
// A native selection is the only strong owner after the producer drops its copy.
// Rejected admissions must not retire it, even before the callback settles.
void rejectedAdmissionPreservesOwner(bool useNative, bool invalidFinalDelivery) {
 Context ctx; Swapchain swap; FrameLoop loop; VulkanFeedbackPresenter p(ctx,swap,loop,{"fixture"});
 auto n=native(ctx); std::weak_ptr<Image> weak=n.owner;
 assert(p.record_native(frame(),&n,intent).status==FeedbackRecordStatus::Selected);
 n.owner.reset();
 auto call=[&](const FrameContext& f, const FeedbackPresentationIntent& presentation) {
  if (useNative) (void)p.record_native(f,nullptr,presentation);
  else (void)p.record(f,nullptr,presentation);
 };
 auto rejectedIntent=[&] {
  auto malformed=intent; malformed.post.gamma=0.0f;
  auto before=recordCounts(); bool threw=false;
  try { call(frame(),malformed); } catch(const std::invalid_argument&) { threw=true; }
  assert(threw && "malformed presentation intent rejected");
  assertUnchanged(before,weak);
 };
 auto rejectedFrame=[&](FrameContext bad) {
  auto before=recordCounts(); bool threw=false;
  try { call(bad,intent); } catch(const std::logic_error&) { threw=true; }
  assert(threw && "invalid frame rejected");
  assertUnchanged(before,weak);
 };
 auto rejectedFrames=[&] {
  loop.active=false; rejectedFrame(frame()); loop.active=true;
  auto bad=frame(); bad.cmd=VK_NULL_HANDLE; rejectedFrame(bad);
  bad=frame(); bad.frameIndex=2; rejectedFrame(bad);
  bad=frame(); bad.swapchainImage=VK_NULL_HANDLE; rejectedFrame(bad);
  bad=frame(); bad.swapchainImageView=VK_NULL_HANDLE; rejectedFrame(bad);
  bad=frame(); bad.extent.width=0; rejectedFrame(bad);
  bad=frame(); bad.extent.height=0; rejectedFrame(bad);
 };
 rejectedIntent(); rejectedFrames();
 // A valid reentrant call reaches the pending guard before callback settlement.
 rejectedFrame(frame());
 loop.settle(true);
 rejectedIntent(); rejectedFrames();

 // An admitted visit to another slot cannot retire the selected slot's owner.
 auto before=recordCounts();
 if (useNative) assert(p.record_native(frame(1),nullptr,intent).status==FeedbackRecordStatus::NoDelivery);
 else assert(p.record(frame(1),nullptr,intent).status==FeedbackRecordStatus::NoDelivery);
 assert(!weak.expired() && bindings==before.bindings && draws==before.draws && clears==before.clears+1);

 // A valid return to the original fence-waited slot intentionally retires it,
 // even when the new delivery is null or invalid and the output is cleared.
 before=recordCounts();
 if (useNative) {
  NativeFeedbackImage bad{};
  const auto result=p.record_native(frame(),invalidFinalDelivery ? &bad : nullptr,intent);
  assert(result.status==(invalidFinalDelivery ? FeedbackRecordStatus::InvalidDelivery : FeedbackRecordStatus::NoDelivery));
 } else {
  FeedbackFieldDelivery bad{};
  const auto result=p.record(frame(),invalidFinalDelivery ? &bad : nullptr,intent);
  assert(result.status==(invalidFinalDelivery ? FeedbackRecordStatus::InvalidDelivery : FeedbackRecordStatus::NoDelivery));
 }
 assert(weak.expired() && bindings==before.bindings && draws==before.draws && clears==before.clears+1);
}
void rejected() {
 Context ctx, other; Swapchain swap; FrameLoop loop; VulkanFeedbackPresenter p(ctx,swap,loop,{"fixture"});
 auto n=native(ctx); auto first=p.record_native(frame(),&n,intent); assert(first.status==FeedbackRecordStatus::Selected);
 unsigned priorDraws=draws, priorBindings=bindings, priorClears=clears;
 bool threw=false; try { (void)p.record_native(frame(),&n,intent); } catch(const std::logic_error&) { threw=true; }
 assert(threw && draws==priorDraws && bindings==priorBindings && clears==priorClears);
 threw=false; try { (void)p.record(frame(),nullptr,intent); } catch(const std::logic_error&) { threw=true; }
 assert(threw && draws==priorDraws && bindings==priorBindings && clears==priorClears);
 loop.settle(true);
 auto invalid=[&](NativeFeedbackImage bad) { auto b=bindings; auto d=draws; auto r=p.record_native(frame(),&bad,intent); assert(r.status==FeedbackRecordStatus::InvalidDelivery && bindings==b && draws==d); loop.settle(true); };
 invalid(native(other));
 auto v=n; v.owner.reset(); invalid(v);
 v=n; v.descriptor.width++; invalid(v);
 v=n; v.descriptor.height++; invalid(v);
 v=n; v.descriptor.sourceStateId.clear(); invalid(v);
 v=n; v.descriptor.format=FeedbackFieldFormat::Rgba32Linear; invalid(v);
 v=n; v.descriptor.format=FeedbackFieldFormat::Rgba8Unorm; invalid(v);
 for(int test=0; test<7; ++test) {
  v=native(ctx); switch(test) {
   case 0: v.owner->m_image=VK_NULL_HANDLE; break;
   case 1: v.owner->m_view=VK_NULL_HANDLE; break;
   case 2: v.owner->m_sampler=VK_NULL_HANDLE; break;
   case 3: v.owner->m_info.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT; break;
   case 4: v.owner->m_info.aspect=VK_IMAGE_ASPECT_DEPTH_BIT; break;
   case 5: v.owner->m_mipLevels=2; break;
   case 6: v.owner->m_info.samples=VK_SAMPLE_COUNT_4_BIT; break;
  } invalid(v);
 }
 v=native(ctx); v.owner->m_info.depth=2; invalid(v);
}
void budgetAndCache() {
 Context ctx; Swapchain swap; FrameLoop loop; VulkanFeedbackPresenter p(ctx,swap,loop,{"fixture"});
 auto h=host(); auto a=p.record(frame(),&h,intent); assert(a.status==FeedbackRecordStatus::Selected && a.uploadRecorded); loop.settle(true);
 const auto hostView=lastView; const auto copyCount=copies; const auto writeCount=writes;
 auto n=native(ctx); auto nativeView=n.owner->view();
 loop.budget=false; auto b=bindings; auto r=p.record_native(frame(),&n,intent);
 assert(r.status==FeedbackRecordStatus::SubmissionBudgetUnavailable && bindings==b); loop.budget=true;
 auto refused=native(ctx); std::weak_ptr<Image> refusedWeak=refused.owner;
 loop.refuseInline=true; r=p.record_native(frame(),&refused,intent);
 assert(r.status==FeedbackRecordStatus::SubmissionBudgetUnavailable && bindings==b);
 refused.owner.reset(); assert(refusedWeak.expired()); loop.refuseInline=false;
 assert(p.record_native(frame(),&n,intent).status==FeedbackRecordStatus::Selected && lastView==nativeView); loop.settle(true);
 a=p.record(frame(),&h,intent); assert(a.status==FeedbackRecordStatus::Selected && !a.uploadRecorded);
 assert(lastView==hostView && copies==copyCount && writes==writeCount); loop.settle(true);
}
void sessionCache() {
 Context ctx; Swapchain swap; FrameLoop loop; VulkanFeedbackPresenter p(ctx,swap,loop,{"fixture"});
 auto h=host(); h.descriptor.producerSession=17;
 auto r=p.record(frame(),&h,intent);
 assert(r.status==FeedbackRecordStatus::Selected && r.producerSession==17 && r.uploadRecorded);
 loop.settle(true);
 r=p.record(frame(),&h,intent);
 assert(r.status==FeedbackRecordStatus::Selected && r.producerSession==17 && !r.uploadRecorded);
 loop.settle(true);

 auto next=h; next.descriptor.producerSession=42;
 r=p.record(frame(),&next,intent);
 assert(r.status==FeedbackRecordStatus::Selected && r.producerSession==42 && r.uploadRecorded);
 loop.settle(false);
 r=p.record(frame(),&h,intent);
 assert(r.status==FeedbackRecordStatus::Selected && r.producerSession==17 && !r.uploadRecorded);
 loop.settle(true);
 r=p.record(frame(),&next,intent);
 assert(r.status==FeedbackRecordStatus::Selected && r.producerSession==42 && r.uploadRecorded);
 loop.settle(true);
 r=p.record(frame(),&next,intent);
 assert(r.status==FeedbackRecordStatus::Selected && r.producerSession==42 && !r.uploadRecorded);
 loop.settle(true);
}
void nativeOnly() {
 features16=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT; features32=0;
 Context ctx; Swapchain swap; FrameLoop loop;
 VulkanFeedbackPresenter p(ctx,swap,loop,{"fixture",true,true,false});
 auto nearest=info(); nearest.minFilter=nearest.magFilter=VK_FILTER_NEAREST;
 nearest.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
 auto n=nativeWithInfo(ctx,nearest);
 assert(p.record_native(frame(),&n,intent).status==FeedbackRecordStatus::Selected); loop.settle(true);
 auto h=host(); assert(p.record(frame(),&h,intent).status==FeedbackRecordStatus::UnsupportedTransport); loop.settle(true);
 auto reject=[&](const NativeFeedbackImage& bad) {
  const auto beforeBindings=bindings, beforeDraws=draws;
  const auto result=p.record_native(frame(),&bad,intent);
  assert(result.status==FeedbackRecordStatus::InvalidDelivery && bindings==beforeBindings && draws==beforeDraws);
  loop.settle(true);
 };
 auto config=nearest; config.minFilter=VK_FILTER_LINEAR;
 auto linearMin=nativeWithInfo(ctx,config);
 const auto linearMinResult=p.record_native(frame(),&linearMin,intent);
 assert(linearMinResult.status==FeedbackRecordStatus::InvalidDelivery);
 loop.settle(true);
 config=nearest; config.magFilter=VK_FILTER_LINEAR; reject(nativeWithInfo(ctx,config));
 config=nearest; config.mipmapMode=VK_SAMPLER_MIPMAP_MODE_LINEAR; reject(nativeWithInfo(ctx,config));
 config=nearest; config.format=VK_FORMAT_R32G32B32A32_SFLOAT; reject(nativeWithInfo(ctx,config));
 auto unknown=nativeWithInfo(ctx,nearest); unknown.owner->m_samplerState.reset(); reject(unknown);
 auto comparison=nativeWithInfo(ctx,nearest); comparison.owner->m_samplerState->compareEnabled=true; reject(comparison);
 auto unnormalized=nativeWithInfo(ctx,nearest); unnormalized.owner->m_samplerState->unnormalizedCoordinates=true; reject(unnormalized);
 config=nearest; config.minFilter=VK_FILTER_CUBIC_EXT; reject(nativeWithInfo(ctx,config));
 config=nearest; config.magFilter=VK_FILTER_CUBIC_EXT; reject(nativeWithInfo(ctx,config));
 config=nearest; config.mipmapMode=static_cast<VkSamplerMipmapMode>(2); reject(nativeWithInfo(ctx,config));
 auto flagged=nativeWithInfo(ctx,nearest); flagged.owner->m_samplerState->flags=1U; reject(flagged);
 features16=fullFeatures; features32=fullFeatures;
}
}
int main() {
 basic(); lifetimeForOutcome(true); lifetimeForOutcome(false);
 for (bool nativeEntry : {false,true}) for (bool invalidFinal : {false,true})
  rejectedAdmissionPreservesOwner(nativeEntry,invalidFinal);
 rejected(); budgetAndCache(); sessionCache(); nativeOnly(); std::cout << "PASS presenter cases\n";
}
