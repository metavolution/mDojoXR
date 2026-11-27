// Compile the actual DirectForwardTargets header and owner with native doubles.
#include <vulkan/vulkan.h>
#include "mgfx/PresentationResourceKey.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

template<class T> T handle(std::uintptr_t n) {
    if constexpr (std::is_pointer_v<T>) return reinterpret_cast<T>(n);
    else return static_cast<T>(n);
}
namespace mgfx {
struct FrameImageTarget {
    VkImage image = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE;
    bool valid() const noexcept { return image && view; }
};
struct FrameSceneTargets {
    PresentationResourceKey key{}; VkExtent2D extent{};
    VkFormat colorFormat = VK_FORMAT_UNDEFINED, depthFormat = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    FrameImageTarget color, depth, translucentDepth, colorResolve, densityMap;
    VkSampleCountFlagBits translucentSamples = VK_SAMPLE_COUNT_1_BIT;
};
struct FrameViewContext {
    std::uint32_t eyeIndex = 0, resourceViewSlot = 0, viewCount = 1;
    bool useXR = false;
    VkImage targetImage = VK_NULL_HANDLE; VkImageView targetImageView = VK_NULL_HANDLE;
    FrameImageTarget densityMap{}; VkExtent2D extent{}; VkOffset2D offset{};
};
namespace vk {
struct VulkanError : std::runtime_error {
    VkResult code;
    VulkanError(VkResult r) : std::runtime_error("injected Vulkan failure"), code(r) {}
    VkResult result() const noexcept { return code; }
};
struct Device {
    struct Density { bool fragmentDensityMap = false; };
    Density fragmentDensityDevicePlan() const { return {}; }
    VkSampleCountFlags attachmentSampleCounts(VkFormat, VkImageUsageFlags, VkExtent2D,
                                               VkImageCreateFlags) const {
        return VK_SAMPLE_COUNT_1_BIT | VK_SAMPLE_COUNT_2_BIT | VK_SAMPLE_COUNT_4_BIT | VK_SAMPLE_COUNT_8_BIT;
    }
};
struct Context { Device d; Device& device() { return d; } };
struct Image {
    struct CreateInfo {
        std::uint32_t width{}, height{}; VkFormat format{}; VkImageUsageFlags usage{};
        VkImageAspectFlags aspect{}; VkSampleCountFlagBits samples{};
        bool createSampler{}, preferLazyMemory{}, subsampledAttachment{};
    };
    CreateInfo info; VkImage image; VkImageView imageView;
    explicit Image(Context&, const CreateInfo&);
    ~Image();
    VkImage handle() const noexcept { return image; }
    VkImageView view() const noexcept { return imageView; }
    VkDeviceSize allocationSize() const noexcept { return 100; }
    VkMemoryPropertyFlags memoryProperties() const noexcept {
        return info.preferLazyMemory ? VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT : 0;
    }
    VkImageUsageFlags usage() const noexcept { return info.usage; }
};
}
}
namespace sink {
std::map<VkImage, mgfx::vk::Image::CreateInfo> live;
std::vector<VkImage> created;
std::uintptr_t next = 100;
unsigned attempts = 0, failAt = 0;
}
mgfx::vk::Image::Image(Context&, const CreateInfo& in) : info(in), image{}, imageView{} {
    if (++sink::attempts == sink::failAt) throw std::runtime_error("injected image failure");
    image = ::handle<VkImage>(sink::next++); imageView = ::handle<VkImageView>(sink::next++);
    sink::live.emplace(image, info); sink::created.push_back(image);
}
mgfx::vk::Image::~Image() { sink::live.erase(image); }

// This includes the complete, unmodified owner source and its real header.
#include "direct_owner.inc"

