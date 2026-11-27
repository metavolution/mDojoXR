// Execute Engine's real lease records, collector, and recording/submit closure.
// FrameLoop's acceptance facts and the image, material and import sinks are doubles.
#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
unsigned checks = 0;
void check(bool condition, const char* message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
}

namespace mgfx {
namespace vk {
struct Image {};
struct FrameContext { std::uint32_t frameIndex; };
}

struct RenderFrameSubmissionObservation {
    std::uint32_t viewCount = 0;
    std::uint64_t submissionSerial = 0;
};
#include "submission_publication.inc"

struct LoopFacts {
    std::uint64_t submitted = 0;
    bool admit = true;
    bool attempted = false;
    std::function<void(bool)> pending;
    std::uint64_t lastSubmittedSerial() const noexcept { return submitted; }
    bool queueSubmissionAttempted() const noexcept { return attempted; }
    template<class Fn> bool enqueueSubmitCommit(Fn&& fn) {
        // FrameLoop's inline overload synchronously rejects a refused callback.
        if (!admit) { fn(false); return false; }
        check(!pending, "fixture attempted nested submit registration");
        pending = std::forward<Fn>(fn);
        return true;
    }
    void resolve(bool accepted) {
        check(bool(pending), "fixture submit callback missing");
        auto callback = std::move(pending);
        pending = {};
        callback(accepted);
    }
};
struct MaterialSink {
    std::uint64_t serial = 999;
    unsigned settlements = 0;
    void settleFrame(std::uint64_t value) noexcept { serial = value; ++settlements; }
};
struct ImportSink {
    std::uint64_t serial = 999;
    bool attempted = false;
    unsigned settlements = 0;
    void settle(std::uint64_t value, bool submissionAttempted) noexcept {
        serial = value;
        attempted = submissionAttempted;
        ++settlements;
    }
};
struct IblSink : ImportSink {
    void settleUpload(std::uint64_t value, bool submissionAttempted) noexcept {
        settle(value, submissionAttempted);
    }
};
struct TemporalSink {
    unsigned settlements = 0;
    std::uint32_t slot = ~0U;
    bool accepted = false, attempted = false;
    void settleTemporalFrame(std::uint32_t frame, bool result, bool nativeAttempt = false) noexcept {
        ++settlements; slot = frame; accepted = result; attempted = nativeAttempt;
    }
};
struct RigidSink {
    bool coherent = true;
    unsigned commits = 0, invalidations = 0;
    std::uint64_t serial = 0;
    bool commit(const std::vector<int>&, std::uint64_t value) noexcept {
        ++commits; serial = value; return coherent;
    }
    void invalidateAt(std::uint64_t value) noexcept { ++invalidations; serial = value; }
};
struct TargetSink {
    std::uint64_t serial = 0;
    std::uint64_t generation() const noexcept { return 7; }
    void noteSubmitted(std::uint64_t, std::uint64_t value) noexcept { serial = value; }
};
struct RenderGraphSink {
    std::uint32_t slot = ~0U;
    std::uint64_t serial = 0;
    unsigned submissions = 0;
    void markGpuTimingSubmitted(std::uint32_t frame, std::uint64_t value) noexcept {
        slot = frame; serial = value; ++submissions;
    }
};
struct Engine {
#include "lease_records.inc"
    std::vector<FrameImageLeases> m_frameImageLeases{3};
    std::vector<FramePayloadLeases> m_framePayloadLeases{3};
    std::uint32_t m_frameImageRecordingSlot = ~0U;
    std::uint64_t m_frameRecordingAttempt = 0;
    std::uint64_t m_pendingRenderSequence = 0;
    LoopFacts loop;
    LoopFacts* m_loop = &loop;
    MaterialSink materials;
    MaterialSink* m_materialLibrary = &materials;
    ImportSink imports;
    ImportSink* m_graphicsImports = &imports;
    IblSink ibl;
    IblSink* m_iblPass = &ibl;
    struct RigidFrame { std::vector<int> poses; bool coherent = true; };
    std::vector<RigidFrame> m_pendingTemporalRigidFrames{3};
    struct AttachmentPlan { bool velocityBuffer = true; } m_presentationAttachmentPlan;
    RigidSink m_temporalRigidHistory;
    TargetSink m_sceneTargets;
    TemporalSink views, post, shadows;
    TemporalSink* m_viewOrchestrator = &views;
    TemporalSink* m_postPipeline = &post;
    TemporalSink* m_shadowPass = &shadows;
    std::uint64_t m_lastAcceptedRenderSequence = 0;
    RenderFrameSubmissionObservation m_submissionCandidate{};
    RenderFrameSubmissionObservation m_lastRenderSubmissionObservation{};
    RenderGraphSink graph;
    RenderGraphSink* m_renderGraph = &graph;
    void settleTemporalFrame(std::uint32_t, bool) noexcept;
    void collectCompletedFrameLeases(std::uint64_t completedSubmission) noexcept;
    void recordSlot(const vk::FrameContext& fc) {
        // The real candidate belongs to runFrameFamily and outlives FrameLoop's
        // synchronous settlement. This persistent fixture member models that
        // lifetime while tests drive the callback separately.
        auto& submissionCandidate = m_submissionCandidate;
#include "record_slot.inc"
    }
};
#include "lease_collector.inc"
#include "temporal_settlement.inc"
}

