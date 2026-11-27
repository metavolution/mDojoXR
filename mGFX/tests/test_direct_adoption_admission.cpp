// Actual Engine::adopt with real encoded-source ownership and controlled later sinks.
#include "mgfx/scene/EmbeddedImageStore.h"
#include "mgfx/scene/EmbeddedSceneSourcesGuard.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace mgfx {
struct Observations {
    std::vector<std::string> calls;
    std::uint64_t polledSerial = 0;
    unsigned candidates = 0;
    unsigned waits = 0;
};
Observations* observed = nullptr;
namespace vk {
struct FrameLoop {
    enum class SubmissionCompletionPoll { Complete, Pending, DeviceLost, InvalidSerial, Unavailable };
    bool active = false;
    SubmissionCompletionPoll result = SubmissionCompletionPoll::Complete;
    std::uint64_t serial = 78231;
    bool frameActive() const { observed->calls.push_back("active"); return active; }
    std::uint64_t lastSubmittedSerial() const { observed->calls.push_back("serial"); return serial; }
    SubmissionCompletionPoll pollSubmissionCompletion(std::uint64_t value) const {
        observed->calls.push_back("poll"); observed->polledSerial = value; return result;
    }
};
}
namespace scene {
enum class TextureNormalEncoding { Dummy };
struct SceneHandle {
    decltype(Scene::lights) lights;
    decltype(Scene::atmosphere) atmosphere;
    bool atmosphereAuthored = false;
};
struct Report { bool hasErrors() const { return true; } };
Report validateScene(const Scene&) { observed->calls.push_back("validate"); return {}; }
#include "embedded_release.inc"
}
namespace scene_adopt {
void candidate() { ++observed->candidates; }
struct Limits { std::size_t bytes; unsigned dimension; };
struct Admission { int textureInputs = 0; };
Admission admitScenePayload(const scene::Scene&, bool, std::size_t, Limits) { candidate(); return {}; }
struct AdoptionJobWindow {
    AdoptionJobWindow(std::size_t, std::size_t, std::size_t) { candidate(); }
};
struct UploadQuiescenceGuard { UploadQuiescenceGuard(int&, int&) { candidate(); } };
struct TextureOptions { std::size_t bytes; unsigned dimension; bool normal; };
struct Textures {
    std::vector<scene::TextureNormalEncoding>* textureNormalEncodings = nullptr;
    int textureUploaded = 0;
    int textureCacheKeys = 0;
};
template<class C, class G, class U, class Cache>
Textures prepareAdmittedCandidateTextures(const scene::Scene&, C&, G&, U&, int,
        TextureOptions, Cache&, scene::SceneHandle&, AdoptionJobWindow&, int&&) {
    candidate(); return {};
}
template<class... T> void prepareCandidateMeshes(T&&...) { candidate(); }
template<class... T> void buildObjectsAndStaticBatches(T&&...) { candidate(); }
template<class... T> void quiesceAndDrainUploads(T&&...) { ++observed->waits; }
template<class... T> void finalizeAdoptedTextures(T&&...) { candidate(); }
template<class... T> int buildCrossQueueAcquires(T&&...) { candidate(); return 0; }
template<class... T> void publishAdoptedMaterials(T&&...) { candidate(); }
template<class... T> void commitSkinningAndTransferAcquires(T&&...) { candidate(); }
}
struct Device {
    struct Properties { struct Limits { unsigned maxImageDimension2D = 1; } limits; };
    Properties properties() const { scene_adopt::candidate(); return {}; }
};
struct Context { Device device() const { return {}; } };
struct Engine {
    struct Config {
        unsigned maxTextureDimension = 1;
        struct Quality { bool refractionEnabled = false; int tier = 0; } quality;
        std::size_t maxSceneAdoptionPayloadBytes = 0, maxDecodedTextureBytes = 0;
        std::size_t maxAdoptionJobs = 0, maxConcurrentDecodedTextureBytes = 0;
        std::size_t maxTexturePreparationWorkspaceBytes = 0;
        bool adoptNormalMeanMips = false;
        unsigned maxCullingDrawsPerFrame = 0;
    } m_cfg;
    vk::FrameLoop* m_loop = nullptr;
    Context* m_ctx = nullptr;
    int* m_taskGraph = nullptr;
    int* m_asyncUploader = nullptr;
    int m_sceneTextureCache = 0, m_transferAcquires = 0;
    std::unique_ptr<int> m_jointArena;
    int materials() { scene_adopt::candidate(); return 0; }
    scene::SceneHandle adopt(const scene::Scene&);
};
#include "engine_adopt.inc"
}

