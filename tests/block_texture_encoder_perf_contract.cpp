#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>

#include "mgfx/core/TaskGraph.h"
#include "mgfx/procedural2B/surfaces/PatternTextureBaker.h"
#include "mgfx/scene/BlockTextureEncoder.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void require(bool condition, const char* label) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::cerr << "[FAIL] " << label << '\n';
    }
}

std::uint8_t referenceLinearToSrgbUnorm8(float lin) noexcept {
    const float c = std::clamp(lin, 0.0f, 1.0f);
    const float srgb = (c <= 0.0031308f)
        ? (12.92f * c)
        : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
    return static_cast<std::uint8_t>(std::lround(std::clamp(srgb, 0.0f, 1.0f) * 255.0f));
}

float srgbToLinearExact(float s) noexcept {
    if (s <= 0.04045f) return s / 12.92f;
    return std::pow((s + 0.055f) / 1.055f, 2.4f);
}

void testBlockTextureEncoderDeterminismAndQuality() {
    mgfx::core::TaskGraph taskGraph(4u);

    constexpr std::uint32_t W = 128u;
    constexpr std::uint32_t H = 128u;
    const std::size_t encodedBytes = mgfx::scene::mipBytes4x4Block16(W, H);

    // 1. Flat RGB/RGBA block + void-extent exactness:
    {
        std::vector<std::uint8_t> flatRgba(static_cast<std::size_t>(W) * H * 4u);
        for (std::size_t i = 0; i < static_cast<std::size_t>(W) * H; ++i) {
            flatRgba[i * 4u + 0u] = 120u;
            flatRgba[i * 4u + 1u] = 180u;
            flatRgba[i * 4u + 2u] = 210u;
            flatRgba[i * 4u + 3u] = 255u;
        }
        std::vector<std::uint8_t> stRgb(encodedBytes), mtRgb(encodedBytes);
        mgfx::scene::encodeAstc4x4RgbMip(flatRgba.data(), W, H, stRgb.data(), nullptr);
        mgfx::scene::encodeAstc4x4RgbMip(flatRgba.data(), W, H, mtRgb.data(), &taskGraph);
        require(stRgb == mtRgb, "ASTC 4x4 RGB flat block single-thread == multi-thread");

        std::uint8_t dec[16 * 4]{};
        mgfx::scene::decodeAstc4x4BlockUnorm8(stRgb.data(), true, dec);
        bool exactFlat = true;
        for (std::uint32_t i = 0; i < 16u; ++i) {
            if (dec[i * 4u + 0u] != 120u || dec[i * 4u + 1u] != 180u ||
                dec[i * 4u + 2u] != 210u || dec[i * 4u + 3u] != 255u) {
                exactFlat = false;
                break;
            }
        }
        require(exactFlat, "ASTC 4x4 flat void-extent block round-trips losslessly");
    }

    // 2. Gradient + translucent RGBA block determinism & quality (ASTC RGB, ASTC RGBA, BC7):
    {
        std::vector<std::uint8_t> gradRgba(static_cast<std::size_t>(W) * H * 4u);
        for (std::uint32_t y = 0; y < H; ++y) {
            for (std::uint32_t x = 0; x < W; ++x) {
                const std::size_t idx = (static_cast<std::size_t>(y) * W + x) * 4u;
                gradRgba[idx + 0u] = static_cast<std::uint8_t>((x * 255u) / (W - 1u));
                gradRgba[idx + 1u] = static_cast<std::uint8_t>((y * 255u) / (H - 1u));
                gradRgba[idx + 2u] = static_cast<std::uint8_t>(((x + y) * 127u) / (W - 1u));
                gradRgba[idx + 3u] = static_cast<std::uint8_t>(96u + ((x * 159u) / (W - 1u)));
            }
        }

        std::vector<std::uint8_t> stAstcRgb(encodedBytes), mtAstcRgb(encodedBytes);
        mgfx::scene::encodeAstc4x4RgbMip(gradRgba.data(), W, H, stAstcRgb.data(), nullptr);
        mgfx::scene::encodeAstc4x4RgbMip(gradRgba.data(), W, H, mtAstcRgb.data(), &taskGraph);
        require(stAstcRgb == mtAstcRgb, "ASTC 4x4 RGB gradient single-thread == multi-thread");

        std::vector<std::uint8_t> stAstcRgba(encodedBytes), mtAstcRgba(encodedBytes);
        mgfx::scene::encodeAstc4x4RgbaMip(gradRgba.data(), W, H, stAstcRgba.data(), nullptr);
        mgfx::scene::encodeAstc4x4RgbaMip(gradRgba.data(), W, H, mtAstcRgba.data(), &taskGraph);
        require(stAstcRgba == mtAstcRgba, "ASTC 4x4 RGBA gradient single-thread == multi-thread");

        std::vector<std::uint8_t> stBc7(encodedBytes), mtBc7(encodedBytes);
        mgfx::scene::encodeBc7RgbaMip(gradRgba.data(), W, H, stBc7.data(), nullptr);
        mgfx::scene::encodeBc7RgbaMip(gradRgba.data(), W, H, mtBc7.data(), &taskGraph);
        require(stBc7 == mtBc7, "BC7 RGBA gradient single-thread == multi-thread");

        // Verify decoded error on center block:
        const std::uint32_t bx = 16u;
        const std::uint32_t by = 16u;
        const std::size_t blkOff = (static_cast<std::size_t>(by) * (W / 4u) + bx) * 16u;
        std::uint8_t decAstc[16 * 4]{};
        std::uint8_t decBc7[16 * 4]{};
        mgfx::scene::decodeAstc4x4BlockUnorm8(stAstcRgba.data() + blkOff, false, decAstc);
        mgfx::scene::decodeBc7Mode6BlockUnorm8(stBc7.data() + blkOff, decBc7);
        double astcMse = 0.0;
        double bc7Mse = 0.0;
        for (std::uint32_t ly = 0; ly < 4u; ++ly) {
            for (std::uint32_t lx = 0; lx < 4u; ++lx) {
                const std::size_t srcIdx = (static_cast<std::size_t>(by * 4u + ly) * W + (bx * 4u + lx)) * 4u;
                const std::size_t decIdx = (static_cast<std::size_t>(ly) * 4u + lx) * 4u;
                for (std::size_t c = 0; c < 4u; ++c) {
                    const double da = static_cast<double>(gradRgba[srcIdx + c]) - decAstc[decIdx + c];
                    const double db = static_cast<double>(gradRgba[srcIdx + c]) - decBc7[decIdx + c];
                    astcMse += da * da;
                    bc7Mse += db * db;
                }
            }
        }
        require((astcMse / 64.0) < 4.0, "ASTC 4x4 RGBA gradient MSE within tolerance");
        require((bc7Mse / 64.0) < 2.0, "BC7 RGBA gradient MSE within tolerance");
    }

    // 3. Flat, gradient, and high-frequency normal blocks (EAC R11G11 + BC5):
    {
        std::vector<mgfx::math::vec3> normals(static_cast<std::size_t>(W) * H);
        for (std::uint32_t y = 0; y < H; ++y) {
            for (std::uint32_t x = 0; x < W; ++x) {
                const std::size_t idx = static_cast<std::size_t>(y) * W + x;
                if (y < 32u) {
                    // Flat panel region:
                    normals[idx] = {0.25f, -0.35f, 0.90f};
                } else if (y < 64u) {
                    // Smooth gradient region:
                    const float nx = -0.5f + static_cast<float>(x) / static_cast<float>(W - 1u);
                    const float ny = -0.3f + static_cast<float>(y - 32u) * 0.02f;
                    normals[idx] = {nx, ny, 1.0f};
                } else {
                    // High-frequency tangent normal ripple:
                    const float u = static_cast<float>(x) / static_cast<float>(W);
                    const float v = static_cast<float>(y) / static_cast<float>(H);
                    normals[idx] = {
                        0.65f * std::sin(u * 37.0f * 6.2831853f),
                        0.65f * std::cos(v * 41.0f * 6.2831853f),
                        1.0f};
                }
            }
        }

        std::vector<std::uint8_t> stEac(encodedBytes), mtEac(encodedBytes);
        mgfx::scene::encodeEacR11G11NormalMip(normals.data(), W, H, stEac.data(), nullptr);
        mgfx::scene::encodeEacR11G11NormalMip(normals.data(), W, H, mtEac.data(), &taskGraph);
        require(stEac == mtEac, "EAC R11G11 mixed flat/gradient/high-freq single-thread == multi-thread");

        std::vector<std::uint8_t> stBc5(encodedBytes), mtBc5(encodedBytes);
        mgfx::scene::encodeBc5NormalMip(normals.data(), W, H, stBc5.data(), nullptr);
        mgfx::scene::encodeBc5NormalMip(normals.data(), W, H, mtBc5.data(), &taskGraph);
        require(stBc5 == mtBc5, "BC5 mixed flat/gradient/high-freq single-thread == multi-thread");

        // Verify flat EAC block accuracy:
        std::array<float, 2> decFlat[16]{};
        mgfx::scene::decodeEacR11G11BlockFloat(stEac.data(), decFlat);
        const mgfx::math::vec3 nFlat = glm::normalize(normals[0]);
        const float expX = nFlat.x * 0.5f + 0.5f;
        const float expY = nFlat.y * 0.5f + 0.5f;
        double flatMaxErr = 0.0;
        for (std::uint32_t i = 0; i < 16u; ++i) {
            flatMaxErr = std::max(flatMaxErr, static_cast<double>(std::abs(decFlat[i][0] - expX)));
            flatMaxErr = std::max(flatMaxErr, static_cast<double>(std::abs(decFlat[i][1] - expY)));
        }
        require(flatMaxErr <= (1.0 / 2047.0 + 1.0e-5), "EAC R11G11 flat normal block within 11-bit ULP");

        // Verify high-frequency EAC block MSE:
        const std::size_t hfBlockOff = (static_cast<std::size_t>(20u) * (W / 4u) + 5u) * 16u;
        std::array<float, 2> decHf[16]{};
        mgfx::scene::decodeEacR11G11BlockFloat(stEac.data() + hfBlockOff, decHf);
        double hfMse = 0.0;
        for (std::uint32_t ly = 0; ly < 4u; ++ly) {
            for (std::uint32_t lx = 0; lx < 4u; ++lx) {
                const mgfx::math::vec3 n = glm::normalize(
                    normals[static_cast<std::size_t>(20u * 4u + ly) * W + (5u * 4u + lx)]);
                const double dx = (n.x * 0.5f + 0.5f) - decHf[ly * 4u + lx][0];
                const double dy = (n.y * 0.5f + 0.5f) - decHf[ly * 4u + lx][1];
                hfMse += dx * dx + dy * dy;
            }
        }
        require((hfMse / 32.0) < 2.0e-3, "EAC R11G11 high-frequency normal block MSE within tolerance");
    }
}