namespace {
using mgfx::Engine;
constexpr auto maximum = std::numeric_limits<std::uint64_t>::max();
struct Owners {
    std::weak_ptr<const mgfx::vk::Image> image;
    std::weak_ptr<const void> payload;
};
Owners seed(Engine& e, unsigned slot, std::uint64_t serial) {
    auto image = std::make_shared<const mgfx::vk::Image>();
    auto payload = std::make_shared<const int>(42);
    e.m_frameImageLeases[slot].owners.push_back(image);
    e.m_frameImageLeases[slot].bytes = 11;
    e.m_frameImageLeases[slot].submissionSerial = serial;
    e.m_framePayloadLeases[slot].owners.push_back({payload, 17});
    e.m_framePayloadLeases[slot].bytes = 17;
    e.m_framePayloadLeases[slot].submissionSerial = serial;
    return {image, payload};
}
void retained(const Engine& e, unsigned slot, const Owners& owners, std::uint64_t serial) {
    check(!owners.image.expired() && !owners.payload.expired(), "incomplete owners released");
    check(e.m_frameImageLeases[slot].owners.size() == 1 &&
          e.m_framePayloadLeases[slot].owners.size() == 1, "retained lists changed");
    check(e.m_frameImageLeases[slot].bytes == 11 &&
          e.m_framePayloadLeases[slot].bytes == 17, "retained charges changed");
    check(e.m_frameImageLeases[slot].submissionSerial == serial &&
          e.m_framePayloadLeases[slot].submissionSerial == serial, "retained submission identity changed");
}
void empty(const Engine& e, unsigned slot) {
    check(e.m_frameImageLeases[slot].owners.empty(), "completed image list retained");
    check(e.m_framePayloadLeases[slot].owners.empty(), "completed payload list retained");
    check(e.m_frameImageLeases[slot].bytes == 0 &&
          e.m_framePayloadLeases[slot].bytes == 0, "completed charges retained");
    check(e.m_frameImageLeases[slot].submissionSerial == 0 &&
          e.m_framePayloadLeases[slot].submissionSerial == 0, "completed serial retained");
}
void released(const Engine& e, unsigned slot, const Owners& owners) {
    empty(e, slot);
    check(owners.image.expired() && owners.payload.expired(), "completed owner references retained");
}

void completionBoundaries() {
    for (const auto serial : std::array<std::uint64_t, 3>{1, 7, maximum - 1}) {
        Engine e;
        const auto current = seed(e, 0, serial);
        const auto unsubmitted = seed(e, 1, 0);
        const auto later = seed(e, 2, serial + 1);
        e.collectCompletedFrameLeases(0);
        retained(e, 0, current, serial);
        retained(e, 1, unsubmitted, 0);
        retained(e, 2, later, serial + 1);
        e.collectCompletedFrameLeases(serial - 1);
        retained(e, 0, current, serial);
        e.collectCompletedFrameLeases(serial);
        released(e, 0, current);
        retained(e, 1, unsubmitted, 0);
        retained(e, 2, later, serial + 1);
        e.collectCompletedFrameLeases(serial);
        released(e, 0, current);
        retained(e, 2, later, serial + 1);
        e.collectCompletedFrameLeases(maximum);
        released(e, 2, later);
        check(!unsubmitted.image.expired() && !unsubmitted.payload.expired(),
              "zero-serial owners released by unrelated completion");
        retained(e, 1, unsubmitted, 0);
    }
    // Each list owns its serial; matching slot indices do not imply matching use.
    Engine e;
    const auto split = seed(e, 0, 7);
    e.m_framePayloadLeases[0].submissionSerial = 8;
    e.collectCompletedFrameLeases(7);
    check(split.image.expired() && !split.payload.expired(), "list-specific serial ignored");
    check(e.m_frameImageLeases[0].bytes == 0 && e.m_framePayloadLeases[0].bytes == 17,
          "list-specific charges ignored");
    e.collectCompletedFrameLeases(8);
    released(e, 0, split);
}

void acceptedRecording() {
    Engine e;
    const auto other = seed(e, 0, 80);
    const auto previous = seed(e, 1, 10);
    e.loop.submitted = 41;
    e.recordSlot({1}); // The supplied slot is fence-safe; other slots need not be.
    released(e, 1, previous);
    retained(e, 0, other, 80);
    check(e.m_frameRecordingAttempt == 1 && e.m_frameImageRecordingSlot == 1,
          "recording slot reset changed");
    const auto current = seed(e, 1, 0);
    e.m_submissionCandidate.viewCount = 1;
    e.m_pendingRenderSequence = 3;
    e.m_pendingTemporalRigidFrames[1].poses = {1};
    // Controlled upstream acceptance fact, supplied before the real callback.
    e.loop.submitted = 57;
    e.loop.attempted = true;
    e.loop.resolve(true);
    check(e.m_frameImageLeases[1].submissionSerial == 57 &&
          e.m_framePayloadLeases[1].submissionSerial == 57, "accepted callback stamped wrong slot or serial");
    check(e.materials.serial == 57 && e.materials.settlements == 1 &&
          e.m_frameImageRecordingSlot == ~0U, "accepted settlement changed");
    check(e.m_lastRenderSubmissionObservation.submissionSerial == 57 &&
          e.graph.submissions == 1 && e.graph.slot == 1 && e.graph.serial == 57,
          "accepted submission observation changed");
    check(e.imports.serial == 57 && e.imports.attempted && e.imports.settlements == 1,
          "accepted import settlement changed");
    check(e.ibl.serial == 57 && e.ibl.attempted && e.ibl.settlements == 1,
          "accepted IBL settlement changed");
    check(e.m_lastAcceptedRenderSequence == 3 && e.m_pendingRenderSequence == 0 &&
          e.m_temporalRigidHistory.commits == 1 && e.m_sceneTargets.serial == 57,
          "accepted temporal identity not published");
    check(e.views.accepted && e.post.accepted && e.shadows.accepted &&
          e.post.attempted && e.views.slot == 1 && e.m_pendingTemporalRigidFrames[1].poses.empty(),
          "temporal consumers not settled with recorded acceptance");
    retained(e, 0, other, 80);
    // No presentation-success signal is supplied. Acceptance still owns the lease.
    e.loop.submitted = 90; // An unrelated newer submission is not completion.
    e.collectCompletedFrameLeases(56);
    retained(e, 1, current, 57);
    e.collectCompletedFrameLeases(57);
    released(e, 1, current);
    retained(e, 0, other, 80);
}

void rejectedRecording() {
    Engine e;
    e.loop.submitted = 83;
    e.recordSlot({2});
    const auto current = seed(e, 2, 0);
    e.m_lastAcceptedRenderSequence = 2;
    e.m_pendingRenderSequence = 3;
    e.loop.resolve(false);
    check(e.m_frameImageLeases[2].submissionSerial == 0 &&
          e.m_framePayloadLeases[2].submissionSerial == 0, "rejection stamped an unrelated submission");
    check(e.graph.submissions == 0 && e.m_lastRenderSubmissionObservation.submissionSerial == 0,
          "rejected submission published observation");
    check(e.materials.serial == 0 && e.materials.settlements == 1 &&
          e.m_frameImageRecordingSlot == ~0U, "rejected settlement changed");
    check(e.imports.serial == 0 && !e.imports.attempted && e.imports.settlements == 1,
          "rejected import settlement changed");
    check(e.ibl.serial == 0 && !e.ibl.attempted && e.ibl.settlements == 1,
          "rejected IBL settlement changed");
    check(e.m_lastAcceptedRenderSequence == 2 && !e.views.accepted &&
          !e.post.accepted && !e.post.attempted && e.m_temporalRigidHistory.commits == 0,
          "rejected frame became temporal predecessor");
    e.collectCompletedFrameLeases(maximum);
    retained(e, 2, current, 0);
}

void unknownSubmission() {
    Engine e;
    e.loop.submitted = 83;
    e.recordSlot({2});
    const auto current = seed(e, 2, 0);
    e.m_lastAcceptedRenderSequence = 2;
    e.m_pendingRenderSequence = 3;
    // Native submission was attempted but acceptance was not established.
    e.loop.attempted = true;
    e.loop.resolve(false);
    check(e.graph.submissions == 0 && e.m_lastRenderSubmissionObservation.submissionSerial == 0,
          "unknown submission published observation");
    check(e.materials.serial == 999 && e.materials.settlements == 0 &&
          e.m_frameImageRecordingSlot == ~0U, "unknown submission settled materials");
    check(e.imports.serial == 0 && e.imports.attempted && e.imports.settlements == 1,
          "unknown import settlement changed");
    check(e.ibl.serial == 0 && e.ibl.attempted && e.ibl.settlements == 1,
          "unknown IBL settlement changed");
    check(e.m_lastAcceptedRenderSequence == 2 && !e.post.accepted && e.post.attempted &&
          e.m_temporalRigidHistory.commits == 0, "unknown frame published temporal history");
    retained(e, 2, current, 0);
    e.collectCompletedFrameLeases(maximum);
    retained(e, 2, current, 0);
}

void refusedCallback() {
    Engine e;
    const auto previous = seed(e, 0, 7);
    e.loop.submitted = 83;
    e.loop.admit = false;
    bool threw = false;
    try { e.recordSlot({0}); } catch (const std::runtime_error&) { threw = true; }
    check(threw && !e.loop.pending, "callback refusal was not propagated");
    check(e.materials.serial == 0 && e.materials.settlements == 1,
          "callback refusal did not settle rejection");
    check(e.imports.serial == 0 && !e.imports.attempted && e.imports.settlements == 1,
          "callback refusal did not settle imports");
    check(e.ibl.serial == 0 && !e.ibl.attempted && e.ibl.settlements == 1,
          "callback refusal did not settle IBL");
    check(e.m_frameRecordingAttempt == 0 && e.m_frameImageRecordingSlot == ~0U,
          "callback refusal entered recording");
    retained(e, 0, previous, 7);
}

void independentBacking() {
    Engine e;
    const auto owners = seed(e, 0, 9);
    auto image = owners.image.lock();
    auto payload = owners.payload.lock();
    e.collectCompletedFrameLeases(9);
    empty(e, 0);
    check(!owners.image.expired() && !owners.payload.expired(), "collector overrode external owners");
    image.reset(); payload.reset();
    check(owners.image.expired() && owners.payload.expired(), "fixture backing leaked");
}
void temporalNoViewAndConflict() {
    Engine e;
    e.m_lastAcceptedRenderSequence = 4;
    e.recordSlot({0});
    e.loop.submitted = 9;
    e.loop.attempted = true;
    e.loop.resolve(true);
    check(e.m_lastAcceptedRenderSequence == 4 && !e.views.accepted &&
          !e.post.accepted && e.post.attempted && e.m_temporalRigidHistory.commits == 0,
          "no-view accepted upload advanced render history");
    e.loop.attempted = false;
    e.recordSlot({1});
    e.m_pendingRenderSequence = 5;
    e.m_pendingTemporalRigidFrames[1].coherent = false;
    e.loop.submitted = 10;
    e.loop.attempted = true;
    e.loop.resolve(true);
    check(e.m_lastAcceptedRenderSequence == 5 && e.m_temporalRigidHistory.invalidations == 1 &&
          e.m_temporalRigidHistory.commits == 0 && e.views.accepted,
          "incoherent rigid frame did not invalidate its accepted ledger");
}
}

int main() try {
    completionBoundaries();
    acceptedRecording();
    rejectedRecording();
    unknownSubmission();
    refusedCallback();
    independentBacking();
    temporalNoViewAndConflict();
    std::printf("Frame lease completion: %u checks passed\n", checks);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL: %s\n", error.what());
    return 1;
}
