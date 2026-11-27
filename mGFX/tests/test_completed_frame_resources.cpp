// Actual Engine/import algorithms with controlled native facts and resource sinks.
#include "mgfx/SubmissionRetirementQueue.h"
#include <vulkan/vulkan_core.h>
#include <array>
#include <cstdio>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace {
unsigned checks = 0, barriers = 0;
std::vector<std::string> events;
void check(bool condition, const char* why) {
    ++checks;
    if (!condition) throw std::runtime_error(why);
}
void event(const char* name, std::uint64_t serial) {
    events.push_back(std::string(name) + ":" + std::to_string(serial));
}
template<class Handle> Handle handle(std::uintptr_t value) {
    if constexpr (std::is_pointer_v<Handle>) return reinterpret_cast<Handle>(value);
    else return static_cast<Handle>(value);
}
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo*) {
    ++barriers; // Native recording sink; this does not execute a Vulkan command.
}

namespace mgfx {
namespace vk {
struct Context {};
struct FrameLoop {
    enum class SubmissionCompletionPoll { Complete, Pending, DeviceLost, InvalidSerial, Unavailable };
};
struct Image {
    std::uintptr_t id;
    std::shared_ptr<const void> dependency;
    Context* m_ctx = nullptr;
#include "image_context.inc"
    VkImage handle() const { return ::handle<VkImage>(id); }
    std::uint32_t mipLevels() const { return 1; }
    VkDeviceSize allocationSize() const { return 32; }
};
struct Buffer {
    std::uintptr_t id;
    std::shared_ptr<const void> dependency;
    Context* m_ctx = nullptr;
#include "buffer_context.inc"
    VkBuffer handle() const { return ::handle<VkBuffer>(id); }
    VkDeviceSize size() const { return 32; }
};
struct RenderGraph {
    std::function<void(VkCommandBuffer)> callback;
    struct Builder {
        RenderGraph& graph;
        template<class Fn> Builder& execute(Fn&& fn) {
            graph.callback = std::forward<Fn>(fn); return *this;
        }
        void build() {}
    };
    Builder addPass(const char*) { return {*this}; }
    void record() {
        check(bool(callback), "fixture acquire callback absent");
        auto execute = std::move(callback); callback = {};
        execute(VK_NULL_HANDLE);
    }
};
}

// Actual public import schemas and the entire production ledger class.
#include "graphics_imports.inc"

struct FamilySink {
    const char* name;
    SubmissionRetirementQueue<std::shared_ptr<const void>> retired;
    std::shared_ptr<int> active = std::make_shared<int>(1);
    explicit FamilySink(const char* value) : name(value) { retired.configureCapacity(8); }
    void collectCompleted(std::uint64_t serial) noexcept {
        event(name, serial); retired.collectCompleted(serial);
    }
};
struct MaterialSink {
    std::weak_ptr<const void> dependency;
    std::vector<bool> expired;
    void collectCompleted(std::uint64_t serial) noexcept {
        event("material", serial); expired.push_back(dependency.expired());
    }
};
struct LoopFacts {
    std::uint64_t completed = 0, submitted = 0;
    bool active = false;
    VkResult idle = VK_SUCCESS;
    vk::FrameLoop::SubmissionCompletionPoll poll = vk::FrameLoop::SubmissionCompletionPoll::Complete;
    unsigned polls = 0;
    std::uint64_t polledSerial = 0;
    mutable unsigned idleCalls = 0;
    std::uint64_t completedSubmissionSerial() const noexcept { return completed; }
    std::uint64_t lastSubmittedSerial() const noexcept { return submitted; }
    bool frameActive() const noexcept { return active; }
    vk::FrameLoop::SubmissionCompletionPoll pollSubmissionCompletion(std::uint64_t serial) noexcept {
        ++polls; polledSerial = serial; return poll;
    }
    VkResult waitIdleChecked() const noexcept { ++idleCalls; event("idle", submitted); return idle; }
};
enum class SceneColorProbeStatus { Rejected, Cancelled };

struct Engine {
#include "lease_records.inc"
    std::vector<FrameImageLeases> m_frameImageLeases{2};
    std::vector<FramePayloadLeases> m_framePayloadLeases{2};
    LoopFacts loop;
    LoopFacts* m_loop = &loop;
    GraphicsImportQueue imports{0, 0, 4, 128};
    GraphicsImportQueue* m_graphicsImports = &imports;
    FamilySink m_retiredMeshLiteralFamilies{"literal"};
    FamilySink m_retiredScenes{"scene"};
    MaterialSink materials;
    MaterialSink* m_materialLibrary = &materials;
    enum class SceneProbePhase { Idle, Queued };
    struct { SceneProbePhase phase = SceneProbePhase::Idle; } m_sceneColorProbe;
    void collectSceneColorProbe(std::uint64_t serial) { event("probe", serial); }
    void finishSceneColorProbe(SceneColorProbeStatus) { m_sceneColorProbe.phase = SceneProbePhase::Idle; }
    vk::Context context;
    vk::Context* m_ctx = &context;
    void collectCompletedFrameLeases(std::uint64_t) noexcept;
    void collectCompletedFrameResources(std::uint64_t);
    void collectRetiredSceneResources(std::uint64_t) noexcept;
    void waitIdle();
    bool enqueueGraphicsImports(std::span<const GraphicsImageImport>, std::span<const GraphicsBufferImport>);
};
#include "completed_collectors.inc"
}

