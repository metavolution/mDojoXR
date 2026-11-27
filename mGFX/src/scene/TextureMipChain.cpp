#include "mgfx/scene/TextureMipChain.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace mgfx::scene {

Rgba8MipLayout planRgba8MipChain(std::uint32_t width, std::uint32_t height,
                               bool generateMips, std::size_t maxBytes) {
    if (width == 0 || height == 0)
        throw std::invalid_argument("mip chain requires nonzero dimensions");
    Rgba8MipLayout result;
    for (;;) {
        const auto remaining = maxBytes - result.bytes;
        if (std::size_t(width) > remaining / 4U / height)
            throw TextureDecodeCapacityError("RGBA mip chain exceeds payload limit");
        const auto bytes = std::size_t(width) * height * 4U;
        result.levels[result.levelCount++] = {width, height, result.bytes, bytes};
        result.bytes += bytes;
        if (!generateMips || (width == 1 && height == 1)) break;
        width = std::max(1U, width / 2U);
        height = std::max(1U, height / 2U);
    }
    return result;
}

namespace {
std::size_t reducedLevelScratchBytes(std::uint32_t width, std::uint32_t height,
                                    std::size_t stride) {
    if (width == 0 || height == 0)
        throw std::invalid_argument("mip reduction requires nonzero dimensions");
    if (width == 1 && height == 1) return 0;
    width = std::max(1U, width / 2U);
    height = std::max(1U, height / 2U);
    if (std::size_t(width) > std::numeric_limits<std::size_t>::max() / stride / height)
        throw TextureDecodeCapacityError("mip reduction workspace overflow");
    return std::size_t(width) * height * stride;
}
} // namespace

std::size_t normalMeanScratchBytes(std::uint32_t width, std::uint32_t height) {
    return reducedLevelScratchBytes(width, height, sizeof(std::array<float, 3>));
}

std::size_t roughnessMipScratchBytes(std::uint32_t width, std::uint32_t height) {
    return reducedLevelScratchBytes(width, height, sizeof(float));
}

