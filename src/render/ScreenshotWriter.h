#pragma once

// Minimal PPM (P6) writer for one-shot frame captures (--screenshot).
// PPM keeps this dependency-free and trivially inspectable; convert to
// PNG externally when needed. The completed image is published only after a
// sibling temporary file closes successfully, so review tooling never mistakes
// a torn capture for a completed visual artifact. Pure CPU, testable without
// Vulkan.

#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "render/ScreenshotPublicationReceipt.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace mdojo {

// The encoder below emits a P6 header and three RGB bytes per pixel. Reserve
// both uint32 dimensions' maximum decimal widths, independently of renderer
// metadata. Check before multiplying by three or adding the header.
[[nodiscard]] inline std::optional<std::uint64_t> screenshotPpmByteBudget(
    std::uint32_t width, std::uint32_t height) noexcept {
    if (width == 0 || height == 0) return std::nullopt;
    constexpr std::uint64_t kHeaderBytes =
        9 + 2 * (std::numeric_limits<std::uint32_t>::digits10 + 1); // "P6\n", " ", "\n255\n".
    const std::uint64_t pixels = std::uint64_t{width} * height;
    if (pixels > ((std::numeric_limits<std::uint64_t>::max)() - kHeaderBytes) / 3)
        return std::nullopt;
    return kHeaderBytes + pixels * 3;
}

// `pixels` is tightly packed 4 bytes/pixel; `swapRB` converts BGRA (the
// usual swapchain order) to the RGB the file format wants.
inline bool writeScreenshotPpm(const std::string& path,
                               uint32_t width, uint32_t height,
                               const uint8_t* pixels, bool swapRB,
                               ScreenshotPublicationReceipt* receipt = nullptr) {
    if (receipt) *receipt = {};
    if (!screenshotPpmByteBudget(width, height) || pixels == nullptr) return false;

    // Prepare chunked staging buffer before removing any previous temp file or
    // acquiring a FILE handle so an allocation failure leaves state untouched.
    const std::string temporaryPath = path + ".tmp";
    constexpr uint32_t kChunkRows = 64u;
    const size_t rowBytes = static_cast<size_t>(width) * 3u;
    const uint32_t initialRows = height < kChunkRows ? height : kChunkRows;
    std::vector<uint8_t> chunk(rowBytes * (initialRows > 0u ? initialRows : 1u));
    char header[32]{};
    const int headerBytes = std::snprintf(header, sizeof(header), "P6\n%u %u\n255\n", width, height);
    if (headerBytes <= 0 || static_cast<size_t>(headerBytes) >= sizeof(header)) return false;
    // A previous interrupted process may have left this non-published file.
    // It is never a valid screenshot input, so discard it before retrying.
    std::remove(temporaryPath.c_str());

    std::FILE* f = std::fopen(temporaryPath.c_str(), "wb");
    if (!f) return false;

    ScreenshotPublicationReceipt candidate{0, 14695981039346656037ull};
    const auto writeBytes = [&](const void* data, size_t count) {
        if (std::fwrite(data, 1, count, f) != count) return false;
        if (receipt) {
            candidate.imageBytes += count;
            const auto* bytes = static_cast<const uint8_t*>(data);
            for (size_t i = 0; i < count; ++i) {
                candidate.imageFnv1a64 ^= bytes[i];
                candidate.imageFnv1a64 *= 1099511628211ull;
            }
        }
        return true;
    };
    bool ok = writeBytes(header, static_cast<size_t>(headerBytes));

    for (uint32_t y = 0; y < height && ok; y += kChunkRows) {
        const uint32_t rowsRemaining = height - y;
        const uint32_t rowsInChunk = rowsRemaining < kChunkRows ? rowsRemaining : kChunkRows;
        for (uint32_t dy = 0; dy < rowsInChunk; ++dy) {
            const uint8_t* src = pixels + static_cast<size_t>(y + dy) * width * 4u;
            uint8_t* dst = chunk.data() + static_cast<size_t>(dy) * rowBytes;
            if (swapRB) {
                for (uint32_t x = 0; x < width; ++x) {
                    dst[x * 3 + 0] = src[x * 4 + 2];
                    dst[x * 3 + 1] = src[x * 4 + 1];
                    dst[x * 3 + 2] = src[x * 4 + 0];
                }
            } else {
                for (uint32_t x = 0; x < width; ++x) {
                    dst[x * 3 + 0] = src[x * 4 + 0];
                    dst[x * 3 + 1] = src[x * 4 + 1];
                    dst[x * 3 + 2] = src[x * 4 + 2];
                }
            }
        }
        ok = writeBytes(chunk.data(), static_cast<size_t>(rowsInChunk) * rowBytes);
    }
    ok = (std::fclose(f) == 0) && ok;
    if (!ok) {
        std::remove(temporaryPath.c_str());
        return false;
    }

    // Publish within the destination directory. POSIX rename gives an atomic
    // replacement; Windows needs its explicit replace-existing variant.
#ifdef _WIN32
    const bool published = MoveFileExA(temporaryPath.c_str(), path.c_str(),
                                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    const bool published = std::rename(temporaryPath.c_str(), path.c_str()) == 0;
#endif
    if (!published) {
        std::remove(temporaryPath.c_str());
        return false;
    }
    if (receipt) *receipt = candidate;
    return true;
}

}  // namespace mdojo