void testLinearToSrgbBoundaryEquivalence() {
    using namespace mgfx::procedural2B::surfaces;
    mgfx::core::TaskGraph taskGraph(4u);

    constexpr std::uint32_t W = 256u;
    constexpr std::uint32_t H = 256u;
    const std::size_t N = static_cast<std::size_t>(W) * H;
    std::vector<float> testInputs(N, 0.0f);

    // Populate dense coverage across [0, 1], linear-piecewise knee (0.0031308f),
    // and exact sRGB quantization thresholds (k + 0.5) / 255:
    std::size_t cursor = 0u;
    for (float edge : {0.0f, 1.0e-7f, 0.0031307f, 0.0031308f, 0.0031309f, 1.0f - 1.0e-6f, 1.0f}) {
        testInputs[cursor++] = edge;
    }
    for (std::uint32_t k = 0; k < 255u && cursor + 3u <= N; ++k) {
        const float mid = srgbToLinearExact((static_cast<float>(k) + 0.5f) / 255.0f);
        testInputs[cursor++] = std::max(0.0f, mid - 1.0e-6f);
        testInputs[cursor++] = mid;
        testInputs[cursor++] = std::min(1.0f, mid + 1.0e-6f);
    }
    for (std::size_t i = cursor; i < N; ++i) {
        testInputs[i] = static_cast<float>(i - cursor) / static_cast<float>(N - cursor - 1u);
    }

    auto rampEval = [&](const mgfx::math::vec2& uv) -> SurfaceTexelSample {
        const auto x = static_cast<std::uint32_t>(std::clamp(uv.x * static_cast<float>(W), 0.0f, static_cast<float>(W - 1u)));
        const auto y = static_cast<std::uint32_t>(std::clamp(uv.y * static_cast<float>(H), 0.0f, static_cast<float>(H - 1u)));
        const std::size_t idx = static_cast<std::size_t>(y) * W + x;
        const float v = testInputs[idx];
        SurfaceTexelSample s{};
        s.linearAlbedo = {v, v, v};
        return s;
    };

    TextureBakeParams p{};
    p.width = W;
    p.height = H;
    p.bakeNormalAndOrm = false;
    p.compression = TextureBakeCompression::UncompressedRgba8;

    const auto st = bakeProceduralTextureSet(rampEval, p, nullptr);
    const auto mt = bakeProceduralTextureSet(rampEval, p, &taskGraph);
    require(st.baseColor != nullptr && mt.baseColor != nullptr,
            "linearToSrgbUnorm8 test bake produced baseColor");
    require(st.baseColor->contentSha256() == mt.baseColor->contentSha256(),
            "linearToSrgbUnorm8 bake single-thread == multi-thread");

    const auto bytes = st.baseColor->bytes();
    bool allMatch = true;
    std::size_t mismatchCount = 0u;
    for (std::size_t i = 0; i < N; ++i) {
        const std::uint8_t actual = bytes[i * 4u + 0u];
        const std::uint8_t expected = referenceLinearToSrgbUnorm8(testInputs[i]);
        if (actual != expected) {
            allMatch = false;
            ++mismatchCount;
        }
    }
    if (!allMatch) {
        std::cerr << "linearToSrgbUnorm8 mismatches: " << mismatchCount << "\n";
    }
    require(allMatch, "linearToSrgbUnorm8 matches reference formula across all [0, 1] boundaries");
}

