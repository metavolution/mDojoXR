// Device-free integration test: compile the real transport against native
// doubles while using real kernel descriptors and the real public types.
#include "epi/presentation/vulkan_feedback_external_transport.hpp"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Image.h"
#include "mgfx/vk/Semaphore.h"
#include <sys/eventfd.h>
#include <fcntl.h>
#include <unistd.h>
#include <cassert>
#include <cstdint>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
std::uint64_t allocation_size = 128;
int export_calls = 0;
int fail_stage = 0;
bool throw_failure = false;
std::vector<int> issued;
int close_counts[65536]{};
int native_export() {
  ++export_calls;
  if (export_calls == fail_stage) {
    if (throw_failure) throw std::runtime_error("export failed");
    return -1;
  }
  int fd = eventfd(0, EFD_CLOEXEC);
  assert(fd >= 0 && fd < 65536);
  close_counts[fd] = 0;
  issued.push_back(fd);
  return fd;
}
void reset_exports(int stage = 0, bool throws = false) {
  export_calls = 0;
  fail_stage = stage;
  throw_failure = throws;
  issued.clear();
}
void assert_closed_once() {
  for (int fd : issued) {
    assert(fcntl(fd, F_GETFD) == -1);
    assert(close_counts[fd] == 1);
  }
}
}
extern "C" int __real_close(int);
extern "C" int __wrap_close(int fd) {
  if (fd >= 0 && fd < 65536) ++close_counts[fd];
  return __real_close(fd);
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(
    VkPhysicalDevice, VkFormat, VkFormatProperties* p) {
  p->optimalTilingFeatures = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(
    VkPhysicalDevice, VkPhysicalDeviceProperties2* properties) {
  auto* ids = static_cast<VkPhysicalDeviceIDProperties*>(properties->pNext);
  assert(ids && ids->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES);
  ids->deviceUUID[0] = 1;
}
namespace mgfx::vk {
Image::Image(Context& c, const CreateInfo& i)
    : m_ctx(&c), m_info(i), m_allocationSize(allocation_size) {}
Image::~Image() = default;
void Image::primeLayout(VkImageLayout) {}
int Image::exportFd() const { return native_export(); }
Semaphore::Semaphore(Context& c, bool exportable)
    : m_ctx(&c), m_exportedFd(exportable) {}
Semaphore::~Semaphore() = default;
int Semaphore::exportFd() const { return native_export(); }
}

using Transport = epi::presentation::VulkanFeedbackExternalTransport;
using Import = Transport::ProducerImport;
static_assert(!std::is_copy_constructible_v<Import>);
static_assert(!std::is_copy_assignable_v<Import>);
static_assert(std::is_nothrow_move_constructible_v<Import>);
static_assert(std::is_nothrow_move_assignable_v<Import>);

int main() {
  mgfx::vk::Context context;
  Transport::Config config{};
  config.width = 13U;
  config.height = 7U;
  config.allocationGeneration = 19;
  allocation_size = (std::uint64_t{1} << 32) + 65536;
  Transport transport(context, config);
  assert(transport.canScheduleVulkanRelease(0));
  reset_exports();
  assert(!transport.export_producer_import(Transport::kSlotCount));
  assert(export_calls == 0);

  // A later error must dispose each earlier FD, and the owner must retry.
  for (int stage = 1; stage <= 3; ++stage) {
    for (bool throws : {false, true}) {
      reset_exports(stage, throws);
      assert(!transport.export_producer_import(0));
      assert(export_calls == stage);
      assert(issued.size() == static_cast<std::size_t>(stage - 1));
      assert_closed_once();
      assert(transport.canScheduleVulkanRelease(0));
      reset_exports();
      { auto retry = transport.export_producer_import(0); assert(retry && retry->valid()); }
      assert_closed_once();
    }
  }

  reset_exports();
  {
    auto result = transport.export_producer_import(0);
    assert(result && result->valid());
    assert(result->slotIndex == 0 && result->allocationGeneration == 19);
    assert(result->texture.width == config.width && result->texture.height == config.height);
    assert(result->texture.allocation_size == allocation_size);
    assert(transport.canScheduleVulkanRelease(0));
    Import moved(std::move(*result));
    assert(moved.valid());
    // Assignment must close the destination's previous exports as well.
    auto old = transport.export_producer_import(0);
    assert(old && old->valid());
    const int old_memory = old->texture.fds.memory();
    const int old_release = old->texture.fds.vulkanRelease();
    const int old_ready = old->texture.fds.openClReady();
    Import assigned(std::move(*old));
    assigned = std::move(moved);
    assert(close_counts[old_memory] == 1 && close_counts[old_release] == 1
           && close_counts[old_ready] == 1);
    assert(assigned.valid());
    int consumed = assigned.texture.fds.releaseMemory();
    assert(consumed >= 0 && fcntl(consumed, F_GETFD) != -1);
    assigned.close_remaining();
    assigned.close_remaining();
    assert(fcntl(consumed, F_GETFD) != -1 && close_counts[consumed] == 0);
    assert(::close(consumed) == 0); // simulate native import's eventual close
  }
  assert_closed_once();
  // All three individual transfers leave only unconsumed descriptors owned.
  for (int which = 0; which != 3; ++which) {
    reset_exports();
    {
      auto result = transport.export_producer_import(0);
      assert(result && result->valid());
      auto& fds = result->texture.fds;
      int consumed = which == 0 ? fds.releaseMemory()
          : which == 1 ? fds.releaseVulkanRelease() : fds.releaseOpenClReady();
      result->close_remaining();
      assert(fcntl(consumed, F_GETFD) != -1 && close_counts[consumed] == 0);
      assert(::close(consumed) == 0);
    }
    assert_closed_once();
  }
  // FD zero is a valid export. Restore stdin exactly as it was afterwards.
  const int saved_stdin = ::dup(STDIN_FILENO);
  if (saved_stdin >= 0) assert(::close(STDIN_FILENO) == 0);
  reset_exports();
  {
    auto result = transport.export_producer_import(0);
    assert(result && result->valid() && result->texture.fds.memory() == 0);
    Import moved(std::move(*result));
    assert(moved.valid());
    moved.close_remaining();
  }
  assert_closed_once();
  if (saved_stdin >= 0) {
    assert(::dup2(saved_stdin, STDIN_FILENO) == STDIN_FILENO);
    assert(::close(saved_stdin) == 0);
  }
  assert(transport.canScheduleVulkanRelease(0));
  epi::FeedbackExternalSlotTicket ticket{};
  assert(transport.markVulkanReleaseSubmitted(0, 42, &ticket));
  assert(ticket.valid());

  allocation_size = 0;
  Transport empty(context, config);
  reset_exports();
  assert(!empty.export_producer_import(0));
  assert(export_calls == 0);

  // A nonzero allocation that cannot cover the declared extent is rejected
  // after export; validation failure must still close all three descriptors.
  allocation_size = 127;
  Transport too_small(context, config);
  reset_exports();
  assert(!too_small.export_producer_import(0));
  assert(export_calls == 3 && issued.size() == 3);
  assert_closed_once();
}
