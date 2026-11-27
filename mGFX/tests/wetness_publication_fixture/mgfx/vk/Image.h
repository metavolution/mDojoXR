#pragma once

// CPU-only native-image stand-in. It records upload bytes and failure attempts;
// it cannot validate Vulkan synchronization, mip generation, or GPU lifetime.
#include <mgfx/Engine.h>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

void fixtureFailNextAllocation();
namespace mgfx::vk {
class Image {
public:
    struct CreateInfo {
        std::uint32_t width = 1, height = 1;
        VkFormat format{};
        VkSamplerAddressMode addressU{}, addressV{};
        bool generateMips = false;
    };
    inline static bool failUpload = false;
    // Newly constructed image arms the next ordinary allocation, which in
    // this fake is uploadStaged's initially empty byte vector resize.
    inline static bool failFirstUploadAllocation = false;
    inline static VkDeviceSize allocationOverride = 0;
    inline static std::uint64_t uploadAttempts = 0;
    inline static std::uint64_t successfulUploads = 0;
    Image(Context&, const CreateInfo& info)
        : info_(info), allocation_(allocationOverride ? allocationOverride : info.width * info.height * 8ULL) {
        if (failFirstUploadAllocation) { failFirstUploadAllocation = false; fixtureFailNextAllocation(); }
    }
    std::uint32_t width() const noexcept { return info_.width; }
    std::uint32_t height() const noexcept { return info_.height; }
    VkDeviceSize allocationSize() const noexcept { return allocation_; }
    void uploadStaged(const void* data, VkDeviceSize size) {
        ++uploadAttempts;
        if (failUpload) { failUpload = false; throw std::runtime_error("injected upload failure"); }
        bytes.resize(size);
        std::memcpy(bytes.data(), data, size);
        ++successfulUploads;
    }
    std::vector<std::uint8_t> bytes;
private:
    CreateInfo info_;
    VkDeviceSize allocation_;
};
} // namespace mgfx::vk