namespace {
using namespace mgfx;
constexpr auto maximum = std::numeric_limits<std::uint64_t>::max();
std::weak_ptr<const void> retire(FamilySink& family, std::uint64_t serial) {
    auto owner = std::make_shared<int>(1);
    std::weak_ptr<const void> weak = owner;
    family.retired.retire(1, serial, std::move(owner));
    return weak;
}
std::weak_ptr<vk::Buffer> enqueue(GraphicsImportQueue& queue, std::uintptr_t id) {
    auto owner = std::make_shared<vk::Buffer>(vk::Buffer{id, {}});
    const std::array buffers{GraphicsBufferImport{owner, 0, 32}};
    check(queue.enqueue({}, buffers), "fixture import admission failed");
    return owner;
}
void submit(GraphicsImportQueue& queue, std::uint64_t serial) {
    vk::RenderGraph graph;
    queue.registerAcquirePass(graph); graph.record(); queue.settle(serial);
}

void importContextAdmission() {
    Engine e;
    vk::Context foreignContext;
    auto localImage = std::make_shared<vk::Image>(vk::Image{101, {}, e.m_ctx});
    auto foreignImage = std::make_shared<vk::Image>(vk::Image{102, {}, &foreignContext});
    auto localBuffer = std::make_shared<vk::Buffer>(vk::Buffer{103, {}, e.m_ctx});
    auto foreignBuffer = std::make_shared<vk::Buffer>(vk::Buffer{104, {}, &foreignContext});
    // Existing completed ownership must not be changed by foreign admission.
    const auto completed = enqueue(e.imports, 105);
    submit(e.imports, 7);
    e.loop.completed = 7;
    const auto reject = [&](std::span<const GraphicsImageImport> images,
                            std::span<const GraphicsBufferImport> buffers, const char* why) {
        const std::array references{localImage.use_count(), foreignImage.use_count(),
                                    localBuffer.use_count(), foreignBuffer.use_count()};
        const auto polls = e.loop.polls;
        bool threw = false;
        try { (void)e.enqueueGraphicsImports(images, buffers); }
        catch (const std::invalid_argument&) { threw = true; }
        check(threw, why);
        check(e.loop.polls == polls, "foreign rejection polled completion");
        check(!completed.expired(), "foreign rejection collected existing owners");
        check(references == std::array{localImage.use_count(), foreignImage.use_count(),
                                      localBuffer.use_count(), foreignBuffer.use_count()},
              "foreign rejection retained candidate owners");
    };
    for (unsigned foreignAt = 0; foreignAt != 2; ++foreignAt) {
        std::array images{GraphicsImageImport{localImage}, GraphicsImageImport{localImage}};
        images[foreignAt].owner = foreignImage;
        const std::array buffers{GraphicsBufferImport{localBuffer, 0, 32}};
        reject(images, buffers, "foreign image admitted");
    }
    for (unsigned foreignAt = 0; foreignAt != 2; ++foreignAt) {
        const std::array images{GraphicsImageImport{localImage}};
        std::array buffers{GraphicsBufferImport{localBuffer, 0, 32},
                           GraphicsBufferImport{localBuffer, 0, 32}};
        buffers[foreignAt].owner = foreignBuffer;
        reject(images, buffers, "foreign buffer admitted");
    }

    // Rejected candidates never occupied slots; valid admission also reclaims
    // the previously completed import using the existing supplied watermark.
    { const std::array images{GraphicsImageImport{localImage}};
      const std::array buffers{GraphicsBufferImport{localBuffer, 0, 32}};
      check(e.enqueueGraphicsImports(images, buffers), "valid Context batch refused"); }
    check(completed.expired(), "valid admission skipped completed collection");
    std::weak_ptr<vk::Image> image = localImage;
    std::weak_ptr<vk::Buffer> buffer = localBuffer;
    localImage.reset(); localBuffer.reset();
    submit(e.imports, 8);
    e.imports.collectCompleted(7);
    check(!image.expired() && !buffer.expired(), "valid Context owners released early");
    e.imports.collectCompleted(8);
    check(image.expired() && buffer.expired(), "valid Context owners retained after completion");

    Engine active;
    const auto activePrior = enqueue(active.imports, 110);
    submit(active.imports, 7);
    active.loop.completed = 7;
    active.loop.active = true;
    const std::array activeForeign{GraphicsBufferImport{foreignBuffer, 0, 32}};
    bool refused = false;
    try { (void)active.enqueueGraphicsImports({}, activeForeign); }
    catch (const std::invalid_argument&) { throw std::runtime_error("foreign rejection preceded active-frame rejection"); }
    catch (const std::logic_error&) { refused = true; }
    check(refused, "recording-time imports admitted");
    check(active.loop.polls == 0, "recording-time rejection polled completion");
    check(!activePrior.expired() && active.loop.idleCalls == 0,
          "recording-time rejection collected owners or waited idle");

    Engine pressure;
    std::array<GraphicsBufferImport, 4> full;
    for (unsigned i = 0; i != full.size(); ++i)
        full[i] = {std::make_shared<vk::Buffer>(vk::Buffer{200 + i, {}, pressure.m_ctx}), 0, 32};
    check(pressure.enqueueGraphicsImports({}, full), "valid Context capacity setup failed");
    auto extra = std::make_shared<vk::Buffer>(vk::Buffer{210, {}, pressure.m_ctx});
    const std::array addition{GraphicsBufferImport{extra, 0, 32}};
    const auto before = extra.use_count();
    check(!pressure.enqueueGraphicsImports({}, addition) && extra.use_count() == before,
          "same-Context capacity refusal retained an owner");
    check(pressure.enqueueGraphicsImports({}, {}), "empty import batch changed");
    const std::array foreign{GraphicsBufferImport{foreignBuffer, 0, 32}};
    bool invalid = false;
    try { (void)pressure.enqueueGraphicsImports({}, foreign); }
    catch (const std::invalid_argument&) { invalid = true; }
    check(invalid, "capacity pressure masked a foreign owner");

    Engine malformed;
    for (bool imageInput : {true, false}) {
        const std::array images{GraphicsImageImport{}};
        const std::array buffers{GraphicsBufferImport{}};
        invalid = false;
        try {
            if (imageInput) (void)malformed.enqueueGraphicsImports(images, {});
            else (void)malformed.enqueueGraphicsImports({}, buffers);
        } catch (const std::invalid_argument&) { invalid = true; }
        check(invalid, "null owner bypassed ledger validation");
    }
}

void importHealthAdmission() {
    using Poll = vk::FrameLoop::SubmissionCompletionPoll;
    for (const auto status : {Poll::Complete, Poll::Pending}) {
        Engine e;
        e.loop.poll = status;
        e.loop.submitted = 19;
        auto candidate = std::make_shared<vk::Buffer>(vk::Buffer{301, {}, e.m_ctx});
        const std::array inputs{GraphicsBufferImport{candidate, 0, 32}};
        const auto references = candidate.use_count();
        check(e.enqueueGraphicsImports({}, inputs), "healthy import refused");
        check(candidate.use_count() == references + 1, "healthy import not retained");
        check(e.loop.polls == 1 && e.loop.polledSerial == 19, "healthy import polled wrong submission");
        check(e.loop.idleCalls == 0, "healthy import waited idle");
    }

    for (const auto status : {Poll::DeviceLost, Poll::InvalidSerial, Poll::Unavailable}) {
        Engine e;
        const auto prior = enqueue(e.imports, 302);
        submit(e.imports, 7);
        e.loop.completed = 7;
        e.loop.submitted = 9;
        e.loop.poll = status;
        auto candidate = std::make_shared<vk::Buffer>(vk::Buffer{303, {}, e.m_ctx});
        const std::array inputs{GraphicsBufferImport{candidate, 0, 32}};
        const auto references = candidate.use_count();
        const bool accepted = e.enqueueGraphicsImports({}, inputs);
        check(!prior.expired(), "unsafe admission collected prior owner");
        check(!accepted, "unsafe import admitted");
        check(candidate.use_count() == references, "unsafe admission retained candidate");
        check(e.loop.polls == 1 && e.loop.polledSerial == 9, "unsafe import polled wrong submission");
        check(e.loop.idleCalls == 0, "unsafe import waited idle");
    }

    Engine pressure;
    const auto prior = enqueue(pressure.imports, 304);
    submit(pressure.imports, 7);
    pressure.loop.completed = 7;
    pressure.loop.submitted = 9;
    for (unsigned i = 0; i != 3; ++i) (void)enqueue(pressure.imports, 305 + i);
    auto first = std::make_shared<vk::Buffer>(vk::Buffer{308, {}, pressure.m_ctx});
    auto second = std::make_shared<vk::Buffer>(vk::Buffer{309, {}, pressure.m_ctx});
    const std::array inputs{GraphicsBufferImport{first, 0, 32}, GraphicsBufferImport{second, 0, 32}};
    const auto firstReferences = first.use_count(), secondReferences = second.use_count();
    check(!pressure.enqueueGraphicsImports({}, inputs), "over-capacity batch admitted");
    check(prior.expired(), "healthy capacity refusal skipped completed collection");
    check(first.use_count() == firstReferences && second.use_count() == secondReferences,
          "capacity refusal retained candidates");
    check(pressure.loop.polls == 1 && pressure.loop.polledSerial == 9 && pressure.loop.idleCalls == 0,
          "capacity refusal used incorrect completion boundary");
}

void importStates() {
    GraphicsImportQueue mixed(0, 0, 2, 64);
    const auto submitted = enqueue(mixed, 400);
    submit(mixed, 1);
    const auto pending = enqueue(mixed, 401);
    mixed.collectCompleted(maximum);
    check(!pending.expired(), "pending import reclaimed");
    check(submitted.expired(), "completed import retained alongside pending import");

    GraphicsImportQueue queue(0, 0, 1, 32);
    const auto owner = enqueue(queue, 1);
    queue.collectCompleted(maximum);
    check(!owner.expired(), "pending import reclaimed");
    vk::RenderGraph graph;
    queue.registerAcquirePass(graph);
    queue.collectCompleted(maximum);
    check(!owner.expired(), "prepared import reclaimed");
    queue.settle(9); // A fallback submission did not execute the prepared acquire.
    queue.collectCompleted(maximum);
    check(!owner.expired(), "unrecorded acquire became submitted");
    queue.registerAcquirePass(graph); graph.record();
    queue.collectCompleted(maximum);
    check(!owner.expired(), "recorded import reclaimed before acceptance");
    queue.settle(0); // Rejection returns the actual ledger to Pending.
    queue.collectCompleted(maximum);
    check(!owner.expired(), "rejected import lost retry ownership");
    submit(queue, 9);
    queue.collectCompleted(8);
    check(!owner.expired(), "in-flight import reclaimed");
    queue.collectCompleted(9);
    check(owner.expired(), "completed submitted import retained");
    const auto replacement = enqueue(queue, 2); // Capacity AND bytes must be reusable.
    queue.collectCompleted(maximum);
    check(!replacement.expired(), "replacement pending import reclaimed");

    GraphicsImportQueue images(1, 0, 1, 32);
    auto image = std::make_shared<vk::Image>(vk::Image{3, {}});
    std::weak_ptr<vk::Image> weak = image;
    { const std::array inputs{GraphicsImageImport{image}};
      check(images.enqueue(inputs, {}), "fixture image admission failed"); }
    image.reset();
    submit(images, 10);
    images.collectCompleted(9); check(!weak.expired(), "in-flight image import reclaimed");
    images.collectCompleted(10); check(weak.expired(), "completed image import retained");

    GraphicsImportQueue uncertain(0, 0, 1, 32);
    const auto quarantined = enqueue(uncertain, 4);
    vk::RenderGraph uncertainGraph;
    uncertain.registerAcquirePass(uncertainGraph);
    uncertainGraph.record();
    uncertain.settle(0, true); // Native submission was attempted but not accepted.
    uncertain.collectCompleted(maximum);
    check(!quarantined.expired(), "uncertain native use was reclaimed");
    auto replacementOwner = std::make_shared<vk::Buffer>(vk::Buffer{5, {}});
    const std::array replacementImport{GraphicsBufferImport{replacementOwner, 0, 32}};
    check(!uncertain.enqueue({}, replacementImport), "quarantined import lost its capacity charge");
}

void completedCollection() {
    Engine e;
    const auto literal = retire(e.m_retiredMeshLiteralFamilies, 7);
    const auto later = retire(e.m_retiredMeshLiteralFamilies, 8);
    const auto neverUsed = retire(e.m_retiredMeshLiteralFamilies, 0);
    const auto scene = retire(e.m_retiredScenes, 7);
    const auto imported = enqueue(e.imports, 11);
    submit(e.imports, 7);
    const auto pending = enqueue(e.imports, 12);
    auto image = std::make_shared<vk::Image>(vk::Image{13, {}});
    std::weak_ptr<vk::Image> frame = image;
    e.m_frameImageLeases[0].owners.push_back(std::move(image));
    e.m_frameImageLeases[0].bytes = 32; e.m_frameImageLeases[0].submissionSerial = 7;
    auto zeroOwner = std::make_shared<int>(1);
    std::weak_ptr<int> zero = zeroOwner;
    e.m_framePayloadLeases[1].owners.push_back({std::move(zeroOwner), 17});
    e.m_framePayloadLeases[1].bytes = 17; // Zero serial is NOT completed.
    events.clear();
    e.collectCompletedFrameResources(7);
    check(literal.expired() && scene.expired(), "completed literal or scene owner retained");
    check(frame.expired() && imported.expired(), "completed frame/import owners retained");
    check(neverUsed.expired() && !later.expired() && !pending.expired() && !zero.expired(),
          "active/pending/in-flight ownership boundary changed");
    check(e.m_framePayloadLeases[1].bytes == 17 && e.m_retiredMeshLiteralFamilies.active,
          "active owner or zero-serial charges changed");
    const std::vector<std::string> expected = {"literal:7", "material:7", "scene:7", "material:7"};
    check(events == expected, "dependency order changed");
}

void samePassDestruction() {
    Engine e;
    struct SceneModel { std::shared_ptr<int> material; };
    auto material = std::make_shared<int>(1);
    e.materials.dependency = material;
    auto scene = std::make_shared<SceneModel>(SceneModel{std::move(material)});
    e.m_retiredScenes.retired.retire(1, 7, std::move(scene));
    e.collectCompletedFrameResources(7);
    check(e.materials.expired == std::vector<bool>{false, true},
          "scene release not observed by trailing material collection");

    Engine linked;
    auto dependency = std::make_shared<int>(1);
    linked.materials.dependency = dependency;
    auto image = std::make_shared<vk::Image>(vk::Image{21, dependency});
    linked.m_frameImageLeases[0].owners.push_back(std::move(image));
    linked.m_frameImageLeases[0].submissionSerial = 7;
    { auto imported = std::make_shared<vk::Buffer>(vk::Buffer{22, dependency});
      const std::array inputs{GraphicsBufferImport{imported, 0, 32}};
      check(linked.imports.enqueue({}, inputs), "linked import admission failed"); }
    submit(linked.imports, 7); dependency.reset();
    linked.collectCompletedFrameResources(7);
    check(linked.materials.expired == std::vector<bool>{true, true},
          "material cleanup preceded frame/import owner destruction");
}

void checkedIdle() {
    for (unsigned mode = 0; mode != 3; ++mode) {
        Engine e;
        const auto literal = retire(e.m_retiredMeshLiteralFamilies, 11);
        const auto later = retire(e.m_retiredMeshLiteralFamilies, 12);
        auto owner = std::make_shared<int>(1);
        std::weak_ptr<int> weak = owner;
        e.m_framePayloadLeases[0].owners.push_back({std::move(owner), 17});
        e.m_framePayloadLeases[0].bytes = 17; // Includes never-submitted leases.
        e.loop.submitted = 11; e.loop.completed = 3;
        e.loop.idle = mode == 1 ? VK_ERROR_DEVICE_LOST : VK_SUCCESS;
        e.loop.active = mode == 2;
        events.clear();
        bool threw = false;
        try { e.waitIdle(); } catch (const std::exception&) { threw = true; }
        if (mode == 0) {
            check(!threw && literal.expired() && weak.expired(), "checked idle used stale completion evidence");
            check(!later.expired() && e.loop.completed == 3, "idle fabricated cached completion or retired later work");
            check(e.m_framePayloadLeases[0].bytes == 0 &&
                  e.m_framePayloadLeases[0].submissionSerial == 0, "idle left stale lease metadata");
        } else {
            check(threw && !literal.expired() && !weak.expired() && e.materials.expired.empty() &&
                  e.m_framePayloadLeases[0].bytes == 17, "failed/active idle released unproven owners");
            check(events.size() == (mode == 1 ? 1U : 0U), "failed/active idle entered cleanup");
        }
    }
}
}

int main() try {
    importStates();
    importContextAdmission();
    importHealthAdmission();
    completedCollection();
    samePassDestruction();
    checkedIdle();
    std::printf("Completed frame resources: %u checks passed\n", checks);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL: %s\n", error.what());
    return 1;
}
