// Actual adoption settlement/guard, with host transfer and source-release sinks.
#include "../src/scene_adopt/AdoptionTransaction.h"
#include "../src/scene_adopt/AdoptionJobWindow.h"
#include "mgfx/core/TaskGraph.h"
#include "mgfx/scene/EmbeddedImageStore.h"
#include "mgfx/vk/AsyncUploader.h"
#include "mgfx/vk/Context.h"

#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {
using namespace mgfx;
void check(bool value, const char* reason) {
    if (!value) throw std::runtime_error(reason);
}
struct Observation {
    std::atomic<unsigned> workersDone{0};
    unsigned expectedWorkers = 1;
    std::atomic<unsigned> violations{0};
    unsigned releases = 0;
    unsigned flushes = 0;
    bool candidateAlive = true;
    bool normalSettlement = true;
    std::string sourceUri;
    std::weak_ptr<int> callableOwner;
};
Observation* observation = nullptr;
struct CandidateLifetime {
    Observation& state;
    ~CandidateLifetime() {
        if (state.flushes != 1) state.violations |= 1U;
        if (!state.callableOwner.expired()) state.violations |= 2U;
        state.candidateAlive = false;
    }
};
scene::Scene encodedScene() {
    scene::Scene source;
    source.textures.resize(1);
    const unsigned char byte = 42;
    source.textures[0].uri = scene::EmbeddedImageStore::instance().store(
        "application/test", &byte, 1);
    return source;
}
void enqueueReader(scene_adopt::AdoptionJobWindow& jobs, core::TaskGraph& tasks,
                   const scene::Scene& source, Observation& state,
                   std::shared_future<void> gate, const char* failure = nullptr,
                   std::promise<void>* started = nullptr) {
    auto owner = std::make_shared<int>(42);
    state.callableOwner = owner;
    jobs.enqueue(tasks, [owner, &state, uri = source.textures[0].uri, gate, failure, started] {
        if (started) started->set_value();
        if (gate.wait_for(std::chrono::seconds(5)) != std::future_status::ready)
            state.violations |= 256U;
        const std::uint8_t* bytes = nullptr;
        std::size_t count = 0;
        // retrieve returns borrowed storage. Check availability without
        // dereferencing it, so an early-release negative control is race-safe.
        const bool valid = scene::EmbeddedImageStore::instance().retrieve(uri, &bytes, &count)
                           && count == 1 && bytes != nullptr && *owner == 42;
        if (!valid) state.violations |= 4U;
        ++state.workersDone;
        if (failure) throw std::runtime_error(failure);
    }, 4, 8);
}

void normalSettlement(bool failFirst) {
    Observation state;
    state.expectedWorkers = failFirst ? 2 : 1;
    observation = &state;
    auto source = encodedScene();
    state.sourceUri = source.textures[0].uri;
    vk::Context context;
    vk::AsyncUploader uploader(context);
    core::TaskGraph tasks(2);
    std::promise<void> release;
    auto gate = release.get_future().share();
    {
        scene::EmbeddedSceneSourcesGuard sources(source);
        CandidateLifetime candidate{state};
        scene_adopt::AdoptionJobWindow jobs(2, 8, 16);
        scene_adopt::UploadQuiescenceGuard guard(tasks, uploader);
        if (failFirst) {
            // Both jobs must be admitted before settlement observes failure.
            std::promise<void> ready;
            ready.set_value();
            enqueueReader(jobs, tasks, source, state, ready.get_future().share(), "first worker");
        }
        enqueueReader(jobs, tasks, source, state, gate,
                      failFirst ? "later worker" : nullptr);
        std::promise<void> entered;
        auto enteredFuture = entered.get_future();
        auto settle = std::async(std::launch::async, [&]() -> std::string {
            entered.set_value();
            try {
                scene_adopt::quiesceAndDrainUploads(tasks, guard, sources, jobs);
                return {};
            } catch (const std::runtime_error& error) {
                return error.what();
            }
        });
        const bool started = enteredFuture.wait_for(std::chrono::seconds(5))
                             == std::future_status::ready;
        const bool blocked = started && settle.wait_for(std::chrono::milliseconds(30))
                             == std::future_status::timeout;
        // Always release before inspecting any oracle, including negative controls.
        release.set_value();
        const auto error = settle.get();
        check(started && blocked, "settlement returned before the reader finished");
        check(error == (failFirst ? "first worker" : ""), "first worker failure lost");
        check(state.flushes == 1 && state.releases == 1,
              "normal settlement did not release sources and retire once");
        check(state.callableOwner.expired(), "normal settlement retained future-owned input");
    }
    check(state.violations == 0 && !state.candidateAlive,
          "normal settlement violated source/transfer/candidate lifetime");
    check(scene::EmbeddedImageStore::instance().entryCount() == 0, "encoded source leaked");
}

