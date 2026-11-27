#include "mgfx/TextureLoader.h"
#include "mgfx/scene/TextureDecode.h"
#include "mgfx/scene/TexturePayload.h"

#include <memory>
#include <stdexcept>
#include <vector>

namespace mgfx {

std::unique_ptr<vk::Image> TextureLoader::load2D(vk::Context& ctx, const std::string& path, bool srgb, bool generateMips) {
    const scene::DecodedImage decoded = scene::decodeImage(path);
    if (!decoded.ok) {
        throw std::runtime_error("TextureLoader: Failed to load image: " + path);
    }

    scene::TextureSource source{};
    source.uri = path;
    source.sRGB = srgb;
    source.mip = generateMips
        ? scene::TextureSource::MipFilter::Linear
        : scene::TextureSource::MipFilter::Disabled;

    const scene::TexturePayload payload = scene::TexturePayload::fromDecodedRgba8(decoded, source);
    if (!validateTexturePayload(payload).ok || payload.mipLevels() == 0 || payload.bytes().empty()) {
        throw std::runtime_error("TextureLoader: Failed to build texture payload for image: " + path);
    }

    vk::Image::CreateInfo info{};
    info.width = payload.width();
    info.height = payload.height();
    info.format = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    info.generateMips = false;
    info.explicitMipLevels = payload.mipLevels();
    info.maxAnisotropy = 16.0f;

    auto image = std::make_unique<vk::Image>(ctx, info);

    std::vector<vk::Image::MipUploadSlice> slices;
    slices.reserve(payload.mips().size());
    for (const auto& m : payload.mips()) {
        slices.push_back(vk::Image::MipUploadSlice{
            .level = m.level,
            .width = m.width,
            .height = m.height,
            .byteOffset = static_cast<VkDeviceSize>(m.offset),
            .byteSize = static_cast<VkDeviceSize>(m.size),
        });
    }
    image->uploadMipChainStaged(
        payload.bytes().data(),
        static_cast<VkDeviceSize>(payload.bytes().size()),
        slices);
    return image;
}

std::future<std::unique_ptr<vk::Image>> TextureLoader::load2DAsync(vk::Context* ctx, core::TaskGraph* taskGraph, const std::string& path, bool srgb, bool generateMips) {
    if (taskGraph) {
        std::string p(path);
        return taskGraph->enqueue([ctx, p, srgb, generateMips]() {
            return load2D(*ctx, p, srgb, generateMips);
        });
    } else {
        std::promise<std::unique_ptr<vk::Image>> p;
        try {
            p.set_value(load2D(*ctx, path, srgb, generateMips));
        } catch (...) {
            p.set_exception(std::current_exception());
        }
        return p.get_future();
    }
}

} // namespace mgfx