void test512x512PatternTextureBakerCompile() {
    using namespace mgfx::procedural2B::surfaces;
    mgfx::core::TaskGraph taskGraph(4u);

    auto complexEval = [](const mgfx::math::vec2& uv) -> SurfaceTexelSample {
        const float waveA = std::sin(uv.x * 12.0f * 6.2831853f) *
                            std::cos(uv.y * 12.0f * 6.2831853f);
        const float waveB = std::sin((uv.x + uv.y) * 24.0f * 6.2831853f);
        SurfaceTexelSample s{};
        s.linearAlbedo = {
            0.25f + 0.55f * (0.5f + 0.5f * waveA),
            0.18f + 0.48f * uv.y,
            0.22f + 0.42f * (0.5f + 0.5f * waveB),
        };
        s.emissiveMask = (waveA > 0.65f) ? 0.75f : 0.0f;
        s.height = 0.015f * waveA + 0.005f * waveB;
        s.roughness = std::clamp(0.18f + 0.30f * (0.5f + 0.5f * waveB), 0.04f, 1.0f);
        s.metallic = (uv.x > 0.5f) ? 0.6f : 0.1f;
        s.ao = 0.85f + 0.15f * (0.5f + 0.5f * waveA);
        return s;
    };

    TextureBakeParams params{};
    params.width = 512u;
    params.height = 512u;
    params.normalHeightScale = 2.5f;
    params.toksvigStrength = 0.65f;
    params.compression = TextureBakeCompression::MobileAstc4x4Eac;
    params.dimensionPolicy = TextureDimensionPolicy::RequirePowerOfTwo;

    const auto st = bakeProceduralTextureSet(complexEval, params, nullptr);
    const auto mt = bakeProceduralTextureSet(complexEval, params, &taskGraph);

    require(st.baseColor != nullptr && st.normal != nullptr && st.metallicRoughnessAo != nullptr,
            "512x512 PatternTextureBaker produced all 3 MobileAstc4x4Eac payloads");
    require(st.baseColor->format() == mgfx::scene::TexturePayloadFormat::Astc4x4Srgb &&
            st.normal->format() == mgfx::scene::TexturePayloadFormat::EacR11G11Unorm &&
            st.metallicRoughnessAo->format() == mgfx::scene::TexturePayloadFormat::Astc4x4Unorm,
            "512x512 PatternTextureBaker ASTC/EAC formats match");
    require(st.baseColor->mipLevels() == 10u &&
            st.normal->mipLevels() == 10u &&
            st.metallicRoughnessAo->mipLevels() == 10u,
            "512x512 PatternTextureBaker complete 10-level mip chain");
    require(st.baseColor->mips().front().size == 128u * 128u * 16u &&
            st.normal->mips().front().size == 128u * 128u * 16u &&
            st.metallicRoughnessAo->mips().front().size == 128u * 128u * 16u,
            "512x512 PatternTextureBaker mip-0 byte size is 262144");
    require(st.baseColor->contentSha256().size() == 64u &&
            st.normal->contentSha256().size() == 64u &&
            st.metallicRoughnessAo->contentSha256().size() == 64u,
            "512x512 PatternTextureBaker contentSha256 strings are valid");
    require(st.baseColor->contentSha256() == mt.baseColor->contentSha256() &&
            st.normal->contentSha256() == mt.normal->contentSha256() &&
            st.metallicRoughnessAo->contentSha256() == mt.metallicRoughnessAo->contentSha256(),
            "512x512 PatternTextureBaker single-thread == multi-thread SHA-256");
    require(std::ranges::equal(st.baseColor->bytes(), mt.baseColor->bytes()) &&
            std::ranges::equal(st.normal->bytes(), mt.normal->bytes()) &&
            std::ranges::equal(st.metallicRoughnessAo->bytes(), mt.metallicRoughnessAo->bytes()),
            "512x512 PatternTextureBaker single-thread == multi-thread exact payload bytes");
}

} // namespace

int main() {
    testBlockTextureEncoderDeterminismAndQuality();
    testLinearToSrgbBoundaryEquivalence();
    test512x512PatternTextureBakerCompile();
    std::cout << "block_texture_encoder_perf_contract: " << g_checks << " checks, "
              << g_failures << " failures\n";
    return g_failures == 0 ? 0 : 1;
}