void synchronousRollback() {
    Observation state;
    state.normalSettlement = false;
    observation = &state;
    auto source = encodedScene();
    state.sourceUri = source.textures[0].uri;
    vk::Context context;
    vk::AsyncUploader uploader(context);
    core::TaskGraph tasks(1);
    std::promise<void> release;
    auto gate = release.get_future().share();
    std::promise<void> entered;
    auto enteredFuture = entered.get_future();
    auto attempt = std::async(std::launch::async, [&]() -> std::string {
        try {
            // Match Engine's destruction order: transfer retirement, future
            // destruction, candidate destruction, then encoded-source release.
            scene::EmbeddedSceneSourcesGuard sources(source);
            CandidateLifetime candidate{state};
            scene_adopt::AdoptionJobWindow jobs(1, 4, 8);
            scene_adopt::UploadQuiescenceGuard guard(tasks, uploader);
            enqueueReader(jobs, tasks, source, state, gate, "secondary worker");
            entered.set_value();
            throw std::runtime_error("initiating preparation");
        } catch (const std::runtime_error& error) {
            return error.what();
        }
    });
    const bool started = enteredFuture.wait_for(std::chrono::seconds(5))
                         == std::future_status::ready;
    const bool blocked = started && attempt.wait_for(std::chrono::milliseconds(30))
                         == std::future_status::timeout;
    release.set_value();
    const auto error = attempt.get();
    check(started && blocked, "rollback returned before the reader finished");
    check(error == "initiating preparation", "rollback replaced initiating exception");
    check(state.flushes == 1 && state.releases == 1 && state.violations == 0,
          "rollback violated source/transfer/candidate lifetime");
    check(!state.candidateAlive && state.callableOwner.expired(), "rollback retained candidate input");
    check(scene::EmbeddedImageStore::instance().entryCount() == 0, "rollback leaked source");
}

void admissionRollback() {
    Observation state;
    state.expectedWorkers = 2;
    state.normalSettlement = false;
    observation = &state;
    auto source = encodedScene();
    state.sourceUri = source.textures[0].uri;
    vk::Context context;
    vk::AsyncUploader uploader(context);
    core::TaskGraph tasks(2);
    std::promise<void> release;
    auto gate = release.get_future().share();
    std::promise<void> readerStarted;
    auto readerStartedFuture = readerStarted.get_future();
    std::promise<void> admitting;
    auto admittingFuture = admitting.get_future();
    std::atomic<bool> rejectedRan{false};
    auto attempt = std::async(std::launch::async, [&]() -> std::string {
        try {
            // This declaration order mirrors Engine's unwind order.
            scene::EmbeddedSceneSourcesGuard sources(source);
            CandidateLifetime candidate{state};
            scene_adopt::AdoptionJobWindow jobs(2, 8, 16);
            scene_adopt::UploadQuiescenceGuard guard(tasks, uploader);
            std::promise<void> ready;
            ready.set_value();
            enqueueReader(jobs, tasks, source, state, ready.get_future().share(), "first worker");
            // The failure is ready but remains unobserved by the window. This
            // ensures backpressure cannot be waiting for the first worker.
            tasks.waitAll();
            enqueueReader(jobs, tasks, source, state, gate, nullptr, &readerStarted);
            admitting.set_value();
            jobs.enqueue(tasks, [&] { rejectedRan = true; }, 4, 8);
            return "third admission succeeded";
        } catch (const std::runtime_error& error) {
            return error.what();
        }
    });
    const bool readerStartedInTime = readerStartedFuture.wait_for(std::chrono::seconds(5))
                                     == std::future_status::ready;
    const bool admissionStarted = admittingFuture.wait_for(std::chrono::seconds(5))
                                  == std::future_status::ready;
    const bool blocked = readerStartedInTime && admissionStarted &&
                         attempt.wait_for(std::chrono::milliseconds(30)) == std::future_status::timeout;
    // Release before assertions even when a negative control returns early.
    release.set_value();
    const auto error = attempt.get();
    tasks.waitAll();
    check(state.flushes == 1 && state.releases == 1 && state.violations == 0,
          "admission unwind violated source/transfer/candidate lifetime");
    check(readerStartedInTime && admissionStarted && blocked,
          "admission unwind returned before the reader finished");
    check(error == "first worker", "admission unwind replaced the worker exception");
    check(!rejectedRan, "rejected admission ran its callable");
    check(!state.candidateAlive && state.callableOwner.expired(), "admission unwind retained candidate input");
    check(scene::EmbeddedImageStore::instance().entryCount() == 0, "admission unwind leaked source");
}
} // namespace

namespace mgfx::scene {
void releaseEmbeddedSourceIfAny(std::string_view uri) {
    if (observation->workersDone != observation->expectedWorkers)
        observation->violations |= 8U;
    if (!observation->normalSettlement &&
        (observation->candidateAlive || !observation->callableOwner.expired()))
        observation->violations |= 512U;
    ++observation->releases;
    EmbeddedImageStore::instance().release(uri);
}
} // namespace mgfx::scene

namespace mgfx::vk {
AsyncUploader::AsyncUploader(const Context& context, const AsyncUploaderConfig& config)
    : m_ctx(context), m_cfg(config) {}
AsyncUploader::~AsyncUploader() = default;
void AsyncUploader::flushAndWait() {
    auto& state = *observation;
    ++state.flushes;
    if (state.workersDone != state.expectedWorkers) state.violations |= 16U;
    if (!state.candidateAlive) state.violations |= 32U;
    if (state.normalSettlement && (!state.callableOwner.expired() || state.releases != 1))
        state.violations |= 64U;
    if (!state.normalSettlement && (state.releases != 0 || state.callableOwner.expired()))
        state.violations |= 128U;
    if (!state.normalSettlement) {
        const std::uint8_t* bytes = nullptr;
        std::size_t count = 0;
        if (!scene::EmbeddedImageStore::instance().retrieve(state.sourceUri, &bytes, &count) ||
            bytes == nullptr || count != 1)
            state.violations |= 1024U;
    }
}
} // namespace mgfx::vk

int main() try {
    normalSettlement(false);
    normalSettlement(true);
    admissionRollback();
    synchronousRollback();
    std::cout << "adoption upload retirement checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