using namespace mgfx;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
DirectForwardTargets::Config config(unsigned capacity, VkSampleCountFlagBits samples) {
    return {.extent = {64, 48}, .colorFormat = VK_FORMAT_R8G8B8A8_SRGB,
            .depthFormat = VK_FORMAT_D32_SFLOAT, .samples = samples,
            .preferTransient = true, .subsampled = false, .viewCapacity = capacity};
}
FrameViewContext view(unsigned slot, unsigned count = 1) {
    FrameViewContext v; v.resourceViewSlot = slot; v.viewCount = count;
    v.useXR = count == 2; v.targetImage = ::handle<VkImage>(900);
    v.targetImageView = ::handle<VkImageView>(901); v.extent = {64, 48};
    return v;
}
template<class F> void reject(F&& f, const char* message) {
    bool rejected = false;
    try { f(); } catch (const std::invalid_argument&) { rejected = true; }
    catch (const std::exception&) {}
    check(rejected, message);
}
void countsAndKeys() {
    for (const auto samples : {VK_SAMPLE_COUNT_1_BIT, VK_SAMPLE_COUNT_4_BIT}) {
        for (unsigned capacity : {1u, 2u}) {
            vk::Context context; DirectForwardTargets owner(context, 2);
            const auto cfg = config(capacity, samples);
            const std::size_t perView = samples == VK_SAMPLE_COUNT_1_BIT ? 1 : 2;
            const auto start = sink::created.size();
            check(owner.prepareTargetsIfNeeded(cfg), "initial candidate expected");
            const auto prepared = owner.preparedAllocationStats();
            check(prepared.imageCount == 2 * capacity * perView &&
                  prepared.bytes == prepared.imageCount * 100 &&
                  prepared.lazyBytes == prepared.bytes &&
                  prepared.transientImageCount == prepared.imageCount &&
                  owner.allocationStats().imageCount == 0, "active image allocation count");
            owner.commitPreparedTargets();
            check(owner.matchesConfig(cfg) && owner.allocationStats().imageCount == prepared.imageCount,
                  "candidate commit");
            for (unsigned frame = 0; frame < 2; ++frame) for (unsigned slot = 0; slot < capacity; ++slot) {
                auto acquired = view(slot, slot == 1 ? 2 : 1);
                const auto result = owner.sceneTargets({frame, slot}, acquired);
                check(std::find(sink::created.begin(), sink::created.end(), acquired.targetImage) == sink::created.end() &&
                      !sink::live.contains(acquired.targetImage), "acquired output stays borrowed");
                const auto at = start + (frame * capacity + slot) * perView;
                const auto depth = sink::created.at(at + perView - 1);
                check(result.depth.image == depth && result.translucentDepth.image == depth,
                      "fixed key stride and sparse slot");
                const auto& info = sink::live.at(depth);
                check(info.width == 64 && info.height == 48 && info.samples == samples &&
                      info.format == VK_FORMAT_D32_SFLOAT && info.aspect == VK_IMAGE_ASPECT_DEPTH_BIT &&
                      !info.createSampler && info.preferLazyMemory && !info.subsampledAttachment,
                      "depth recipe");
                if (samples == VK_SAMPLE_COUNT_1_BIT)
                    check(result.color.image == acquired.targetImage && !result.colorResolve.valid(), "direct1 output");
                else {
                    check(result.color.image == sink::created.at(at) && result.colorResolve.image == acquired.targetImage,
                          "multisample output");
                    const auto& color = sink::live.at(result.color.image);
                    check(color.format == cfg.colorFormat && color.aspect == VK_IMAGE_ASPECT_COLOR_BIT &&
                          color.samples == samples && color.preferLazyMemory, "color recipe");
                }
            }
            if (capacity == 1) {
                reject([&] { (void)owner.sceneTargets({0, 1}, view(1)); }, "dormant view refusal");
                reject([&] { (void)owner.sceneTargets({0, 0}, view(0, 2)); }, "view family capacity refusal");
            }
        }
        check(sink::live.empty(), "owner destruction releases images");
    }
}
void replacement() {
    vk::Context context; DirectForwardTargets owner(context, 2);
    const auto mono = config(1, VK_SAMPLE_COUNT_4_BIT), stereo = config(2, VK_SAMPLE_COUNT_4_BIT);
    check(owner.prepareTargetsIfNeeded(mono), "initial mono prepare"); owner.commitPreparedTargets();
    const auto old = owner.sceneTargets({1, 0}, view(0)).depth.image;
    const auto oldAttempts = sink::attempts;
    for (unsigned invalid : {0u, 3u}) {
        auto bad = mono; bad.viewCapacity = invalid;
        reject([&] { (void)owner.prepareTargetsIfNeeded(bad); }, "invalid capacity refusal");
        check(sink::attempts == oldAttempts && owner.matchesConfig(mono) && sink::live.size() == 4,
              "invalid capacity before allocation");
    }
    check(!owner.prepareTargetsIfNeeded(mono) && sink::attempts == oldAttempts, "same config no-op");
    check(owner.prepareTargetsIfNeeded(stereo), "capacity change requires candidate");
    check(owner.allocationStats().imageCount == 4 && owner.preparedAllocationStats().imageCount == 8 &&
          sink::live.size() == 12 && owner.sceneTargets({1, 0}, view(0)).depth.image == old,
          "old and candidate coexist");
    owner.discardPreparedTargets();
    check(sink::live.size() == 4 && owner.preparedAllocationStats().imageCount == 0,
          "discard candidate only");
    sink::failAt = sink::attempts + 3;
    bool failed = false;
    try { (void)owner.prepareTargetsIfNeeded(stereo); } catch (const std::runtime_error&) { failed = true; }
    sink::failAt = 0;
    check(failed && sink::live.size() == 4 && owner.preparedAllocationStats().imageCount == 0 &&
          owner.matchesConfig(mono) && owner.sceneTargets({1, 0}, view(0)).depth.image == old,
          "failed candidate cleanup and old retention");
    check(owner.prepareTargetsIfNeeded(stereo) && sink::live.size() == 12, "failed candidate retry");
    owner.commitPreparedTargets(); // caller's retired-use boundary is assumed by this host fixture
    check(owner.matchesConfig(stereo) && owner.allocationStats().imageCount == 8 &&
          owner.preparedAllocationStats().imageCount == 0 && sink::live.size() == 8 &&
          !sink::live.contains(old), "retired commit accounting");
}
int main(int argc, char** argv) try {
    const std::string_view selected = argc > 1 ? argv[1] : "";
    if (selected.empty() || selected == "counts") countsAndKeys();
    if (selected.empty() || selected == "replacement") replacement();
    check(sink::live.empty(), "fixture leaked images");
    std::cout << "direct target capacity host fixture passed\n";
    return 0;
} catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
