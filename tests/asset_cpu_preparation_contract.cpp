#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <stdexcept>
#include <utility>

#include "assets/DojoAssetPreparation.h"
#include "mgfx/scene/EmbeddedImageStore.h"
#include "mgfx/scene/TexturePayload.h"

namespace {
enum class AllocationFault { None, Exhausted, Operational, UnclassifiedArgument };
AllocationFault nextAllocationFault = AllocationFault::None;
int failures = 0;
}

// Inject only the final CPU owner allocation, after fixture construction.
// No production fault hook or allocator policy is introduced.
void* operator new(std::size_t size) {
    const auto fault = std::exchange(nextAllocationFault, AllocationFault::None);
    if (fault == AllocationFault::Exhausted) throw std::bad_alloc();
    if (fault == AllocationFault::Operational) throw std::runtime_error("operational probe");
    if (fault == AllocationFault::UnclassifiedArgument) {
        throw std::invalid_argument("unclassified argument probe");
    }
    if (void* pointer = std::malloc(size == 0 ? 1 : size)) return pointer;
    throw std::bad_alloc();
}
void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }

namespace {
using namespace mgfx::scene;

void require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

std::string embeddedPixel() {
    std::uint8_t bytes[12]{};
    const std::uint32_t edge = 1;
    std::memcpy(bytes, &edge, sizeof(edge));
    std::memcpy(bytes + 4, &edge, sizeof(edge));
    bytes[8] = 17;
    bytes[9] = 34;
    bytes[10] = 51;
    bytes[11] = 255;
    return EmbeddedImageStore::instance().store("image/x-mgfx-raw-rgba", bytes, sizeof(bytes));
}

std::shared_ptr<TexturePayload> pixelPayload() {
    return std::make_shared<TexturePayload>(TexturePayload::fromPreparedMipData(
        TexturePayloadFormat::Rgba8Unorm, TextureSource::Role::Color, 1, 1,
        std::vector<std::uint8_t>{17, 34, 51, 255}, {{0, 1, 1, 0, 4}}));
}

mdojo::PreparedDojoAsset sourceEvidence() {
    mdojo::PreparedDojoAsset candidate;
    candidate.readiness = mdojo::AssetReadiness::Renderable;
    candidate.summary.sourcePath = "optional-room.glb";
    candidate.summary.hasBounds = true;
    candidate.summary.aabbMin = {-1, -2, -3};
    candidate.summary.aabbMax = {4, 5, 6};
    candidate.summary.objectCount = 1;
    candidate.summary.meshCount = 1;
    candidate.summary.triangleCount = 1;
    candidate.presentationSummary = candidate.summary;
    candidate.style.status = mdojo::style::SceneStyleStatus::Applied;
    candidate.style.styleId = "prepared-room";
    candidate.sourceAnchors.anchors.emplace_back().stableId = 41;
    candidate.sourceAnchors.selectionSha256 = "unpublished-selection";
    return candidate;
}

void checkRejectedContent() {
    auto& store = EmbeddedImageStore::instance();
    const auto originalEntries = store.entryCount();
    const auto originalBytes = store.totalBytes();
    const auto unrelatedUri = embeddedPixel();
    Scene unrelated;
    unrelated.textures.emplace_back().uri = unrelatedUri;
    {
        mdojo::EmbeddedSceneSourcesGuard unrelatedOwner(unrelated);
        const auto baselineEntries = store.entryCount();
        const auto baselineBytes = store.totalBytes();
        for (int iteration = 0; iteration < 3; ++iteration) {
            auto candidate = sourceEvidence();
            const auto evidence = candidate.summary;
            Scene scene;
            scene.textures.emplace_back().uri = embeddedPixel();
            // Invalid owned payload between decoded and not-yet-read sources.
            auto malformed = pixelPayload();
            auto independent = std::move(*malformed);
            scene.textures.emplace_back().preparedPayload = malformed;
            scene.textures.emplace_back().uri = embeddedPixel();
            bool escaped = false;
            try {
                mdojo::sealOptionalAssetScene(candidate, std::move(scene));
            } catch (const std::invalid_argument&) {
                escaped = true;
            }
            require(!escaped, "recognized content rejection escaped optional CPU preparation");
            require(!candidate.scene, "rejected CPU candidate remained eligible for native adoption");
            require(candidate.sourceAnchors.anchors.empty() &&
                    candidate.sourceAnchors.selectionSha256.empty(), "unpublished anchors survived rejection");
            require(!candidate.diagnostics.empty(), "CPU rejection lost its diagnostic");
            require(candidate.readiness == mdojo::AssetReadiness::Renderable &&
                    candidate.summary.sourcePath == evidence.sourcePath &&
                    candidate.summary.hasBounds == evidence.hasBounds &&
                    candidate.summary.aabbMin == evidence.aabbMin &&
                    candidate.summary.aabbMax == evidence.aabbMax &&
                    candidate.summary.objectCount == evidence.objectCount &&
                    candidate.summary.meshCount == evidence.meshCount &&
                    candidate.summary.triangleCount == evidence.triangleCount,
                    "presentation rejection changed originating source evidence");
            require(candidate.style.status == mdojo::style::SceneStyleStatus::Applied &&
                    candidate.style.styleId == "prepared-room", "CPU style evidence was rewritten");
            require(validateTexturePayload(independent).ok, "rejection damaged independent immutable bytes");
            const std::uint8_t* retained = nullptr;
            std::size_t retainedBytes = 0;
            require(store.entryCount() == baselineEntries && store.totalBytes() == baselineBytes &&
                    store.retrieve(unrelatedUri, &retained, &retainedBytes) &&
                    retainedBytes == 12 && retained[8] == 17,
                    "CPU rejection leaked inputs or released an unrelated source");
        }
    }
    require(store.entryCount() == originalEntries && store.totalBytes() == originalBytes,
            "fixture ownership did not restore store baseline");
}

void checkSuccessfulHandoffs() {
    const auto baselineEntries = EmbeddedImageStore::instance().entryCount();
    const auto baselineBytes = EmbeddedImageStore::instance().totalBytes();
    for (const auto styleStatus : {mdojo::style::SceneStyleStatus::Applied,
                                  mdojo::style::SceneStyleStatus::Rejected}) {
        auto candidate = sourceEvidence();
        candidate.style.status = styleStatus;
        if (styleStatus == mdojo::style::SceneStyleStatus::Rejected) {
            candidate.sourceAnchors = {};
        }
        const auto expectedAnchors = candidate.sourceAnchors.anchors.size();
        Scene scene;
        scene.textures.emplace_back().uri = embeddedPixel();
        auto immutable = pixelPayload();
        scene.textures.emplace_back().preparedPayload = immutable;
        mdojo::sealOptionalAssetScene(candidate, std::move(scene));
        require(candidate.scene && candidate.diagnostics.empty(), "valid CPU handoff was rejected");
        if (candidate.scene) {
            require(candidate.scene->textures[0].preparedPayload->sourceDecodeSucceeded(),
                    "successful CPU handoff lost imported bytes");
            require(candidate.scene->textures[1].preparedPayload == immutable,
                    "successful CPU handoff replaced immutable payload ownership");
        }
        require(candidate.style.status == styleStatus &&
                candidate.sourceAnchors.anchors.size() == expectedAnchors,
                "style rejection blocked source-preserving sealing or success lost anchors");
    }
    require(EmbeddedImageStore::instance().entryCount() == baselineEntries &&
            EmbeddedImageStore::instance().totalBytes() == baselineBytes, "successful handoff leaked inputs");
}

void checkOperationalFaultsPropagate() {
    auto& store = EmbeddedImageStore::instance();
    const auto baselineEntries = store.entryCount();
    const auto baselineBytes = store.totalBytes();
    for (const auto fault : {AllocationFault::Exhausted, AllocationFault::Operational,
                             AllocationFault::UnclassifiedArgument}) {
        auto candidate = sourceEvidence();
        Scene scene;
        auto& texture = scene.textures.emplace_back();
        texture.uri = embeddedPixel();
        texture.preparedPayload = pixelPayload();
        // Validation needs no allocation: the next allocation creates the
        // immutable Scene owner, not an artificial content-validation failure.
        nextAllocationFault = fault;
        bool propagated = false;
        try {
            mdojo::sealOptionalAssetScene(candidate, std::move(scene));
        } catch (const std::bad_alloc&) {
            propagated = fault == AllocationFault::Exhausted;
        } catch (const std::invalid_argument&) {
            propagated = fault == AllocationFault::UnclassifiedArgument;
        } catch (const std::runtime_error&) {
            propagated = fault == AllocationFault::Operational;
        }
        nextAllocationFault = AllocationFault::None;
        require(propagated && candidate.diagnostics.empty(), "operational fault was converted to content fallback");
        require(store.entryCount() == baselineEntries && store.totalBytes() == baselineBytes,
                "operational unwind leaked encoded inputs");
    }
}
} // namespace

int main() {
    checkRejectedContent();
    checkSuccessfulHandoffs();
    checkOperationalFaultsPropagate();
    if (failures) return 1;
    std::puts("asset CPU preparation contract ok");
}
