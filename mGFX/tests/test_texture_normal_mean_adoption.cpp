// Contract test for R01 semantic normal-mean texture cooking, all-use material
// classification, cache-key representation separation, and workspace accounting.
#include "mgfx/scene/TextureMipChain.h"
#include "mgfx/RenderQuality.h"
#include "mgfx/scene/TexturePayload.h"
#include "../src/scene/TexturePreparationWorkspace.h"
#include "../src/scene_adopt/MaterialClassifier.h"
#include "../src/scene_adopt/TextureAdoptionPlan.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <span>
#include <stdexcept>
#include <vector>

int main() try {
    using namespace mgfx;
    auto check = [](bool ok, const char* reason) {
        if (!ok) throw std::runtime_error(reason);
    };

    // 1. All-use material classification across base normal, clearcoat normal,
    //    conflicting color/scalar uses, sRGB, and disabled mips.
    scene::Scene s;
    s.textures.resize(6);
    // [0] Valid exclusive base normal
    s.textures[0].role = scene::TextureSource::Role::Normal;
    s.textures[0].sRGB = false;
    s.textures[0].mip = scene::TextureSource::MipFilter::Linear;
    // [1] Valid exclusive clearcoat normal (Nearest mip still has full chain)
    s.textures[1].role = scene::TextureSource::Role::Normal;
    s.textures[1].sRGB = false;
    s.textures[1].mip = scene::TextureSource::MipFilter::Nearest;
    // [2] Conflicting use: bound as both normal and baseColor
    s.textures[2].role = scene::TextureSource::Role::Normal;
    s.textures[2].sRGB = false;
    s.textures[2].mip = scene::TextureSource::MipFilter::Linear;
    // [3] Invalid sRGB normal
    s.textures[3].role = scene::TextureSource::Role::Normal;
    s.textures[3].sRGB = true;
    s.textures[3].mip = scene::TextureSource::MipFilter::Linear;
    // [4] Disabled mip normal
    s.textures[4].role = scene::TextureSource::Role::Normal;
    s.textures[4].sRGB = false;
    s.textures[4].mip = scene::TextureSource::MipFilter::Disabled;
    // [5] Unreferenced normal
    s.textures[5].role = scene::TextureSource::Role::Normal;
    s.textures[5].sRGB = false;
    s.textures[5].mip = scene::TextureSource::MipFilter::Linear;

    scene::MaterialDef matA;
    matA.normal = 0;
    matA.clearcoatNormalTex = 1;
    matA.baseColor = 2;
    s.materials.push_back(matA);

    scene::MaterialDef matB;
    matB.normal = 2; // Conflict with matA.baseColor!
    matB.clearcoatNormalTex = 3;
    s.materials.push_back(matB);

    scene::MaterialDef matC;
    matC.normal = 4;
    s.materials.push_back(matC);

    const auto reductions = scene_adopt::classifyTextureMipReductions(s);
    check(reductions.size() == 6, "unexpected reduction vector size");
    check(reductions[0] == scene_adopt::TextureMipReduction::NormalMean,
          "exclusive base normal should classify as NormalMean");
    check(reductions[1] == scene_adopt::TextureMipReduction::NormalMean,
          "exclusive clearcoat normal should classify as NormalMean");
    check(reductions[2] == scene_adopt::TextureMipReduction::None,
          "conflicting normal+color use must fail closed to None");
    check(reductions[3] == scene_adopt::TextureMipReduction::None,
          "sRGB normal must fail closed to None");
    check(reductions[4] == scene_adopt::TextureMipReduction::None,
          "disabled-mip normal must classify as None");
    check(reductions[5] == scene_adopt::TextureMipReduction::None,
          "unreferenced normal must classify as None");

    const auto defaultEncodings = scene_adopt::selectSceneNormalMipEncodings(s, false);
    check(defaultEncodings.size() == s.textures.size() &&
          defaultEncodings == scene_adopt::selectSceneNormalMipEncodings(
              std::span<const scene_adopt::TextureMipReduction>{reductions}, false),
          "opt-out scene and reduction snapshot encodings differ");
    for (auto enc : defaultEncodings) {
        check(enc == scene::TextureNormalEncoding::Direction,
              "opt-out policy must keep all textures at Direction");
    }
    const auto optInEncodings = scene_adopt::selectSceneNormalMipEncodings(s, true);
    check(optInEncodings.size() == s.textures.size() &&
          optInEncodings == scene_adopt::selectSceneNormalMipEncodings(
              std::span<const scene_adopt::TextureMipReduction>{reductions}, true),
          "opt-in scene and reduction snapshot encodings differ");
    check(optInEncodings[0] == scene::TextureNormalEncoding::Rgba8Mean &&
          optInEncodings[1] == scene::TextureNormalEncoding::Rgba8Mean &&
          optInEncodings[2] == scene::TextureNormalEncoding::Direction &&
          optInEncodings[3] == scene::TextureNormalEncoding::Direction &&
          optInEncodings[4] == scene::TextureNormalEncoding::Direction &&
          optInEncodings[5] == scene::TextureNormalEncoding::Direction,
          "opt-in policy encodings mismatch");

    // Exercise every reduction independently of scene classification, so a
    // shared selector error cannot make the overload comparison pass.
    using Reduction = scene_adopt::TextureMipReduction;
    using Encoding = scene::TextureNormalEncoding;
    constexpr std::array allReductions{
        Reduction::None, Reduction::Color, Reduction::NormalMean,
        Reduction::LinearScalars, Reduction::GreenRoughness};
    const std::vector<Encoding> expectedDisabled(5, Encoding::Direction);
    const std::vector<Encoding> expectedEnabled{
        Encoding::Direction, Encoding::Direction, Encoding::Rgba8Mean,
        Encoding::Direction, Encoding::Direction};
    check(scene_adopt::selectSceneNormalMipEncodings(
              std::span<const Reduction>{allReductions}, false) == expectedDisabled,
          "disabled snapshot policy must leave every reduction Direction");
    check(scene_adopt::selectSceneNormalMipEncodings(
              std::span<const Reduction>{allReductions}, true) == expectedEnabled,
          "snapshot normal encodings mismatch");

    const scene::Scene emptyScene;
    const auto emptyReductions = scene_adopt::classifyTextureMipReductions(emptyScene);
    for (const bool enabled : {false, true}) {
        const auto fromScene = scene_adopt::selectSceneNormalMipEncodings(emptyScene, enabled);
        const auto fromSnapshot = scene_adopt::selectSceneNormalMipEncodings(
            std::span<const Reduction>{emptyReductions}, enabled);
        check(fromScene.empty() && fromSnapshot.empty() && fromScene == fromSnapshot,
              "empty scene and reduction snapshot must select no encodings");
    }

    // 2. TexturePayload::fromDecodedRgba8 Direction vs Rgba8Mean mip cooking.
    scene::DecodedImage decoded;
    decoded.width = 2;
    decoded.height = 2;
    decoded.ok = true;
    decoded.pixels = scene::DecodedImage::pixels_type(new std::uint8_t[16]{
        // Two opposing strongly tilted tangent normals (+X/+Z and -X/+Z):
        242, 128, 185, 255,
         13, 128, 185, 255,
        242, 128, 185, 255,
         13, 128, 185, 255,
    }, {});

    const auto dirPayload = scene::TexturePayload::fromDecodedRgba8(
        decoded, s.textures[0], scene::TextureNormalEncoding::Direction);
    const auto meanPayload = scene::TexturePayload::fromDecodedRgba8(
        decoded, s.textures[0], scene::TextureNormalEncoding::Rgba8Mean);

    check(dirPayload.normalEncoding() == scene::TextureNormalEncoding::Direction,
          "dirPayload encoding mismatch");
    check(meanPayload.normalEncoding() == scene::TextureNormalEncoding::Rgba8Mean,
          "meanPayload encoding mismatch");
    check(dirPayload.mipLevels() == 2 && meanPayload.mipLevels() == 2,
          "2x2 normal payload must have 2 mip levels");
    const auto dirMip1Z = dirPayload.bytes()[dirPayload.mips()[1].offset + 2];
    const auto meanMip1Z = meanPayload.bytes()[meanPayload.mips()[1].offset + 2];
    check(dirMip1Z == 255u, "Direction mip1 must renormalize opposing X tilts to +Z (255)");
    check(meanMip1Z < 200u && meanMip1Z > 128u,
          "Rgba8Mean mip1 must retain shortened mean Z for variance/roughness AA");
    check(dirPayload.contentSha256() != meanPayload.contentSha256(),
          "cooked byte digest must differ between Direction and Rgba8Mean");

    // 3. Cache key includes representation semantics.
    scene::TextureSource cacheSrc = s.textures[0];
    cacheSrc.verifiedContentSha256 = std::string(meanPayload.contentSha256());
    const auto meanKey = scene_adopt::preparedTextureCacheKey(cacheSrc, meanPayload);
    // Construct a prepared Direction payload with identical bytes to verify the
    // cache key still distinguishes representation semantics.
    std::vector<std::uint8_t> sameBytes(meanPayload.bytes().begin(), meanPayload.bytes().end());
    std::vector<scene::TextureMipSlice> sameMips(meanPayload.mips().begin(), meanPayload.mips().end());
    const auto dirSameBytes = scene::TexturePayload::fromPreparedMipData(
        meanPayload.format(), meanPayload.role(), meanPayload.width(), meanPayload.height(),
        std::move(sameBytes), std::move(sameMips), scene::TextureNormalEncoding::Direction);
    const auto dirKey = scene_adopt::preparedTextureCacheKey(cacheSrc, dirSameBytes);
    check(!meanKey.empty() && !dirKey.empty() && meanKey != dirKey,
          "preparedTextureCacheKey must distinguish Direction and Rgba8Mean even on equal byte digests");

    // 4. Decode failure, disabled mips, and 1x1 stay Direction (never tag unreduced bytes as Mean).
    scene::DecodedImage failedDecode;
    failedDecode.width = 2;
    failedDecode.height = 2;
    failedDecode.ok = false;
    failedDecode.pixels = scene::DecodedImage::pixels_type(new std::uint8_t[16]{}, {});
    const auto failedPayload = scene::TexturePayload::fromDecodedRgba8(
        failedDecode, s.textures[0], scene::TextureNormalEncoding::Rgba8Mean);
    check(failedPayload.normalEncoding() == scene::TextureNormalEncoding::Direction,
          "failed decode fallback must remain Direction");

    const auto noMipPayload = scene::TexturePayload::fromDecodedRgba8(
        decoded, s.textures[4], scene::TextureNormalEncoding::Rgba8Mean);
    check(noMipPayload.normalEncoding() == scene::TextureNormalEncoding::Direction &&
          noMipPayload.mipLevels() == 1,
          "disabled-mip normal payload must remain Direction");

    scene::DecodedImage oneByOne;
    oneByOne.width = 1;
    oneByOne.height = 1;
    oneByOne.ok = true;
    oneByOne.pixels = scene::DecodedImage::pixels_type(new std::uint8_t[4]{128, 128, 255, 255}, {});
    const auto onePixelPayload = scene::TexturePayload::fromDecodedRgba8(
        oneByOne, s.textures[0], scene::TextureNormalEncoding::Rgba8Mean);
    check(onePixelPayload.normalEncoding() == scene::TextureNormalEncoding::Direction &&
          onePixelPayload.mipLevels() == 1,
          "1x1 normal payload has no reduced mips and must remain Direction");

    // 5. Reject invalid Mean requests on sRGB or non-Normal roles or 1-mip prepared data.
    bool rejectedSrgb = false;
    try {
        (void)scene::TexturePayload::fromDecodedRgba8(
            decoded, s.textures[3], scene::TextureNormalEncoding::Rgba8Mean);
    } catch (const std::invalid_argument&) {
        rejectedSrgb = true;
    }
    check(rejectedSrgb, "sRGB Normal source with Rgba8Mean was not rejected");

    bool rejectedPrepared1Mip = false;
    try {
        (void)scene::TexturePayload::fromPreparedMipData(
            scene::TexturePayloadFormat::Rgba8Unorm,
            scene::TextureSource::Role::Normal,
            1, 1,
            {128, 128, 255, 255},
            {{.level = 0, .width = 1, .height = 1, .offset = 0, .size = 4}},
            scene::TextureNormalEncoding::Rgba8Mean);
    } catch (const std::invalid_argument&) {
        rejectedPrepared1Mip = true;
    }
    check(rejectedPrepared1Mip, "1x1 prepared Rgba8Mean payload was not rejected");

    // 6. Workspace accounting includes normalMeanScratchBytes.
    const auto scratch = scene::normalMeanScratchBytes(4, 4);
    check(scratch == 2u * 2u * sizeof(float) * 3u, "unexpected 4x4 normalMeanScratchBytes");

    // 7. Target quality presets (questHigh / pcvr) and CLI parsing.
    const auto qQuest = RenderQuality::questHigh();
    check(qQuest.shadowMapSize == 2048u && qQuest.shadowCascadeCount == 2u,
          "questHigh shadow budget mismatch");
    check(!qQuest.shadowAtlasEnabled && !qQuest.envIBLEnabled && qQuest.atmosphereIBLEnabled,
          "questHigh IBL/atlas contract mismatch");
    check(qQuest.directForwardSamples == 4u && !qQuest.antialiasingTAA && !qQuest.antialiasingFXAA &&
          !qQuest.motionBlurEnabled && !qQuest.lensFlaresEnabled && !qQuest.contactShadowsEnabled,
          "questHigh direct MSAA / anti-bloat contract mismatch");

    const auto qPcvr = RenderQuality::pcvr();
    check(qPcvr.shadowMapSize == 4096u && qPcvr.shadowCascadeCount == 3u &&
          qPcvr.shadowFilterMode == ShadowFilterMode::PCF13,
          "pcvr shadow budget mismatch");
    check(qPcvr.shadowAtlasEnabled && qPcvr.envIBLEnabled && qPcvr.atmosphereIBLEnabled,
          "pcvr IBL/atlas contract mismatch");
    check(!qPcvr.antialiasingTAA && !qPcvr.antialiasingFXAA && !qPcvr.motionBlurEnabled && !qPcvr.lensFlaresEnabled,
          "pcvr anti-bloat contract mismatch");

    RenderQuality parsed{};
    const char* argvQuest[] = {"test", "--quality=quest-high"};
    check(parsed.parseFromArgv(2, argvQuest) && parsed.shadowCascadeCount == 2u && !parsed.envIBLEnabled,
          "--quality=quest-high CLI parse failed");
    const char* argvPcvr[] = {"test", "--quality=pcvr"};
    check(parsed.parseFromArgv(2, argvPcvr) && parsed.shadowMapSize == 4096u && parsed.envIBLEnabled,
          "--quality=pcvr CLI parse failed");

    std::cout << "semantic normal-mean texture adoption checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