namespace {
enum class MipReduction { LinearComponents, SrgbColor, NormalDirection, NormalMean, GreenRoughness };

std::array<double, 3> unitDirection(double x, double y, double z) {
    const double len2 = x * x + y * y + z * z;
    // A resultant shorter than 0.01 has unstable orientation at RGBA8 precision.
    // Also treats an authored near-zero vector as neutral instead of amplifying it.
    if (!(len2 > 1e-4)) return {0.0, 0.0, 1.0};
    const double inverseLength = 1.0 / std::sqrt(len2);
    return {x * inverseLength, y * inverseLength, z * inverseLength};
}

const std::array<double, 256>& linearSrgbTable() {
    static const auto table = [] {
        std::array<double, 256> values{};
        for (std::size_t i = 0; i < values.size(); ++i) {
            const double c = static_cast<double>(i) / 255.0;
            values[i] = c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
        }
        return values;
    }();
    return table;
}

std::uint8_t encode(double linear, bool sRGB) {
    double c = std::clamp(linear, 0.0, 1.0);
    if (sRGB) c = c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
    return static_cast<std::uint8_t>(std::clamp(std::lround(c * 255.0), 0L, 255L));
}

Rgba8MipChain buildMipChain(const DecodedImage& base, MipReduction reduction,
                           std::size_t maxBytes, std::size_t maxScratchBytes = 0) {
    if (!base.pixels) throw std::invalid_argument("mip chain requires pixels");
    const bool sRGB = reduction == MipReduction::SrgbColor;
    const bool meanEncoding = reduction == MipReduction::NormalMean;
    const bool normal = reduction == MipReduction::NormalDirection || meanEncoding;
    const bool greenRoughness = reduction == MipReduction::GreenRoughness;
    Rgba8MipChain result;
    result.layout = planRgba8MipChain(base.width, base.height, true, maxBytes);
    const auto scratchBytes = meanEncoding ? normalMeanScratchBytes(base.width, base.height)
        : greenRoughness ? roughnessMipScratchBytes(base.width, base.height) : 0;
    if (scratchBytes > maxScratchBytes)
        throw TextureDecodeCapacityError("mip reduction workspace exceeds reserved bytes");
    std::vector<std::array<float, 3>> means(meanEncoding ? scratchBytes / sizeof(std::array<float, 3>) : 0);
    std::vector<float> roughnessMeans(greenRoughness ? scratchBytes / sizeof(float) : 0);
    result.pixels.resize(result.layout.bytes);
    std::memcpy(result.pixels.data(), base.pixels.get(), result.layout.levels[0].bytes);
    if (meanEncoding) {
        // Base samples must also represent unit-vector means, independently of
        // authored vector length. Lower levels read the ORIGINAL decoded base.
        for (std::size_t offset = 0; offset < result.layout.levels[0].bytes; offset += 4) {
            const auto direction = unitDirection(
                double(base.pixels[offset]) * (2.0 / 255.0) - 1.0,
                double(base.pixels[offset + 1]) * (2.0 / 255.0) - 1.0,
                double(base.pixels[offset + 2]) * (2.0 / 255.0) - 1.0);
            for (std::size_t c = 0; c < direction.size(); ++c)
                result.pixels[offset + c] = encode(direction[c] * 0.5 + 0.5, false);
        }
    }
    const auto& linearSrgb = linearSrgbTable();
    for (std::uint32_t level = 1; level < result.layout.levelCount; ++level) {
        const auto& src = result.layout.levels[level - 1];
        const auto& dst = result.layout.levels[level];
        // Destination footprints partition the WHOLE source, including odd edges.
        // Integer overlap weights avoid rounding a boundary into a missing texel.
        // X weights use units 1/dst.width; Y weights use 1/dst.height.
        const double weightSum = double(src.width) * src.height;
        for (std::uint32_t y = 0; y < dst.height; ++y) {
            const auto y0 = std::uint64_t(y) * src.height;
            const auto y1 = std::uint64_t(y + 1U) * src.height;
            for (std::uint32_t x = 0; x < dst.width; ++x) {
                const auto x0 = std::uint64_t(x) * src.width;
                const auto x1 = std::uint64_t(x + 1U) * src.width;
                std::array<double, 4> sum{};
                for (auto sy = y0 / dst.height; sy * dst.height < y1; ++sy) {
                    const auto wy = std::min(y1, (sy + 1U) * dst.height)
                                  - std::max(y0, sy * dst.height);
                    for (auto sx = x0 / dst.width; sx * dst.width < x1; ++sx) {
                        const auto wx = std::min(x1, (sx + 1U) * dst.width)
                                      - std::max(x0, sx * dst.width);
                        const double weight = double(wx) * double(wy);
                        const auto offset = src.offset + (std::size_t(sy) * src.width + sx) * 4U;
                        if (normal) {
                            std::array<double, 3> direction;
                            if (meanEncoding && level > 1) {
                                const auto& mean = means[std::size_t(sy) * src.width + sx];
                                for (std::size_t c = 0; c < direction.size(); ++c) direction[c] = mean[c];
                            } else {
                                const auto* source = meanEncoding ? base.pixels.get() : result.pixels.data();
                                direction = unitDirection(
                                    double(source[offset]) * (2.0 / 255.0) - 1.0,
                                    double(source[offset + 1]) * (2.0 / 255.0) - 1.0,
                                    double(source[offset + 2]) * (2.0 / 255.0) - 1.0);
                            }
                            for (std::size_t c = 0; c < direction.size(); ++c)
                                sum[c] += weight * direction[c];
                            sum[3] += weight * double(result.pixels[offset + 3]) / 255.0;
                        } else {
                            for (std::size_t c = 0; c < sum.size(); ++c) {
                                const auto value = result.pixels[offset + c];
                                double component = sRGB && c < 3 ? linearSrgb[value] : double(value) / 255.0;
                                if (greenRoughness && c == 1) {
                                    component = level == 1 ? component * component
                                        : roughnessMeans[std::size_t(sy) * src.width + sx];
                                }
                                sum[c] += weight * component;
                            }
                        }
                    }
                }
                const auto offset = dst.offset + (std::size_t(y) * dst.width + x) * 4U;
                if (meanEncoding) {
                    // Shrinking row-major output overwrites only source values
                    // whose entire footprint use is finished (axes halve or are 1).
                    // Keep floating means here; encoded RGB is never re-reduced.
                    auto& mean = means[std::size_t(y) * dst.width + x];
                    for (std::size_t c = 0; c < mean.size(); ++c) {
                        const double component = sum[c] / weightSum;
                        mean[c] = static_cast<float>(component);
                        result.pixels[offset + c] = encode(component * 0.5 + 0.5, false);
                    }
                    result.pixels[offset + 3] = encode(sum[3] / weightSum, false);
                } else if (normal) {
                    const auto direction = unitDirection(sum[0] / weightSum,
                        sum[1] / weightSum, sum[2] / weightSum);
                    for (std::size_t c = 0; c < direction.size(); ++c)
                        result.pixels[offset + c] = encode(direction[c] * 0.5 + 0.5, false);
                    result.pixels[offset + 3] = encode(sum[3] / weightSum, false);
                } else {
                    for (std::size_t c = 0; c < sum.size(); ++c) {
                        double component = sum[c] / weightSum;
                        if (greenRoughness && c == 1) {
                            // Same shrinking row-major workspace rule as normal
                            // means. Never square the quantized mip's G again.
                            roughnessMeans[std::size_t(y) * dst.width + x] = static_cast<float>(component);
                            component = std::sqrt(std::clamp(component, 0.0, 1.0));
                        }
                        result.pixels[offset + c] = encode(component, sRGB && c < 3);
                    }
                }
            }
        }
    }
    return result;
}
} // namespace

ColorMipChain buildColorMipChain(const DecodedImage& base, bool sRGB,
                                std::size_t maxBytes) {
    return buildMipChain(base, sRGB ? MipReduction::SrgbColor : MipReduction::LinearComponents, maxBytes);
}

Rgba8MipChain buildNormalMipChain(const DecodedImage& base, std::size_t maxBytes) {
    return buildMipChain(base, MipReduction::NormalDirection, maxBytes);
}

Rgba8MipChain buildNormalMeanMipChain(const DecodedImage& base,
                                     std::size_t maxBytes, std::size_t maxScratchBytes) {
    return buildMipChain(base, MipReduction::NormalMean, maxBytes, maxScratchBytes);
}

Rgba8MipChain buildScalarMipChain(const DecodedImage& base, std::size_t maxBytes) {
    return buildMipChain(base, MipReduction::LinearComponents, maxBytes);
}

Rgba8MipChain buildGreenRoughnessMipChain(const DecodedImage& base,
                                         std::size_t maxBytes, std::size_t maxScratchBytes) {
    return buildMipChain(base, MipReduction::GreenRoughness, maxBytes, maxScratchBytes);
}

} // namespace mgfx::scene