namespace {
using namespace mgfx;
unsigned checks = 0;
void check(bool condition, const char* message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
enum class Exception { None, Logic, Invalid, Runtime, Other };
void trial(bool active, vk::FrameLoop::SubmissionCompletionPoll completion,
           const std::string& sentinel, std::size_t entries, std::size_t bytes) {
    auto& store = scene::EmbeddedImageStore::instance();
    constexpr std::array<std::uint8_t, 4> payload{1, 2, 3, 4};
    const auto uri = store.store("image/test", payload.data(), payload.size());
    scene::Scene input;
    scene::TextureSource texture; texture.uri = uri;
    input.textures.push_back(texture); input.textures.push_back(texture);
    check(store.entryCount() == entries + 1 && store.totalBytes() == bytes + payload.size(),
          "candidate setup failed");
    Observations facts;
    observed = &facts;
    vk::FrameLoop loop; loop.active = active; loop.result = completion;
    Engine engine; engine.m_loop = &loop;
    Exception caught = Exception::None;
    try { (void)engine.adopt(input); }
    catch (const std::invalid_argument&) { caught = Exception::Invalid; }
    catch (const std::logic_error&) { caught = Exception::Logic; }
    catch (const std::runtime_error&) { caught = Exception::Runtime; }
    catch (...) { caught = Exception::Other; }
    // Check cleanup before assertions about behavior and before scene teardown.
    check(!store.acquire(uri) && store.entryCount() == entries && store.totalBytes() == bytes,
          active ? "active refusal leaked candidate sources" : "health refusal leaked candidate sources");
    check(bool(store.acquire(sentinel)), "refusal released unrelated sentinel");
    const bool healthy = completion == vk::FrameLoop::SubmissionCompletionPoll::Complete ||
                         completion == vk::FrameLoop::SubmissionCompletionPoll::Pending;
    if (active) {
        check(caught == Exception::Logic && facts.calls == std::vector<std::string>{"active"},
              "active recording precedence changed");
    } else if (!healthy) {
        check(caught == Exception::Runtime && facts.calls == std::vector<std::string>{"active", "serial", "poll"},
              "unsafe health admission changed");
    } else {
        check(caught == Exception::Invalid && facts.calls == std::vector<std::string>{"active", "serial", "poll", "validate"},
              "healthy validation admission changed");
    }
    if (!active) check(facts.polledSerial == loop.serial, "poll serial changed");
    check(facts.candidates == 0 && facts.waits == 0, "candidate or wait sink ran");
    observed = nullptr;
}
}
int main() try {
    auto& store = mgfx::scene::EmbeddedImageStore::instance();
    constexpr std::array<std::uint8_t, 3> payload{9, 8, 7};
    const auto sentinel = store.store("image/test", payload.data(), payload.size());
    const auto entries = store.entryCount(), bytes = store.totalBytes();
    using C = mgfx::vk::FrameLoop::SubmissionCompletionPoll;
    for (auto status : {C::DeviceLost, C::InvalidSerial, C::Unavailable, C::Complete, C::Pending})
        trial(false, status, sentinel, entries, bytes);
    trial(true, C::DeviceLost, sentinel, entries, bytes);
    store.release(sentinel);
    check(store.entryCount() == 0 && store.totalBytes() == 0, "fixture left sources registered");
    std::printf("Direct adoption admission: %u checks passed\n", checks);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL: %s\n", error.what());
    return 1;
}
