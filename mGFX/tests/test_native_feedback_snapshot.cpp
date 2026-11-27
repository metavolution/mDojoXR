// Test-only owner construction avoids Vulkan allocation and a GPU. The real
// public declarations and extracted recorder/acceptance method bodies are used.
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#include <vulkan/vulkan.h>
#include <epi/pipeline/vulkan_feedback_invocation.hpp>
#include <epi/pipeline/derived_stage_dependencies.hpp>
#define private public
#include <epi/presentation/vulkan/canonical_feedback_field.hpp>
#undef private
#include <cassert>
#include <iostream>

using namespace epi;
using namespace epi::presentation::vulkan;

template<class T> T handle(std::uintptr_t value) { return reinterpret_cast<T>(value); }

struct BarrierCall {
  VkCommandBuffer command;
  VkPipelineStageFlags srcStage, dstStage;
  VkImageMemoryBarrier barrier;
};
struct CopyCall {
  VkCommandBuffer command;
  VkImage src, dst;
  VkImageLayout srcLayout, dstLayout;
  VkImageCopy region;
};
static std::vector<char> events;
static std::vector<BarrierCall> barriers;
static std::vector<CopyCall> copies;
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier(VkCommandBuffer command,
    VkPipelineStageFlags src, VkPipelineStageFlags dst, VkDependencyFlags flags,
    uint32_t memoryCount, const VkMemoryBarrier *, uint32_t bufferCount,
    const VkBufferMemoryBarrier *, uint32_t imageCount, const VkImageMemoryBarrier *images) {
  assert(flags == 0 && memoryCount == 0 && bufferCount == 0 && imageCount == 1 && images);
  events.push_back('B'); barriers.push_back({command, src, dst, images[0]});
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdCopyImage(VkCommandBuffer command,
    VkImage src, VkImageLayout srcLayout, VkImage dst, VkImageLayout dstLayout,
    uint32_t count, const VkImageCopy *regions) {
  assert(count == 1 && regions);
  events.push_back('C'); copies.push_back({command, src, dst, srcLayout, dstLayout, regions[0]});
}

namespace epi::presentation::vulkan {
// A lifecycle/resources double. All ten handles represent distinct private
// images, but no Vulkan resource is allocated, owned, destroyed or submitted.
struct CanonicalFeedbackField::Resources { std::array<VkImage, 10> images{}; };
CanonicalFeedbackField::CanonicalFeedbackField(VkPhysicalDevice, VkDevice, std::uint32_t,
    const CanonicalFeedbackConfig &config, const std::string &)
    : resources_(std::make_unique<Resources>()), identity_(41), extent_(config.extent), format_(config.format) {
  for (std::size_t i = 0; i < resources_->images.size(); ++i)
    resources_->images[i] = handle<VkImage>(100 + i);
  initialized_ = true; imageIndex_ = 0; generation_ = 7; resetEpoch_ = 3; revision_ = 9;
}
CanonicalFeedbackField::~CanonicalFeedbackField() = default;
#include "production_methods.inc"
} // namespace epi::presentation::vulkan

namespace {
const auto cmd = handle<VkCommandBuffer>(1);
const auto otherCmd = handle<VkCommandBuffer>(2);
const auto destination = handle<VkImage>(1000);
constexpr auto usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

CanonicalFeedbackSubmission token(const CanonicalFeedbackField &owner, VkCommandBuffer command = cmd,
    std::uint64_t identity = 41, std::uint64_t revision = 9, std::uint32_t index = 1) {
  return CanonicalFeedbackSubmission(&owner, identity, revision, command, index, 17, 5,
      {}, {}, {}, true, 0);
}
CanonicalFeedbackSnapshotTarget target(VkFormat format, VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED) {
  return {destination, {37, 37}, format, usage, layout};
}
void clearSink() { events.clear(); barriers.clear(); copies.clear(); }
struct State {
  bool initialized, diagnostic;
  std::uint32_t index;
  std::uint64_t generation, epoch, revision;
};
State state(const CanonicalFeedbackField &f) {
  return {f.initialized_, f.diagnosticActive_, f.imageIndex_, f.generation_, f.resetEpoch_, f.revision_};
}
void sameState(const CanonicalFeedbackField &f, State s) {
  assert(f.initialized_ == s.initialized && f.diagnosticActive_ == s.diagnostic &&
      f.imageIndex_ == s.index && f.generation_ == s.generation && f.resetEpoch_ == s.epoch &&
      f.revision_ == s.revision && !f.lastInvocation_);
  for (const auto &x : f.maps_) assert(!x);
  for (const auto &x : f.seeds_) assert(!x);
}
void rejected(CanonicalFeedbackField &f, VkCommandBuffer command,
              const CanonicalFeedbackSubmission &candidate, const CanonicalFeedbackSnapshotTarget &t) {
  const auto before = state(f); clearSink(); bool threw = false;
  try { (void)f.record_snapshot(command, candidate, t); }
  catch (const std::invalid_argument &) { threw = true; }
  assert(threw && events.empty() && barriers.empty() && copies.empty()); sameState(f, before);
}
void subresource(const VkImageSubresourceLayers &r) {
  assert(r.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT && r.mipLevel == 0 &&
      r.baseArrayLayer == 0 && r.layerCount == 1);
}
void barrierImage(const VkImageMemoryBarrier &b) {
  assert(b.sType == VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER && b.pNext == nullptr &&
      b.image == destination && b.srcQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED &&
      b.dstQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED &&
      b.subresourceRange.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT &&
      b.subresourceRange.baseMipLevel == 0 && b.subresourceRange.levelCount == 1 &&
      b.subresourceRange.baseArrayLayer == 0 && b.subresourceRange.layerCount == 1);
}
void success(GPUTextureFormat precision, VkFormat format, VkImageLayout previous, std::uint32_t index) {
  CanonicalFeedbackField f({}, {}, 0, {37, precision, "fixture"}, "");
  auto candidate = token(f, cmd, 41, 9, index); const auto before = state(f);
  assert(f.can_accept(candidate)); clearSink();
  auto t = target(format, previous);
  if (index == 1) t.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  auto record = f.record_snapshot(cmd, candidate, t);
  assert(record.image == destination && record.extent.width == 37 && record.extent.height == 37 &&
      record.format == format && record.generation == 17 && record.resetEpoch == 5);
  assert((events == std::vector<char>{'B', 'C', 'B'}) && barriers.size() == 2 && copies.size() == 1);
  const auto &a = barriers[0]; const auto &b = barriers[1]; const auto &copy = copies[0];
  barrierImage(a.barrier); barrierImage(b.barrier);
  assert(a.command == cmd && a.srcStage == (previous == VK_IMAGE_LAYOUT_UNDEFINED ?
      VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT));
  assert(a.dstStage == VK_PIPELINE_STAGE_TRANSFER_BIT && a.barrier.oldLayout == previous &&
      a.barrier.newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL &&
      a.barrier.srcAccessMask == (previous == VK_IMAGE_LAYOUT_UNDEFINED ? VkAccessFlags{0} : VkAccessFlags{VK_ACCESS_SHADER_READ_BIT}) &&
      a.barrier.dstAccessMask == VK_ACCESS_TRANSFER_WRITE_BIT);
  assert(copy.command == cmd && copy.src == f.resources_->images[index] && copy.dst == destination &&
      copy.srcLayout == VK_IMAGE_LAYOUT_GENERAL && copy.dstLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  subresource(copy.region.srcSubresource); subresource(copy.region.dstSubresource);
  assert(copy.region.srcOffset.x == 0 && copy.region.srcOffset.y == 0 && copy.region.srcOffset.z == 0 &&
      copy.region.dstOffset.x == 0 && copy.region.dstOffset.y == 0 && copy.region.dstOffset.z == 0 &&
      copy.region.extent.width == 37 && copy.region.extent.height == 37 && copy.region.extent.depth == 1);
  assert(b.command == cmd && b.srcStage == VK_PIPELINE_STAGE_TRANSFER_BIT &&
      b.dstStage == VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT &&
      b.barrier.srcAccessMask == VK_ACCESS_TRANSFER_WRITE_BIT &&
      b.barrier.dstAccessMask == VK_ACCESS_SHADER_READ_BIT &&
      b.barrier.oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL &&
      b.barrier.newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  sameState(f, before); assert(f.can_accept(candidate));
  assert(f.accept_submission(candidate));
  assert(f.generation() == 17 && f.reset_epoch() == 5 && !f.can_accept(candidate));
  rejected(f, cmd, candidate, target(format, previous));
}
void invalids() {
  CanonicalFeedbackField f({}, {}, 0, {37, GPUTextureFormat::RGBA16F, "fixture"}, "");
  CanonicalFeedbackField foreign({}, {}, 0, {37, GPUTextureFormat::RGBA16F, "fixture"}, "");
  auto good = token(f); auto goodTarget = target(VK_FORMAT_R16G16B16A16_SFLOAT);
  rejected(f, VK_NULL_HANDLE, good, goodTarget); rejected(f, otherCmd, good, goodTarget);
  rejected(f, cmd, token(f, VK_NULL_HANDLE), goodTarget);
  rejected(f, cmd, token(f, cmd, 42), goodTarget);
  rejected(f, cmd, token(f, cmd, 41, 8), goodTarget);
  rejected(f, cmd, token(f, cmd, 41, 9, 2), goodTarget);
  rejected(f, cmd, token(foreign), goodTarget);
  auto t = goodTarget; t.image = VK_NULL_HANDLE; rejected(f, cmd, good, t);
  t = goodTarget; t.extent.width = 36; rejected(f, cmd, good, t);
  t = goodTarget; t.extent.height = 38; rejected(f, cmd, good, t);
  t = goodTarget; t.format = VK_FORMAT_R32G32B32A32_SFLOAT; rejected(f, cmd, good, t);
  t = goodTarget; t.usage = VK_IMAGE_USAGE_SAMPLED_BIT; rejected(f, cmd, good, t);
  t = goodTarget; t.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT; rejected(f, cmd, good, t);
  t = goodTarget; t.previousLayout = VK_IMAGE_LAYOUT_GENERAL; rejected(f, cmd, good, t);
  for (auto image : f.resources_->images) { t = goodTarget; t.image = image; rejected(f, cmd, good, t); }
  f.revision_ = std::numeric_limits<std::uint64_t>::max();
  rejected(f, cmd, token(f, cmd, 41, f.revision_), goodTarget);
}
} // namespace
int main() {
  for (auto layout : {VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}) {
    for (std::uint32_t index : {0u, 1u}) {
      success(GPUTextureFormat::RGBA16F, VK_FORMAT_R16G16B16A16_SFLOAT, layout, index);
      success(GPUTextureFormat::RGBA32F, VK_FORMAT_R32G32B32A32_SFLOAT, layout, index);
    }
  }
  invalids();
  std::cout << "snapshot barriers, copy, provenance, guards and field state verified\n";
}
