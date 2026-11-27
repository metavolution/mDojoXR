#include "mgfx/procedural2B/surfaces/PatternTextureBaker.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <exception>
#include <future>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

#include "mgfx/procedural2B/math/ScalarField2D.h"
#include "mgfx/scene/BlockTextureEncoder.h"

namespace mgfx::procedural2B::surfaces {

namespace {

[[nodiscard]] bool isPowerOfTwo(std::uint32_t n) noexcept {
    return n != 0u && (n & (n - 1u)) == 0u;
}

[[nodiscard]] bool finiteSample(const SurfaceTexelSample& s) noexcept {
    return std::isfinite(s.linearAlbedo.x) && std::isfinite(s.linearAlbedo.y) &&
           std::isfinite(s.linearAlbedo.z) && std::isfinite(s.emissiveMask) &&
           std::isfinite(s.height) && std::isfinite(s.roughness) &&
           std::isfinite(s.metallic) && std::isfinite(s.ao);
}

[[nodiscard]] std::uint8_t floatToUnorm8(float x) noexcept {
    const float c = std::clamp(x, 0.0f, 1.0f);
    return static_cast<std::uint8_t>(std::lround(c * 255.0f));
}

[[nodiscard]] float linearToSrgbChannel(float lin) noexcept {
    const float c = std::clamp(lin, 0.0f, 1.0f);
    if (c <= 0.0031308f) return 12.92f * c;
    return 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

// Positive binary32 values have ordered bit patterns. Transition lookup matches
// the reference quantizer provided its target libm result is monotone and the
// floating-point environment stays fixed after table construction. Source
// inspection does not establish cross-target or all-rounding-mode equivalence.
// The baker validates finite samples before reaching color packing.
[[nodiscard]] const std::array<std::uint32_t, 255>& srgbUnorm8Thresholds() noexcept {
    static_assert(sizeof(float) == sizeof(std::uint32_t) &&
                  std::numeric_limits<float>::is_iec559 &&
                  std::numeric_limits<float>::radix == 2 &&
                  std::numeric_limits<float>::digits == 24,
                  "sRGB threshold lookup requires IEEE-754 binary32");
    static const std::array<std::uint32_t, 255> kThresholds = []() noexcept {
        std::array<std::uint32_t, 255> table{};
        constexpr std::uint32_t kOneBits = 0x3F800000u; // 1.0f
        std::uint32_t loBase = 0u;
        for (std::uint32_t k = 0u; k < 255u; ++k) {
            std::uint32_t lo = loBase;
            std::uint32_t hi = kOneBits;
            while (lo < hi) {
                const std::uint32_t mid = lo + ((hi - lo) >> 1u);
                const std::uint8_t q = floatToUnorm8(linearToSrgbChannel(std::bit_cast<float>(mid)));
                if (q > k) {
                    hi = mid;
                } else {
                    lo = mid + 1u;
                }
            }
            table[k] = lo;
            loBase = lo;
        }
        return table;
    }();
    return kThresholds;
}

[[nodiscard]] std::uint8_t linearToSrgbUnorm8(float lin) noexcept {
    if (lin <= 0.0f) return 0u;
    if (lin >= 1.0f) return 255u;
    const auto& thresholds = srgbUnorm8Thresholds();
    const std::uint32_t bits = std::bit_cast<std::uint32_t>(lin);
    const auto it = std::upper_bound(thresholds.begin(), thresholds.end(), bits);
    return static_cast<std::uint8_t>(it - thresholds.begin());
}

[[nodiscard]] std::shared_ptr<const scene::TexturePayload> buildPayload(
    scene::TexturePayloadFormat format,
    scene::TextureSource::Role role,
    std::uint32_t w,
    std::uint32_t h,
    std::vector<std::uint8_t> bytes,
    std::vector<scene::TextureMipSlice> mips) {
    return std::make_shared<const scene::TexturePayload>(
        scene::TexturePayload::fromPreparedMipData(
            format, role, w, h, std::move(bytes), std::move(mips)));
}

template <typename Fn>
void runRowStripes(
    std::uint32_t rowCount,
    bool allowParallel,
    core::TaskGraph* optionalTaskGraph,
    Fn&& fn) {
    if (!allowParallel || optionalTaskGraph == nullptr || rowCount < 4u) {
        fn(0u, rowCount);
        return;
    }
    const std::uint32_t stripes = std::min<std::uint32_t>(rowCount, 8u);
    const std::uint32_t rowsPerStripe = (rowCount + stripes - 1u) / stripes;
    std::vector<std::future<void>> futures;
    futures.reserve(stripes);
    std::exception_ptr failure;
    try {
        for (std::uint32_t k = 0u; k < stripes; ++k) {
            const std::uint32_t y0 = k * rowsPerStripe;
            const std::uint32_t y1 = std::min(rowCount, y0 + rowsPerStripe);
            if (y0 >= y1) break;
            futures.push_back(optionalTaskGraph->enqueue(
                [&fn, y0, y1]() { fn(y0, y1); }));
        }
    } catch (...) {
        failure = std::current_exception();
    }
    // Every accepted task borrows this stack and output array. Drain all of
    // them before propagating either submission or evaluation failure.
    for (auto& f : futures) {
        try { f.get(); }
        catch (...) { if (!failure) failure = std::current_exception(); }
    }
    if (failure) std::rethrow_exception(failure);
}

void drainFutures(std::vector<std::future<void>>& futures, std::exception_ptr& failure) {
    for (auto& f : futures) {
        try {
            if (f.valid()) f.get();
        } catch (...) {
            if (!failure) failure = std::current_exception();
        }
    }
    if (failure) std::rethrow_exception(failure);
}

struct MipFloatState {
    std::uint32_t w = 0u;
    std::uint32_t h = 0u;
    std::vector<math::vec4> colorEmissive; // rgb = linear albedo, a = linear emissiveMask
    std::vector<math::vec3> accumNormals;  // unnormalized averaged normal from mip 0 (exact multi-level Toksvig r = ||n||)
    std::vector<math::vec3> baseOrm;       // x = AO, y = mip-0 averaged perceptual roughness, z = metallic
    std::vector<float> toksvigRoughness;   // Toksvig-widened perceptual roughness for this mip level
};

struct BakeJobState {
    const SurfaceFieldEvaluator* evaluator = nullptr;
    TextureBakeParams params{};
    bool emitNormal = false;
    bool emitOrm = false;
    bool needNormalState = false;
    bool needColorEmissiveState = false;
    bool keepAlphaEmissiveInBaseColor = false;
    bool blockCompressed = false;
    bool active = false;
    bool done = false;

    std::uint32_t W0 = 0u;
    std::uint32_t H0 = 0u;
    std::size_t N0 = 0u;
    float inverseCount = 1.0f;

    std::vector<SurfaceTexelSample> mip0Samples;
    MipFloatState cur{};
    MipFloatState next{};
    std::uint32_t level = 0u;

    std::vector<std::uint8_t> colorBytes;
    std::vector<scene::TextureMipSlice> colorMips;
    std::vector<std::uint8_t> normalBytes;
    std::vector<scene::TextureMipSlice> normalMips;
    std::vector<std::uint8_t> ormBytes;
    std::vector<scene::TextureMipSlice> ormMips;
    std::vector<std::uint8_t> colorRgbaScratch;
    std::vector<std::uint8_t> ormRgbaScratch;
};

void initBakeJobState(BakeJobState& job,
                      const SurfaceFieldEvaluator& evaluator,
                      const TextureBakeParams& params,
                      bool shareSingleRgbaScratch) {
    job.evaluator = &evaluator;
    job.params = params;
    job.emitNormal = params.bakeNormalAndOrm && params.bakeNormal;
    job.emitOrm = params.bakeNormalAndOrm && params.bakeOrm;
    job.needNormalState = job.emitNormal || job.emitOrm;
    if (!params.bakeBaseColor && !job.needNormalState) {
        job.active = false;
        job.done = true;
        return;
    }
    job.active = true;
    job.needColorEmissiveState = params.bakeBaseColor || job.emitOrm;
    job.keepAlphaEmissiveInBaseColor = !job.emitOrm || params.retainEmissiveInBaseColorAlpha;
    job.blockCompressed = params.compression != TextureBakeCompression::UncompressedRgba8;
    job.W0 = std::max(4u, params.width);
    job.H0 = std::max(4u, params.height);
    job.N0 = static_cast<std::size_t>(job.W0) * job.H0;
    job.inverseCount = 1.0f / static_cast<float>(params.samplesPerAxis * params.samplesPerAxis);
    job.mip0Samples.resize(job.N0);
    job.cur.w = job.W0;
    job.cur.h = job.H0;
    if (job.needColorEmissiveState) job.cur.colorEmissive.resize(job.N0);
    if (job.needNormalState) job.cur.accumNormals.resize(job.N0);
    if (job.emitOrm) {
        job.cur.baseOrm.resize(job.N0);
        job.cur.toksvigRoughness.resize(job.N0);
    }

    if (job.blockCompressed) {
        if (params.bakeBaseColor) job.colorRgbaScratch.resize(job.N0 * 4u);
        if (job.emitOrm && !shareSingleRgbaScratch) job.ormRgbaScratch.resize(job.N0 * 4u);
    }

    // Reserve the actual complete chain, including skinny and legacy odd tiles.
    // A 1.5x base-level estimate can reallocate for a long 1D mip tail.
    std::size_t packedBytes = 0;
    std::size_t mipCount = 0;
    for (auto w = job.W0, h = job.H0;; w = std::max(1u, w / 2u), h = std::max(1u, h / 2u)) {
        packedBytes += job.blockCompressed
            ? scene::mipBytes4x4Block16(w, h)
            : static_cast<std::size_t>(w) * h * 4u;
        ++mipCount;
        if (w == 1u && h == 1u) break;
    }
    if (params.bakeBaseColor) { job.colorBytes.reserve(packedBytes); job.colorMips.reserve(mipCount); }
    if (job.emitNormal) { job.normalBytes.reserve(packedBytes); job.normalMips.reserve(mipCount); }
    if (job.emitOrm) { job.ormBytes.reserve(packedBytes); job.ormMips.reserve(mipCount); }
}

void evalMip0Rows(BakeJobState& job, std::uint32_t yBegin, std::uint32_t yEnd) {
    const auto& evaluator = *job.evaluator;
    const auto& params = job.params;
    const std::uint32_t W0 = job.W0;
    const std::uint32_t H0 = job.H0;
    if (params.samplesPerAxis == 1u) {
        for (std::uint32_t y = yBegin; y < yEnd; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * W0;
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(H0);
            for (std::uint32_t x = 0; x < W0; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(W0);
                SurfaceTexelSample s = evaluator ? evaluator({u, v}) : SurfaceTexelSample{};
                if (!finiteSample(s)) throw std::invalid_argument("non-finite procedural surface sample");
                s.linearAlbedo = glm::clamp(s.linearAlbedo, math::vec3(0.0f), math::vec3(1.0f));
                s.emissiveMask = std::clamp(s.emissiveMask, 0.0f, 1.0f);
                s.roughness = std::clamp(s.roughness, 0.04f, 1.0f);
                s.metallic = std::clamp(s.metallic, 0.0f, 1.0f);
                s.ao = std::clamp(s.ao, 0.0f, 1.0f);
                job.mip0Samples[row + x] = s;
            }
        }
        return;
    }
    for (std::uint32_t y = yBegin; y < yEnd; ++y) {
        const std::size_t row = static_cast<std::size_t>(y) * W0;
        // Admission bounds samplesPerAxis to four. Each coordinate is
        // independent of the other axis and can be reused across it.
        float vSamples[4]{};
        for (std::uint32_t sy = 0; sy < params.samplesPerAxis; ++sy) {
            vSamples[sy] = (static_cast<float>(y) +
                (static_cast<float>(sy) + 0.5f) / params.samplesPerAxis) / static_cast<float>(H0);
        }
        for (std::uint32_t x = 0; x < W0; ++x) {
            float uSamples[4]{};
            for (std::uint32_t sx = 0; sx < params.samplesPerAxis; ++sx) {
                uSamples[sx] = (static_cast<float>(x) +
                    (static_cast<float>(sx) + 0.5f) / params.samplesPerAxis) / static_cast<float>(W0);
            }
            SurfaceTexelSample sum{};
            sum.linearAlbedo = math::vec3(0.0f);
            sum.emissiveMask = sum.roughness = sum.metallic = sum.ao = 0.0f;
            double heightSum = 0.0;
            for (std::uint32_t sy = 0; sy < params.samplesPerAxis; ++sy) {
                for (std::uint32_t sx = 0; sx < params.samplesPerAxis; ++sx) {
                    SurfaceTexelSample s = evaluator ? evaluator({uSamples[sx], vSamples[sy]}) : SurfaceTexelSample{};
                    if (!finiteSample(s)) throw std::invalid_argument("non-finite procedural surface sample");
                    sum.linearAlbedo += glm::clamp(s.linearAlbedo, math::vec3(0.0f), math::vec3(1.0f));
                    sum.emissiveMask += std::clamp(s.emissiveMask, 0.0f, 1.0f);
                    sum.roughness += std::clamp(s.roughness, 0.04f, 1.0f);
                    sum.metallic += std::clamp(s.metallic, 0.0f, 1.0f);
                    sum.ao += std::clamp(s.ao, 0.0f, 1.0f);
                    heightSum += static_cast<double>(s.height);
                }
            }
            sum.linearAlbedo *= job.inverseCount;
            sum.emissiveMask *= job.inverseCount;
            sum.roughness *= job.inverseCount;
            sum.metallic *= job.inverseCount;
            sum.ao *= job.inverseCount;
            sum.height = static_cast<float>(heightSum /
                static_cast<double>(params.samplesPerAxis * params.samplesPerAxis));
            job.mip0Samples[row + x] = sum;
        }
    }
}

void extractMip0Rows(BakeJobState& job, std::uint32_t yBegin, std::uint32_t yEnd) {
    const auto& params = job.params;
    const std::uint32_t W0 = job.W0;
    const std::uint32_t H0 = job.H0;
    for (std::uint32_t y = yBegin; y < yEnd; ++y) {
        const std::uint32_t ym = y > 0u ? y - 1u : (params.seamlessWrap ? H0 - 1u : 0u);
        const std::uint32_t yp = y + 1u < H0 ? y + 1u : (params.seamlessWrap ? 0u : H0 - 1u);
        for (std::uint32_t x = 0; x < W0; ++x) {
            const std::size_t idx = static_cast<std::size_t>(y) * W0 + x;
            const auto& s = job.mip0Samples[idx];
            if (job.needColorEmissiveState) {
                job.cur.colorEmissive[idx] = {
                    s.linearAlbedo.x, s.linearAlbedo.y, s.linearAlbedo.z, s.emissiveMask};
            }

            if (job.needNormalState) {
                const std::uint32_t xm = x > 0u ? x - 1u : (params.seamlessWrap ? W0 - 1u : 0u);
                const std::uint32_t xp = x + 1u < W0 ? x + 1u : (params.seamlessWrap ? 0u : W0 - 1u);

                const float hL = job.mip0Samples[static_cast<std::size_t>(y) * W0 + xm].height;
                const float hR = job.mip0Samples[static_cast<std::size_t>(y) * W0 + xp].height;
                const float hD = job.mip0Samples[static_cast<std::size_t>(ym) * W0 + x].height;
                const float hU = job.mip0Samples[static_cast<std::size_t>(yp) * W0 + x].height;

                const float dhdu = (hR - hL) * 0.5f * static_cast<float>(W0);
                const float dhdv = (hU - hD) * 0.5f * static_cast<float>(H0);
                // Clamp high-frequency gradient spikes before normalization:
                float gx = -dhdu * params.normalHeightScale;
                float gy = -dhdv * params.normalHeightScale;
                // Extreme but finite inputs can overflow float intermediates.
                // Recompute only those cases in double, preserving ordinary output.
                if (!std::isfinite(gx)) gx = static_cast<float>(std::clamp(
                    -(static_cast<double>(hR) - hL) * 0.5 * W0 * params.normalHeightScale, -3.5, 3.5));
                if (!std::isfinite(gy)) gy = static_cast<float>(std::clamp(
                    -(static_cast<double>(hU) - hD) * 0.5 * H0 * params.normalHeightScale, -3.5, 3.5));
                gx = std::clamp(gx, -3.5f, 3.5f);
                gy = std::clamp(gy, -3.5f, 3.5f);
                job.cur.accumNormals[idx] = glm::normalize(math::vec3(gx, gy, 1.0f));
                if (job.emitOrm) {
                    job.cur.baseOrm[idx] = {s.ao, s.roughness, s.metallic};
                    job.cur.toksvigRoughness[idx] = s.roughness;
                }
            }
        }
    }
}

void packColorRows(const MipFloatState& cur,
                   bool keepAlphaEmissiveInBaseColor,
                   std::uint8_t* rgbaDst,
                   std::uint32_t yBegin,
                   std::uint32_t yEnd) noexcept {
    const std::size_t iBegin = static_cast<std::size_t>(yBegin) * cur.w;
    const std::size_t iEnd = static_cast<std::size_t>(yEnd) * cur.w;
    for (std::size_t i = iBegin; i < iEnd; ++i) {
        const math::vec4& ce = cur.colorEmissive[i];
        rgbaDst[4u * i + 0u] = linearToSrgbUnorm8(ce.x);
        rgbaDst[4u * i + 1u] = linearToSrgbUnorm8(ce.y);
        rgbaDst[4u * i + 2u] = linearToSrgbUnorm8(ce.z);
        rgbaDst[4u * i + 3u] = keepAlphaEmissiveInBaseColor ? floatToUnorm8(ce.w) : 255u;
    }
}

void encodeColorSlice(const BakeJobState& job,
                      const std::uint8_t* rgbaSrc,
                      std::uint8_t* blockDst,
                      core::TaskGraph* taskGraph) noexcept {
    if (job.params.compression == TextureBakeCompression::MobileAstc4x4Eac) {
        if (job.keepAlphaEmissiveInBaseColor) {
            scene::encodeAstc4x4RgbaMip(rgbaSrc, job.cur.w, job.cur.h, blockDst, taskGraph);
        } else {
            scene::encodeAstc4x4RgbMip(rgbaSrc, job.cur.w, job.cur.h, blockDst, taskGraph);
        }
    } else if (job.params.compression == TextureBakeCompression::DesktopBc7Bc5) {
        scene::encodeBc7RgbaMip(rgbaSrc, job.cur.w, job.cur.h, blockDst, taskGraph);
    }
}

void packUncompressedNormalRows(const MipFloatState& cur,
                                std::uint8_t* normalDst,
                                std::uint32_t yBegin,
                                std::uint32_t yEnd) noexcept {
    const std::size_t iBegin = static_cast<std::size_t>(yBegin) * cur.w;
    const std::size_t iEnd = static_cast<std::size_t>(yEnd) * cur.w;
    for (std::size_t i = iBegin; i < iEnd; ++i) {
        const math::vec3 rawN = cur.accumNormals[i];
        const float nLen = glm::length(rawN);
        const math::vec3 n = (nLen > 1.0e-5f) ? (rawN / nLen) : math::vec3(0.0f, 0.0f, 1.0f);
        normalDst[4u * i + 0u] = floatToUnorm8(n.x * 0.5f + 0.5f);
        normalDst[4u * i + 1u] = floatToUnorm8(n.y * 0.5f + 0.5f);
        normalDst[4u * i + 2u] = floatToUnorm8(n.z * 0.5f + 0.5f);
        normalDst[4u * i + 3u] = 255u;
    }
}

void packOrmRows(const MipFloatState& cur,
                 std::uint8_t* ormRgbaDst,
                 std::uint32_t yBegin,
                 std::uint32_t yEnd) noexcept {
    const std::size_t iBegin = static_cast<std::size_t>(yBegin) * cur.w;
    const std::size_t iEnd = static_cast<std::size_t>(yEnd) * cur.w;
    for (std::size_t i = iBegin; i < iEnd; ++i) {
        const math::vec3& o = cur.baseOrm[i];
        ormRgbaDst[4u * i + 0u] = floatToUnorm8(o.x);                     // R = Occlusion
        ormRgbaDst[4u * i + 1u] = floatToUnorm8(cur.toksvigRoughness[i]); // G = Perceptual Roughness (Toksvig-filtered)
        ormRgbaDst[4u * i + 2u] = floatToUnorm8(o.z);                     // B = Metallic
        ormRgbaDst[4u * i + 3u] = floatToUnorm8(cur.colorEmissive[i].w);  // A = Linear Emissive Mask (`ORME.a`)
    }
}

void encodeOrmSlice(const BakeJobState& job,
                    const std::uint8_t* ormRgbaSrc,
                    std::uint8_t* ormBlockDst,
                    core::TaskGraph* taskGraph) noexcept {
    if (job.params.compression == TextureBakeCompression::MobileAstc4x4Eac) {
        scene::encodeAstc4x4RgbaMip(ormRgbaSrc, job.cur.w, job.cur.h, ormBlockDst, taskGraph);
    } else if (job.params.compression == TextureBakeCompression::DesktopBc7Bc5) {
        scene::encodeBc7RgbaMip(ormRgbaSrc, job.cur.w, job.cur.h, ormBlockDst, taskGraph);
    }
}

void allocateNextMipBuffers(BakeJobState& job) {
    job.next.w = std::max(1u, job.cur.w >> 1u);
    job.next.h = std::max(1u, job.cur.h >> 1u);
    const std::size_t nextN = static_cast<std::size_t>(job.next.w) * job.next.h;
    if (job.needColorEmissiveState) job.next.colorEmissive.resize(nextN);
    if (job.needNormalState) job.next.accumNormals.resize(nextN);
    if (job.emitOrm) {
        job.next.baseOrm.resize(nextN);
        job.next.toksvigRoughness.resize(nextN);
    }
}

void downsampleMipRows(BakeJobState& job, std::uint32_t yBegin, std::uint32_t yEnd) noexcept {
    const auto& cur = job.cur;
    auto& next = job.next;
    for (std::uint32_t ny = yBegin; ny < yEnd; ++ny) {
        const std::uint32_t sy0 = std::min(cur.h - 1u, ny * 2u);
        const std::uint32_t sy1 = std::min(cur.h - 1u, ny * 2u + 1u);
        for (std::uint32_t nx = 0; nx < next.w; ++nx) {
            const std::uint32_t sx0 = std::min(cur.w - 1u, nx * 2u);
            const std::uint32_t sx1 = std::min(cur.w - 1u, nx * 2u + 1u);

            const std::size_t i00 = static_cast<std::size_t>(sy0) * cur.w + sx0;
            const std::size_t i10 = static_cast<std::size_t>(sy0) * cur.w + sx1;
            const std::size_t i01 = static_cast<std::size_t>(sy1) * cur.w + sx0;
            const std::size_t i11 = static_cast<std::size_t>(sy1) * cur.w + sx1;

            const std::size_t dst = static_cast<std::size_t>(ny) * next.w + nx;
            if (job.needColorEmissiveState) next.colorEmissive[dst] =
                0.25f * (cur.colorEmissive[i00] + cur.colorEmissive[i10] +
                         cur.colorEmissive[i01] + cur.colorEmissive[i11]);

            if (job.needNormalState) {
                const math::vec3 avgN =
                    0.25f * (cur.accumNormals[i00] + cur.accumNormals[i10] +
                             cur.accumNormals[i01] + cur.accumNormals[i11]);
                next.accumNormals[dst] = avgN;
                if (job.emitOrm) {
                    const float rLen = glm::length(avgN);
                    const math::vec3 avgOrm =
                        0.25f * (cur.baseOrm[i00] + cur.baseOrm[i10] +
                                 cur.baseOrm[i01] + cur.baseOrm[i11]);
                    next.baseOrm[dst] = avgOrm;

                    // Approximate Toksvig normal variance -> GGX alpha^2 addition:
                    //   sigma_n^2 = (1 - r) / max(r, 0.05)
                    //   alpha_mip = sqrt(alpha_0^2 + toksvigStrength * sigma_n^2)
                    const float clampedR = std::clamp(rLen, 0.05f, 1.0f);
                    const float normalVariance = (1.0f - clampedR) / clampedR;
                    const float alpha0 = avgOrm.y * avgOrm.y;
                    const float alphaMip = std::min(
                        1.0f, std::sqrt(alpha0 * alpha0 + job.params.toksvigStrength * normalVariance));
                    const float roughMip = std::max(avgOrm.y, std::sqrt(alphaMip));

                    next.toksvigRoughness[dst] = std::clamp(roughMip, 0.04f, 1.0f);
                }
            }
        }
    }
}

[[nodiscard]] std::size_t prepareColorSlice(BakeJobState& job, std::size_t sliceBytes) {
    const std::size_t baseOffset = job.colorBytes.size();
    job.colorMips.push_back(scene::TextureMipSlice{
        .level = job.level,
        .width = job.cur.w,
        .height = job.cur.h,
        .offset = baseOffset,
        .size = sliceBytes,
    });
    job.colorBytes.resize(baseOffset + sliceBytes);
    return baseOffset;
}

[[nodiscard]] std::size_t prepareNormalSlice(BakeJobState& job, std::size_t sliceBytes) {
    const std::size_t baseOffset = job.normalBytes.size();
    job.normalMips.push_back(scene::TextureMipSlice{
        .level = job.level,
        .width = job.cur.w,
        .height = job.cur.h,
        .offset = baseOffset,
        .size = sliceBytes,
    });
    job.normalBytes.resize(baseOffset + sliceBytes);
    return baseOffset;
}

[[nodiscard]] std::size_t prepareOrmSlice(BakeJobState& job, std::size_t sliceBytes) {
    const std::size_t baseOffset = job.ormBytes.size();
    job.ormMips.push_back(scene::TextureMipSlice{
        .level = job.level,
        .width = job.cur.w,
        .height = job.cur.h,
        .offset = baseOffset,
        .size = sliceBytes,
    });
    job.ormBytes.resize(baseOffset + sliceBytes);
    return baseOffset;
}

[[nodiscard]] BakedTextureSet finalizeBakeJobState(BakeJobState& job) {
    BakedTextureSet result{};
    if (!job.active) return result;

    auto baseColorFormat = scene::TexturePayloadFormat::Rgba8Srgb;
    auto normalFormat    = scene::TexturePayloadFormat::Rgba8Unorm;
    auto ormFormat       = scene::TexturePayloadFormat::Rgba8Unorm;
    if (job.params.compression == TextureBakeCompression::MobileAstc4x4Eac) {
        baseColorFormat = scene::TexturePayloadFormat::Astc4x4Srgb;
        normalFormat    = scene::TexturePayloadFormat::EacR11G11Unorm;
        ormFormat       = scene::TexturePayloadFormat::Astc4x4Unorm;
    } else if (job.params.compression == TextureBakeCompression::DesktopBc7Bc5) {
        baseColorFormat = scene::TexturePayloadFormat::Bc7Srgb;
        normalFormat    = scene::TexturePayloadFormat::Bc5Unorm;
        ormFormat       = scene::TexturePayloadFormat::Bc7Unorm;
    }

    if (job.params.bakeBaseColor) {
        result.baseColor = buildPayload(
            baseColorFormat,
            scene::TextureSource::Role::Color,
            job.W0, job.H0, std::move(job.colorBytes), std::move(job.colorMips));
    }
    if (job.emitNormal) {
        result.normal = buildPayload(
            normalFormat,
            scene::TextureSource::Role::Normal,
            job.W0, job.H0, std::move(job.normalBytes), std::move(job.normalMips));
    }
    if (job.emitOrm) {
        result.metallicRoughnessAo = buildPayload(
            ormFormat,
            scene::TextureSource::Role::ScalarData,
            job.W0, job.H0, std::move(job.ormBytes), std::move(job.ormMips));
    }
    return result;
}

} // namespace

std::uint64_t estimateTextureBakeWorkingBytes(const TextureBakeParams& params) {
    constexpr std::uint32_t kMaxDimension = 2048u;
    if (params.width > kMaxDimension || params.height > kMaxDimension ||
        params.samplesPerAxis == 0u || params.samplesPerAxis > 4u ||
        !std::isfinite(params.normalHeightScale) || params.normalHeightScale < 0.0f ||
        !std::isfinite(params.toksvigStrength) || params.toksvigStrength < 0.0f) {
        throw std::invalid_argument("invalid procedural texture bake parameters");
    }
    if (params.dimensionPolicy == TextureDimensionPolicy::RequirePowerOfTwo &&
        (params.width < 4u || params.height < 4u ||
         !isPowerOfTwo(params.width) || !isPowerOfTwo(params.height))) {
        throw std::invalid_argument("procedural texture dimensions must be powers of two in [4, 2048]");
    }
    if (params.dimensionPolicy != TextureDimensionPolicy::LegacyClampMinimum &&
        params.dimensionPolicy != TextureDimensionPolicy::RequirePowerOfTwo) {
        throw std::invalid_argument("invalid procedural texture dimension policy");
    }
    if (params.compression != TextureBakeCompression::UncompressedRgba8 &&
        params.compression != TextureBakeCompression::MobileAstc4x4Eac &&
        params.compression != TextureBakeCompression::DesktopBc7Bc5) {
        throw std::invalid_argument("invalid procedural texture compression mode");
    }
    const bool emitNormal = params.bakeNormalAndOrm && params.bakeNormal;
    const bool emitOrm = params.bakeNormalAndOrm && params.bakeOrm;
    const bool needNormalState = emitNormal || emitOrm;
    const bool needColorEmissiveState = params.bakeBaseColor || emitOrm;
    if (!params.bakeBaseColor && !needNormalState) return 0;
    const std::uint64_t width = std::max(4u, params.width);
    const std::uint64_t height = std::max(4u, params.height);
    const std::uint64_t texels = width * height;
    const bool blockCompressed = params.compression != TextureBakeCompression::UncompressedRgba8;
    std::uint64_t mipTexels = 0;
    std::uint64_t mipBlockBytes = 0;
    std::uint64_t mipCount = 0;
    for (auto w = width, h = height;; w = std::max<std::uint64_t>(1, w / 2), h = std::max<std::uint64_t>(1, h / 2)) {
        mipTexels += w * h;
        mipBlockBytes += scene::mipBytes4x4Block16(static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h));
        ++mipCount;
        if (w == 1 && h == 1) break;
    }
    const std::uint64_t channels = std::uint64_t(params.bakeBaseColor) +
        std::uint64_t(emitNormal) + std::uint64_t(emitOrm);
    const std::uint64_t floatBytesPerTexel =
        (needColorEmissiveState ? sizeof(math::vec4) : 0u) +
        (needNormalState ? sizeof(math::vec3) : 0u) +
        (emitOrm ? sizeof(math::vec3) + sizeof(float) : 0u);
    const std::uint64_t perChannelPayloadBytes = blockCompressed ? mipBlockBytes : (4u * mipTexels);
    const std::uint64_t rgbaEncodeScratchBytes =
        (blockCompressed && (params.bakeBaseColor || emitOrm)) ? (4u * texels) : 0u;
    // Validated dimensions <=2048 bound every product even on a 32-bit host.
    // Two full float levels overestimate current+next, including thin/odd mips.
    const std::uint64_t bytes = texels * (sizeof(SurfaceTexelSample) + 2u * floatBytesPerTexel) +
        rgbaEncodeScratchBytes +
        channels * (perChannelPayloadBytes + mipCount * sizeof(scene::TextureMipSlice));
    if (bytes > params.maxWorkingBytes)
        throw GenerationAdmissionError(AdmissionFailure::ScratchBudget,
            "procedural texture working storage exceeds limit: " + std::to_string(bytes) +
            " > " + std::to_string(params.maxWorkingBytes));
    return bytes;
}

BakedTextureSet bakeProceduralTextureSet(
    const SurfaceFieldEvaluator& evaluator,
    const TextureBakeParams& params,
    core::TaskGraph* optionalTaskGraph) {
    (void)estimateTextureBakeWorkingBytes(params);
    BakeJobState job{};
    initBakeJobState(job, evaluator, params, /*shareSingleRgbaScratch=*/true);
    if (!job.active) return {};

    // 1. Evaluate Mip 0 in floating-point linear space:
    runRowStripes(job.H0, job.H0 >= 64u, optionalTaskGraph,
        [&](std::uint32_t yBegin, std::uint32_t yEnd) {
            evalMip0Rows(job, yBegin, yEnd);
        });

    // 2. Derive Mip 0 tangent-space normals from height field via central differences:
    runRowStripes(job.H0, job.N0 >= 16384u && job.H0 >= 16u, optionalTaskGraph,
        [&](std::uint32_t yBegin, std::uint32_t yEnd) {
            extractMip0Rows(job, yBegin, yEnd);
        });

    // All row tasks have drained and derived mip-0 state owns what remains.
    // Drop the original samples before packing/downsampling to reduce residency.
    std::vector<SurfaceTexelSample>().swap(job.mip0Samples);

    // 3. Build complete mip pyramid with coupled Toksvig normal-variance roughness widening:
    while (true) {
        const std::size_t levelTexels = static_cast<std::size_t>(job.cur.w) * job.cur.h;
        const std::size_t sliceBytes = job.blockCompressed
            ? scene::mipBytes4x4Block16(job.cur.w, job.cur.h)
            : (levelTexels * 4u);
        const bool parallelLevel = levelTexels >= 16384u && job.cur.h >= 16u;

        if (job.params.bakeBaseColor) {
            const std::size_t baseOffset = prepareColorSlice(job, sliceBytes);
            std::uint8_t* blockDst = job.colorBytes.data() + baseOffset;
            std::uint8_t* rgbaDst = job.blockCompressed ? job.colorRgbaScratch.data() : blockDst;
            runRowStripes(job.cur.h, parallelLevel, optionalTaskGraph,
                [&](std::uint32_t yBegin, std::uint32_t yEnd) {
                    packColorRows(job.cur, job.keepAlphaEmissiveInBaseColor, rgbaDst, yBegin, yEnd);
                });
            if (job.blockCompressed) {
                encodeColorSlice(job, rgbaDst, blockDst, optionalTaskGraph);
            }
        }

        if (job.emitNormal) {
            const std::size_t baseOffset = prepareNormalSlice(job, sliceBytes);
            std::uint8_t* normalDst = job.normalBytes.data() + baseOffset;
            if (job.params.compression == TextureBakeCompression::MobileAstc4x4Eac) {
                scene::encodeEacR11G11NormalMip(
                    job.cur.accumNormals.data(), job.cur.w, job.cur.h, normalDst, optionalTaskGraph);
            } else if (job.params.compression == TextureBakeCompression::DesktopBc7Bc5) {
                scene::encodeBc5NormalMip(
                    job.cur.accumNormals.data(), job.cur.w, job.cur.h, normalDst, optionalTaskGraph);
            } else {
                runRowStripes(job.cur.h, parallelLevel, optionalTaskGraph,
                    [&](std::uint32_t yBegin, std::uint32_t yEnd) {
                        packUncompressedNormalRows(job.cur, normalDst, yBegin, yEnd);
                    });
            }
        }

        if (job.emitOrm) {
            const std::size_t baseOffset = prepareOrmSlice(job, sliceBytes);
            std::uint8_t* ormBlockDst = job.ormBytes.data() + baseOffset;
            std::uint8_t* ormRgbaDst = job.blockCompressed ? job.colorRgbaScratch.data() : ormBlockDst;
            runRowStripes(job.cur.h, parallelLevel, optionalTaskGraph,
                [&](std::uint32_t yBegin, std::uint32_t yEnd) {
                    packOrmRows(job.cur, ormRgbaDst, yBegin, yEnd);
                });
            if (job.blockCompressed) {
                encodeOrmSlice(job, ormRgbaDst, ormBlockDst, optionalTaskGraph);
            }
        }

        if (job.cur.w == 1u && job.cur.h == 1u) break;

        allocateNextMipBuffers(job);
        const std::size_t nextN = static_cast<std::size_t>(job.next.w) * job.next.h;
        runRowStripes(job.next.h, nextN >= 16384u && job.next.h >= 16u, optionalTaskGraph,
            [&](std::uint32_t yBegin, std::uint32_t yEnd) {
                downsampleMipRows(job, yBegin, yEnd);
            });
        std::swap(job.cur, job.next);
        ++job.level;
    }

    return finalizeBakeJobState(job);
}

std::vector<BakedTextureSet> bakePatternTextureSetBatch(
    std::span<const PatternTextureBakeRequest> requests,
    core::TaskGraph* optionalTaskGraph) {
    // Validate working-storage contracts for every request before allocating or submitting work.
    for (const auto& req : requests) {
        (void)estimateTextureBakeWorkingBytes(req.params);
    }
    if (requests.empty()) return {};
    if (requests.size() == 1u) {
        std::vector<BakedTextureSet> out;
        out.push_back(bakeProceduralTextureSet(
            requests[0].evaluator, requests[0].params, optionalTaskGraph));
        return out;
    }
    if (optionalTaskGraph == nullptr) {
        std::vector<BakedTextureSet> out;
        out.reserve(requests.size());
        for (const auto& req : requests) {
            out.push_back(bakeProceduralTextureSet(req.evaluator, req.params, nullptr));
        }
        return out;
    }

    std::vector<BakeJobState> jobs(requests.size());
    bool anyActive = false;
    for (std::size_t i = 0; i < requests.size(); ++i) {
        initBakeJobState(
            jobs[i], requests[i].evaluator, requests[i].params,
            /*shareSingleRgbaScratch=*/false);
        if (jobs[i].active) anyActive = true;
    }
    if (!anyActive) {
        return std::vector<BakedTextureSet>(requests.size());
    }

    // All TaskGraph submissions and future.get() waits happen strictly on the caller
    // thread (host-driven 2D flattened phases). Zero nested TaskGraph waits ever occur.
    auto enqueueStripesAll = [&](auto&& allowParallelFn, auto&& rowCountFn, auto&& runFn) {
        std::vector<std::future<void>> futures;
        std::exception_ptr failure;
        try {
            for (auto& job : jobs) {
                if (!job.active || job.done) continue;
                const std::uint32_t rows = rowCountFn(job);
                if (rows == 0u) continue;
                const bool split = allowParallelFn(job) && rows >= 4u;
                const std::uint32_t stripes = split ? std::min<std::uint32_t>(rows, 8u) : 1u;
                const std::uint32_t rowsPerStripe = (rows + stripes - 1u) / stripes;
                for (std::uint32_t k = 0u; k < stripes; ++k) {
                    const std::uint32_t y0 = k * rowsPerStripe;
                    const std::uint32_t y1 = std::min(rows, y0 + rowsPerStripe);
                    if (y0 >= y1) break;
                    BakeJobState* jobPtr = &job;
                    futures.push_back(optionalTaskGraph->enqueue(
                        [jobPtr, y0, y1, &runFn]() { runFn(*jobPtr, y0, y1); }));
                }
            }
        } catch (...) {
            failure = std::current_exception();
        }
        drainFutures(futures, failure);
    };

    // Phase 1: 2D flattened Mip-0 procedural texel evaluation across all requests.
    enqueueStripesAll(
        [](const BakeJobState& j) { return j.H0 >= 64u; },
        [](const BakeJobState& j) { return j.H0; },
        [](BakeJobState& j, std::uint32_t y0, std::uint32_t y1) {
            evalMip0Rows(j, y0, y1);
        });

    // Phase 2: 2D flattened Mip-0 normal extraction & early release of mip0Samples.
    enqueueStripesAll(
        [](const BakeJobState& j) { return j.N0 >= 16384u && j.H0 >= 16u; },
        [](const BakeJobState& j) { return j.H0; },
        [](BakeJobState& j, std::uint32_t y0, std::uint32_t y1) {
            extractMip0Rows(j, y0, y1);
        });
    for (auto& job : jobs) {
        std::vector<SurfaceTexelSample>().swap(job.mip0Samples);
    }

    // Phase 3: Mip-pyramid loop across all active jobs, fanning out independent channel
    // pack + block-encode tasks concurrently across workers with nullptr inner TaskGraph.
    while (true) {
        bool anyRemaining = false;
        std::vector<std::future<void>> channelFutures;
        std::exception_ptr failure;
        try {
            for (auto& job : jobs) {
                if (!job.active || job.done) continue;
                anyRemaining = true;
                const std::size_t levelTexels = static_cast<std::size_t>(job.cur.w) * job.cur.h;
                const std::size_t sliceBytes = job.blockCompressed
                    ? scene::mipBytes4x4Block16(job.cur.w, job.cur.h)
                    : (levelTexels * 4u);
                BakeJobState* jobPtr = &job;

                if (job.params.bakeBaseColor) {
                    const std::size_t baseOffset = prepareColorSlice(job, sliceBytes);
                    channelFutures.push_back(optionalTaskGraph->enqueue([jobPtr, baseOffset]() {
                        std::uint8_t* blockDst = jobPtr->colorBytes.data() + baseOffset;
                        std::uint8_t* rgbaDst = jobPtr->blockCompressed
                            ? jobPtr->colorRgbaScratch.data()
                            : blockDst;
                        packColorRows(jobPtr->cur, jobPtr->keepAlphaEmissiveInBaseColor,
                                      rgbaDst, 0u, jobPtr->cur.h);
                        if (jobPtr->blockCompressed) {
                            encodeColorSlice(*jobPtr, rgbaDst, blockDst, nullptr);
                        }
                    }));
                }

                if (job.emitNormal) {
                    const std::size_t baseOffset = prepareNormalSlice(job, sliceBytes);
                    channelFutures.push_back(optionalTaskGraph->enqueue([jobPtr, baseOffset]() {
                        std::uint8_t* normalDst = jobPtr->normalBytes.data() + baseOffset;
                        if (jobPtr->params.compression == TextureBakeCompression::MobileAstc4x4Eac) {
                            scene::encodeEacR11G11NormalMip(
                                jobPtr->cur.accumNormals.data(), jobPtr->cur.w, jobPtr->cur.h,
                                normalDst, nullptr);
                        } else if (jobPtr->params.compression == TextureBakeCompression::DesktopBc7Bc5) {
                            scene::encodeBc5NormalMip(
                                jobPtr->cur.accumNormals.data(), jobPtr->cur.w, jobPtr->cur.h,
                                normalDst, nullptr);
                        } else {
                            packUncompressedNormalRows(jobPtr->cur, normalDst, 0u, jobPtr->cur.h);
                        }
                    }));
                }

                if (job.emitOrm) {
                    const std::size_t baseOffset = prepareOrmSlice(job, sliceBytes);
                    channelFutures.push_back(optionalTaskGraph->enqueue([jobPtr, baseOffset]() {
                        std::uint8_t* ormBlockDst = jobPtr->ormBytes.data() + baseOffset;
                        std::uint8_t* ormRgbaDst = jobPtr->blockCompressed
                            ? jobPtr->ormRgbaScratch.data()
                            : ormBlockDst;
                        packOrmRows(jobPtr->cur, ormRgbaDst, 0u, jobPtr->cur.h);
                        if (jobPtr->blockCompressed) {
                            encodeOrmSlice(*jobPtr, ormRgbaDst, ormBlockDst, nullptr);
                        }
                    }));
                }
            }
        } catch (...) {
            failure = std::current_exception();
        }
        drainFutures(channelFutures, failure);
        if (!anyRemaining) break;

        bool anyDownsample = false;
        for (auto& job : jobs) {
            if (!job.active || job.done) continue;
            if (job.cur.w == 1u && job.cur.h == 1u) {
                job.done = true;
                continue;
            }
            allocateNextMipBuffers(job);
            anyDownsample = true;
        }
        if (!anyDownsample) break;

        enqueueStripesAll(
            [](const BakeJobState& j) {
                const std::size_t nextN = static_cast<std::size_t>(j.next.w) * j.next.h;
                return nextN >= 16384u && j.next.h >= 16u;
            },
            [](const BakeJobState& j) { return j.next.h; },
            [](BakeJobState& j, std::uint32_t y0, std::uint32_t y1) {
                downsampleMipRows(j, y0, y1);
            });

        for (auto& job : jobs) {
            if (!job.active || job.done) continue;
            std::swap(job.cur, job.next);
            ++job.level;
        }
    }

    std::vector<BakedTextureSet> results;
    results.reserve(jobs.size());
    for (auto& job : jobs) {
        results.push_back(finalizeBakeJobState(job));
    }
    return results;
}

RegisteredTextureIndices registerBakedTextures(
    SceneCompiler& compiler,
    const std::string& uriPrefix,
    const BakedTextureSet& baked,
    bool seamlessWrap) {
    const auto wrap = seamlessWrap
        ? scene::TextureSource::Wrap::Repeat
        : scene::TextureSource::Wrap::ClampToEdge;

    RegisteredTextureIndices out{};
    if (baked.baseColor) {
        out.baseColorTex = compiler.addPreparedTexture(
            uriPrefix + "_basecolor", baked.baseColor,
            scene::TextureSource::Role::Color, /*sRGB=*/true, wrap, wrap);
    }
    if (baked.normal) {
        out.normalTex = compiler.addPreparedTexture(
            uriPrefix + "_normal", baked.normal,
            scene::TextureSource::Role::Normal, /*sRGB=*/false, wrap, wrap);
    }
    if (baked.metallicRoughnessAo) {
        out.ormTex = compiler.addPreparedTexture(
            uriPrefix + "_orm", baked.metallicRoughnessAo,
            scene::TextureSource::Role::ScalarData, /*sRGB=*/false, wrap, wrap);
    }
    return out;
}

// ─── Curated Procedural Surface Evaluators ───────────────────────────────────

SurfaceFieldEvaluator makeTimberWithInlayEvaluator(
    const math::vec3& woodLightLinear,
    const math::vec3& woodDarkLinear,
    const math::vec3& inlayTintLinear,
    const SeedTree& seed,
    const math2B::PatternGraph* optionalInlayGraph,
    math::vec2 graphDomainMin,
    math::vec2 graphDomainMax,
    float baseRoughness) {
    const auto grainSeed = static_cast<std::uint32_t>(seed.child("timber_grain").key() & 0xFFFFFFFFu);
    const math::vec2 graphDomainSpan = graphDomainMax - graphDomainMin;

    return [=](const math::vec2& uv) -> SurfaceTexelSample {
        // Periodic wood-ring FBM elongated along V (longitudinal timber fiber):
        const float warpVal = math2B::fbmValue2D(uv * math::vec2(4.0f, 4.0f), 3u, grainSeed, 2.0f, 0.5f, 4);
        const float ringCoord = uv.x * 14.0f + warpVal * 2.8f;
        const float ringWave = 0.5f + 0.5f * std::sin(ringCoord * 6.2831853f);
        const float fineFiberVal = math2B::fbmValue2D(uv * math::vec2(32.0f, 8.0f), 2u, grainSeed ^ 0x7711u, 2.0f, 0.5f, 8);
        const float woodMix = std::clamp(0.68f * ringWave + 0.32f * (0.5f + 0.5f * fineFiberVal), 0.0f, 1.0f);

        SurfaceTexelSample s{};
        s.linearAlbedo = glm::mix(woodDarkLinear, woodLightLinear, woodMix);
        s.height = 0.0022f * woodMix + 0.0008f * fineFiberVal;
        s.roughness = std::clamp(baseRoughness + 0.10f * (1.0f - woodMix), 0.08f, 0.96f);
        s.metallic = 0.0f;
        s.ao = 0.90f + 0.10f * woodMix;
        s.emissiveMask = 0.0f;

        if (optionalInlayGraph != nullptr && !optionalInlayGraph->edges.empty()) {
            const math::vec2 p = graphDomainMin + uv * graphDomainSpan;
            const auto q = optionalInlayGraph->querySdf2D(p);
            // Smooth chamfered groove border around inlaid circuit/mycelium trace:
            const float grooveMask = std::clamp(1.0f - q.signedDistance / 0.012f, 0.0f, 1.0f);
            const float coreMask = std::clamp(0.5f - q.signedDistance / 0.0045f, 0.0f, 1.0f);
            if (grooveMask > 0.0f) {
                s.height -= 0.0065f * grooveMask;
                s.ao *= (1.0f - 0.35f * grooveMask * (1.0f - coreMask));
                s.linearAlbedo = glm::mix(s.linearAlbedo, inlayTintLinear, coreMask);
                s.metallic = glm::mix(s.metallic, 0.72f, coreMask);
                s.roughness = glm::mix(s.roughness, 0.24f, coreMask);
                s.emissiveMask = std::clamp(coreMask * std::clamp(q.flowIntensity, 0.35f, 1.0f), 0.0f, 1.0f);
            }
        }
        return s;
    };
}

SurfaceFieldEvaluator makeStonePatinaEvaluator(
    const math::vec3& stoneBaseLinear,
    const math::vec3& patinaTintLinear,
    const SeedTree& seed,
    const patterns::ReactionDiffusionField* optionalRd,
    const math2B::PatternGraph* optionalVeinGraph,
    math::vec2 graphDomainMin,
    math::vec2 graphDomainMax) {
    const auto rockSeed = static_cast<std::uint32_t>(seed.child("stone").key() & 0xFFFFFFFFu);
    const math::vec2 graphDomainSpan = graphDomainMax - graphDomainMin;

    return [=](const math::vec2& uv) -> SurfaceTexelSample {
        const float strata = math2B::ridgedFbm2D(uv * 4.0f, 4u, rockSeed, 2.0f, 0.52f, 4);
        const float microVal = math2B::fbmValue2D(uv * 16.0f, 3u, rockSeed ^ 0x33AAu, 2.0f, 0.5f, 16);

        SurfaceTexelSample s{};
        s.linearAlbedo = stoneBaseLinear * (0.72f + 0.45f * strata + 0.12f * microVal);
        s.height = 0.008f * strata + 0.0018f * microVal;
        s.roughness = std::clamp(0.82f - 0.18f * strata, 0.12f, 0.98f);
        s.metallic = 0.02f;
        s.ao = std::clamp(0.76f + 0.24f * strata, 0.3f, 1.0f);

        if (optionalRd != nullptr && optionalRd->width > 0u) {
            const auto rd = optionalRd->samplePeriodic(uv);
            const float patina = std::clamp((rd.vNormalized - 0.38f) * 2.2f, 0.0f, 1.0f);
            s.linearAlbedo = glm::mix(s.linearAlbedo, patinaTintLinear, patina * 0.78f);
            s.height += 0.003f * patina;
            s.roughness = glm::mix(s.roughness, 0.88f, patina);
        }

        if (optionalVeinGraph != nullptr && !optionalVeinGraph->edges.empty()) {
            const math::vec2 p = graphDomainMin + uv * graphDomainSpan;
            const auto q = optionalVeinGraph->querySdf2D(p);
            const float coreMask = std::clamp(0.5f - q.signedDistance / 0.005f, 0.0f, 1.0f);
            if (coreMask > 0.0f) {
                s.linearAlbedo = glm::mix(s.linearAlbedo, patinaTintLinear * 1.25f, coreMask);
                s.height -= 0.004f * coreMask;
                s.roughness = glm::mix(s.roughness, 0.28f, coreMask);
                s.emissiveMask = std::clamp(coreMask * q.flowIntensity, 0.0f, 1.0f);
            }
        }
        return s;
    };
}

SurfaceFieldEvaluator makeKumikoScreenEvaluator(
    const patterns::CellularPatternField& cellular,
    const math::vec3& frameTimberLinear,
    const math::vec3& paperGlowLinear,
    float paperEmissiveMask,
    math::vec2 domainMin,
    math::vec2 domainMax) {
    // Capture only SDF evaluation state; cellular.graph is never read by evaluateSdf2D.
    patterns::CellularPatternField lightField{};
    lightField.copySdfStateFrom(cellular);
    const math::vec2 domainSpan = domainMax - domainMin;

    return [lightField = std::move(lightField),
            frameTimberLinear,
            paperGlowLinear,
            paperEmissiveMask,
            domainMin,
            domainSpan](const math::vec2& uv) -> SurfaceTexelSample {
        const math::vec2 p = domainMin + uv * domainSpan;
        const auto c = lightField.evaluateSdf2D(p);
        // c.ribSignedDistance < 0 inside wooden Kumiko rib, > 0 inside open Washi cell:
        const float ribMask = std::clamp(0.5f - c.ribSignedDistance / 0.004f, 0.0f, 1.0f);
        const float frameAo = std::clamp(0.72f + 0.28f * std::clamp(c.ribSignedDistance / 0.03f, 0.0f, 1.0f),
                                         0.55f, 1.0f);
        const float cellTint = 0.90f + 0.10f * c.cellRandom01;

        SurfaceTexelSample s{};
        s.linearAlbedo = glm::mix(paperGlowLinear * cellTint, frameTimberLinear, ribMask);
        s.height = 0.009f * ribMask;
        s.roughness = glm::mix(0.76f, 0.54f, ribMask);
        s.metallic = 0.0f;
        s.ao = glm::mix(frameAo, 0.96f, ribMask);
        s.emissiveMask = (1.0f - ribMask) * paperEmissiveMask * cellTint;
        return s;
    };
}

SurfaceFieldEvaluator makeBotanicalSurfaceEvaluator(
    const math::vec3& primaryLinear,
    const math::vec3& secondaryLinear,
    const SeedTree& seed,
    bool isFissuredBark,
    float veinEmissiveTipBoost) {
    const auto botSeed = static_cast<std::uint32_t>(seed.child("botany_tex").key() & 0xFFFFFFFFu);

    return [=](const math::vec2& uv) -> SurfaceTexelSample {
        SurfaceTexelSample s{};
        if (isFissuredBark) {
            const float ridge = math2B::ridgedFbm2D(uv * math::vec2(8.0f, 4.0f), 4u, botSeed, 2.0f, 0.55f, 4);
            s.linearAlbedo = glm::mix(secondaryLinear, primaryLinear, ridge);
            s.height = 0.011f * ridge;
            s.roughness = 0.90f - 0.14f * ridge;
            s.metallic = 0.0f;
            s.ao = 0.62f + 0.38f * ridge;
        } else {
            // Delicate botanical petal / bamboo leaf parallel & pinnate venation:
            const float midrib = std::exp(-std::abs(uv.x - 0.5f) * 26.0f);
            const float lateralPhase = (uv.y * 14.0f - std::abs(uv.x - 0.5f) * 9.0f);
            const float veins = 0.5f + 0.5f * std::cos(lateralPhase * 6.2831853f);
            const float veinMask = std::clamp(0.55f * midrib + 0.45f * std::pow(veins, 4.0f), 0.0f, 1.0f);

            s.linearAlbedo = glm::mix(primaryLinear, secondaryLinear, uv.y * 0.65f + veinMask * 0.25f);
            s.height = 0.0020f * veinMask;
            s.roughness = 0.36f + 0.16f * (1.0f - veinMask);
            s.metallic = 0.0f;
            s.ao = 0.92f + 0.08f * veinMask;
            s.emissiveMask = std::clamp(veinEmissiveTipBoost * (0.35f * veinMask + 0.65f * uv.y * uv.y),
                                        0.0f, 1.0f);
        }
        return s;
    };
}

} // namespace mgfx::procedural2B::surfaces
