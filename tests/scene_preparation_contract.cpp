#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include "assets/ScenePreparation.h"
#include "mgfx/scene/EmbeddedImageStore.h"
#include "mgfx/scene/TexturePayload.h"

namespace {
using namespace mgfx::scene;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::string embeddedImage() {
    // Two by two raw RGBA, usable both as colour and as a tangent normal.
    std::uint8_t bytes[24]{};
    const std::uint32_t edge = 2;
    std::memcpy(bytes, &edge, 4);
    std::memcpy(bytes + 4, &edge, 4);
    for (int i = 8; i < 24; i += 4) {
        bytes[i] = bytes[i + 1] = 128;
        bytes[i + 2] = bytes[i + 3] = 255;
    }
    return EmbeddedImageStore::instance().store("image/x-mgfx-raw-rgba", bytes, sizeof(bytes));
}

void checkSharedSourceLifetime() {
    const auto baseline = EmbeddedImageStore::instance().entryCount();
    const auto uri = embeddedImage();
    Scene source;
    TextureSource colour;
    colour.uri = uri;
    colour.sRGB = true;
    source.textures.push_back(colour);
    TextureSource normal = colour;
    normal.sRGB = false;
    normal.role = TextureSource::Role::Normal;
    source.textures.push_back(normal);
    auto prepared = mdojo::prepareSceneForAdoption(std::move(source));
    static_assert(std::is_const_v<std::remove_reference_t<decltype(*prepared)>>);
    for (const auto& texture : prepared->textures) {
        require(texture.preparedPayload->sourceDecodeSucceeded(),
                "shared embedded source released before all texture readers completed");
        require(texture.preparedPayload->mipLevels() == 2, "complete semantic mips missing");
        require(validateTexturePayload(*texture.preparedPayload).ok, "invalid prepared payload");
        require(texture.uri == uri, "preparation changed source provenance");
    }
    require(prepared->textures[0].preparedPayload->format() == TexturePayloadFormat::Rgba8Srgb,
            "colour transfer function lost");
    require(prepared->textures[1].preparedPayload->format() == TexturePayloadFormat::Rgba8Unorm,
            "normal data treated as colour");
    require(EmbeddedImageStore::instance().entryCount() == baseline, "encoded inputs leaked");
    require(!EmbeddedImageStore::instance().retrieve(uri, nullptr, nullptr),
            "sealed scene still borrows an embedded image");
}

void checkCookedIdentityAndFallback() {
    // Exact native blocks/mips must survive preparation, even when the URI
    // cannot be reopened. Native capability admission remains in the caller.
    auto native = std::make_shared<TexturePayload>(TexturePayload::fromPreparedMipData(
        TexturePayloadFormat::Bc7Unorm, TextureSource::Role::Normal, 1, 1,
        std::vector<std::uint8_t>(16, 0), {{0, 1, 1, 0, 16}}));
    Scene source;
    TextureSource texture;
    texture.uri = "unavailable-cooked-provenance";
    texture.preparedPayload = native;
    source.textures.push_back(texture);
    TextureSource missing;
    missing.uri = "";
    missing.role = TextureSource::Role::Normal;
    source.textures.push_back(missing);
    const auto prepared = mdojo::prepareSceneForAdoption(std::move(source));
    require(prepared->textures[0].preparedPayload == native, "cooked payload copied or regenerated");
    const auto& fallback = *prepared->textures[1].preparedPayload;
    require(!fallback.sourceDecodeSucceeded(), "missing input presented as successful decode");
    require(validateTexturePayload(fallback).ok && fallback.width() == 1,
            "missing input did not retain valid fallback");
    require(fallback.bytes()[2] == 255 && fallback.bytes()[0] == 128,
            "missing normal input did not retain neutral normal pixels");
}

void checkRejectedCandidateReleasesEverySource() {
    const auto baseline = EmbeddedImageStore::instance().entryCount();
    const auto first = embeddedImage();
    const auto last = embeddedImage();
    Scene source;
    TextureSource decoded;
    decoded.uri = first;
    source.textures.push_back(decoded);

    // A moved-from payload is a real invalid value, not a fake codec stream.
    // Place it between two URI inputs to cover partial preparation and inputs
    // that have not yet been decoded when admission throws.
    auto malformed = std::make_shared<TexturePayload>(TexturePayload::fromPreparedMipData(
        TexturePayloadFormat::Rgba8Unorm, TextureSource::Role::Color, 1, 1,
        std::vector<std::uint8_t>(4, 255), {{0, 1, 1, 0, 4}}));
    auto valid = std::move(*malformed);
    TextureSource bad;
    bad.preparedPayload = malformed;
    source.textures.push_back(bad);
    decoded.uri = last;
    source.textures.push_back(decoded);
    bool rejected = false;
    try {
        (void)mdojo::prepareSceneForAdoption(std::move(source));
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    require(rejected, "malformed prepared payload reached adoption");
    require(validateTexturePayload(valid).ok, "rejection damaged independent payload");
    require(EmbeddedImageStore::instance().entryCount() == baseline,
            "failed preparation retained partial or unread encoded inputs");
}

void checkDiscardedSceneCleanup() {
    const auto baseline = EmbeddedImageStore::instance().entryCount();
    Scene discarded;
    TextureSource texture;
    texture.uri = embeddedImage();
    discarded.textures.push_back(texture);
    {
        mdojo::EmbeddedSceneSourcesGuard guard(discarded);
        guard.release();
        guard.release();
    }
    require(EmbeddedImageStore::instance().entryCount() == baseline,
            "discarded scene cleanup leaked or was not idempotent");
    require(mdojo::prepareSceneForAdoption(Scene{})->textures.empty(),
            "textureless generated scene gained texture work");
}

void checkMalformedEmbeddedIdsPreserveOtherSources() {
    auto& store = EmbeddedImageStore::instance();
    const auto uri = embeddedImage();
    Scene retained;
    retained.textures.emplace_back().uri = uri;
    mdojo::EmbeddedSceneSourcesGuard retainedSources(retained);
    const auto baselineEntries = store.entryCount();
    const auto baselineBytes = store.totalBytes();
    // Adding 2^64 to this valid ID formerly aliases its entry.
    // The decimal spelling below is 2^64 plus the retained ID, formed without
    // any overflowing native arithmetic or assumptions about prior test IDs.
    std::string wrappedDigits = "18446744073709551616";
    auto id = std::stoull(uri.substr(std::strlen("embedded://")));
    for (auto it = wrappedDigits.rbegin(); it != wrappedDigits.rend() && id != 0; ++it) {
        const auto sum = static_cast<unsigned>(*it - '0') + id % 10;
        *it = static_cast<char>('0' + sum % 10);
        id = id / 10 + sum / 10;
    }
    for (const auto& malformed : {"embedded://" + wrappedDigits,
                                  std::string("embedded://18446744073709551615"),
                                  std::string("embedded://-1"), std::string("embedded://12x")}) {
        require(!store.retrieve(malformed, nullptr, nullptr), "malformed ID retrieved unrelated bytes");
        Scene rejected;
        rejected.textures.emplace_back().uri = malformed;
        { mdojo::EmbeddedSceneSourcesGuard rejectedSources(rejected); }
        require(store.entryCount() == baselineEntries && store.totalBytes() == baselineBytes &&
                store.retrieve(uri, nullptr, nullptr), "malformed ID cleanup released another asset");
    }
}
} // namespace

int main() {
    try {
        checkSharedSourceLifetime();
        checkCookedIdentityAndFallback();
        checkRejectedCandidateReleasesEverySource();
        checkDiscardedSceneCleanup();
        checkMalformedEmbeddedIdsPreserveOtherSources();
        std::puts("scene preparation contract ok");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
