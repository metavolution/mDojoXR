// mgfx/src/scene/TextureDecode.cpp — see header for design.
//
// stb_image's symbols are defined in GLTFLoader.cpp via tinygltf's bundled
// implementation (STB_IMAGE_IMPLEMENTATION). We include the header here
// without the implementation macro and link against the same TU.

#include "mgfx/scene/TextureDecode.h"

#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <utility>

#include "mgfx/scene/EmbeddedImageStore.h"

// stb_image lives inside tinygltf's source tree; the path is added by the
// `mgfx_scene` target's PRIVATE include directory in CMakeLists.txt.
// IMPORTANT: do NOT define STB_IMAGE_IMPLEMENTATION here — it's already
// defined inside GLTFLoader.cpp's tinygltf TU.
#include <stb_image.h>

namespace mgfx::scene {

void DecodedImage::Deleter::operator()(std::uint8_t* p) const noexcept {
    if (stbiAllocated) stbi_image_free(p);
    else delete[] p;
}

namespace {

constexpr std::string_view kEmbeddedPrefix = "embedded://";
constexpr std::string_view kRawRgbaMime = "image/x-mgfx-raw-rgba";

void validateLimits(const TextureDecodeLimits& limits) {
    if (limits.maxDecodedBytes < 4 || limits.maxDimension == 0)
        throw std::invalid_argument("invalid texture decode limits");
}

ImageProbe checkedInfo(std::uint32_t width, std::uint32_t height,
                       const TextureDecodeLimits& limits) {
    if (width == 0 || height == 0) return {};
    if (width > limits.maxDimension || height > limits.maxDimension
        || std::size_t(width) > limits.maxDecodedBytes / 4U / height)
        throw TextureDecodeCapacityError("texture exceeds decoded byte/dimension limit");
    return {width, height, std::size_t(width) * height * 4U, true};
}

ImageProbe rawInfo(const std::uint8_t* data, std::size_t size,
                   const TextureDecodeLimits& limits) {
    if (!data || size < 8) return {};
    std::uint32_t width = 0, height = 0;
    std::memcpy(&width, data, 4);
    std::memcpy(&height, data + 4, 4);
    auto info = checkedInfo(width, height, limits);
    if (!info.valid || info.rgbaBytes != size - 8) return {};
    return info;
}

DecodedImage fallback() {
    DecodedImage result;
    result.pixels = DecodedImage::pixels_type(new std::uint8_t[4]{255, 255, 255, 255},
                                             DecodedImage::Deleter{false});
    result.width = result.height = 1;
    return result;
}

// Returned on malformed/unsupported input. Allocation failure propagates to
// the existing scene-preparation/adoption failure boundary, including here.
DecodedImage makeFallbackWhite() {
    return fallback();
}

bool startsWith(std::string_view s, std::string_view prefix) noexcept {
    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

// Return zero for an invalid extent. Divide before multiplying so neither a
// 32-bit host nor UINT32_MAX-shaped embedded headers can wrap the byte count.
std::size_t rgba8ByteCount(std::uint32_t width, std::uint32_t height) noexcept {
    constexpr std::size_t kChannels = 4;
    constexpr auto kMax = std::numeric_limits<std::size_t>::max();
    if (width == 0 || height == 0 || width > kMax / kChannels) return 0;
    const std::size_t rowBytes = static_cast<std::size_t>(width) * kChannels;
    if (height > kMax / rowBytes) return 0;
    return rowBytes * static_cast<std::size_t>(height);
}

// stb's encoded-length ABI is signed int. Zero denotes a rejected span, so
// callers cannot accidentally narrow a size_t before deciding whether to decode.
int stbiEncodedByteCount(std::size_t bytes) noexcept {
    if (bytes == 0 || bytes > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        return 0;
    return static_cast<int>(bytes);
}

DecodedImage adoptPixels(stbi_uc* pixels, int width, int height,
                         const TextureDecodeLimits& limits) {
    // Adopt before validation so every throwing path frees the decoder allocation.
    DecodedImage::pixels_type owner(pixels, DecodedImage::Deleter{true});
    if (!pixels || width <= 0 || height <= 0) return fallback();
    const auto info = checkedInfo(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), limits);
    DecodedImage result;
    result.pixels = std::move(owner);
    result.width = info.width;
    result.height = info.height;
    result.ok = true;
    return result;
}

// Adopt stbi-allocated bytes into a `delete[]`-managed buffer so the
// DecodedImage deleter is uniform.
DecodedImage adoptStbiPixels(std::uint8_t* stbiBytes, int w, int h) {
    return adoptPixels(stbiBytes, w, h, TextureDecodeLimits{});
}

using File = std::unique_ptr<std::FILE, decltype(&std::fclose)>;
File openImage(const std::string& uri) {
    return File(std::fopen(uri.c_str(), "rb"), &std::fclose);
}

}  // namespace

ImageInput::ImageInput(std::string_view uri) : m_uri(uri) {
    if (startsWith(m_uri, kEmbeddedPrefix))
        m_embedded = EmbeddedImageStore::instance().acquire(m_uri);
}

ImageProbe ImageInput::probe(const TextureDecodeLimits& limits) const {
    validateLimits(limits);
    if (m_uri.empty()) return {};
    int width = 0, height = 0, channels = 0;
    if (startsWith(m_uri, kEmbeddedPrefix)) {
        const auto& entry = m_embedded;
        if (!entry) return {};
        const auto* data = entry->bytes.data();
        const auto size = entry->bytes.size();
        if (entry->mimeType == kRawRgbaMime) return rawInfo(data, size, limits);
        if (size > static_cast<std::size_t>(std::numeric_limits<int>::max()))
            throw TextureDecodeCapacityError("embedded image exceeds decoder input range");
        const int encodedBytes = stbiEncodedByteCount(size);
        if (!data || encodedBytes == 0 || !stbi_info_from_memory(data, encodedBytes, &width, &height, &channels))
            return {};
    } else {
        auto file = openImage(m_uri);
        if (!file || !stbi_info_from_file(file.get(), &width, &height, &channels)) return {};
    }
    if (width <= 0 || height <= 0) return {};
    return checkedInfo(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), limits);
}

DecodedImage ImageInput::decode(const TextureDecodeLimits& limits) const {
    validateLimits(limits);
    if (m_uri.empty()) return makeFallbackWhite();

    int width = 0, height = 0, channels = 0;
    if (startsWith(m_uri, kEmbeddedPrefix)) {
        const auto& entry = m_embedded;
        if (!entry) return makeFallbackWhite();
        const auto* data = entry->bytes.data();
        const auto size = entry->bytes.size();
        if (entry->mimeType == kRawRgbaMime) {
            const auto info = rawInfo(data, size, limits);
            if (!info.valid) return makeFallbackWhite();
            DecodedImage result;
            result.pixels = DecodedImage::pixels_type(new std::uint8_t[info.rgbaBytes],
                                                     DecodedImage::Deleter{false});
            std::memcpy(result.pixels.get(), data + 8, info.rgbaBytes);
            result.width = info.width;
            result.height = info.height;
            result.ok = true;
            return result;
        }
        if (size > static_cast<std::size_t>(std::numeric_limits<int>::max()))
            throw TextureDecodeCapacityError("embedded image exceeds decoder input range");
        const int encodedBytes = stbiEncodedByteCount(size);
        if (!data || encodedBytes == 0 || !stbi_info_from_memory(data, encodedBytes, &width, &height, &channels))
            return makeFallbackWhite();
        if (width <= 0 || height <= 0) return makeFallbackWhite();
        checkedInfo(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), limits);
        auto* pixels = stbi_load_from_memory(data, encodedBytes, &width, &height, &channels, 4);
        return adoptPixels(pixels, width, height, limits);
    }

    auto file = openImage(m_uri);
    if (!file || !stbi_info_from_file(file.get(), &width, &height, &channels))
        return makeFallbackWhite();
    if (width <= 0 || height <= 0) return makeFallbackWhite();
    checkedInfo(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), limits);
    std::rewind(file.get());
    auto* pixels = stbi_load_from_file(file.get(), &width, &height, &channels, 4);
    return adoptPixels(pixels, width, height, limits);
}

ImageProbe probeImage(std::string_view uri, const TextureDecodeLimits& limits) {
    validateLimits(limits);
    return ImageInput(uri).probe(limits);
}

DecodedImage decodeImage(std::string_view uri, const TextureDecodeLimits& limits) {
    validateLimits(limits);
    return ImageInput(uri).decode(limits);
}

void releaseEmbeddedSourceIfAny(std::string_view uri) {
    if (!startsWith(uri, kEmbeddedPrefix)) return;
    EmbeddedImageStore::instance().release(uri);
}

}  // namespace mgfx::scene
