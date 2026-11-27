// The application bodies are extracted verbatim by the host wrapper. Real
// projection, modes, cadence, publication store, ring and receipt ledger are
// exercised; only GPU/FrameLoop/transport edges are controlled doubles.
#include "SculptureCanonicalPublicationInput.h"
#include "SculptureCanonicalFeedbackSource.h"
#include "SculptureCapturePresetProvenance.h"
#include "SculptureCanonicalReleaseAdmission.h"
#include "CanonicalFeedbackFrameSelection.h"
#include "SculptureModeProjection.h"
#include "SculptureProducerCadence.h"
#include "SculptureProductionControlPlane.h"
#include "epi/pipeline/canonical_feedback_producer.hpp"

#include <cassert>
#include <cstdio>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <source_location>
#include <stdexcept>
#include <string>
#include <utility>

constexpr unsigned VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT = 1U;

namespace epi_sculpt {

struct EpiFeedbackFieldProducer {
    bool available = true, accepted = true, deliver = true, external = false;
    bool wrongSource = false, requiredImageMissing = false;
    unsigned calls = 0U;
    unsigned restoreCalls = 0U, legacyRestoreCalls = 0U;
    bool restoreSucceeds = true;
    std::string observedMode;
    const epi::VisualMode* observedAddress = nullptr;
    std::uint64_t observedImageRevision = 0U, observedResumeEpoch = 0U;
    std::uint64_t observedCheckpointGeneration = 0U;
    std::weak_ptr<const epi::SeedImageInput> observedImage;
    std::string observedImageBytes;
    void observeInput(const epi::VisualMode& mode, std::uint64_t imageRevision,
                      const epi::SeedImageInput::Owner& image) {
        observedMode = mode.serialize(); // Test observation only.
        observedAddress = &mode;
        observedImageRevision = imageRevision;
        observedImage = image; // Observations must not hide a dropped owner.
        observedImageBytes = image ? std::string(image->encoded()) : std::string{};
    }
    bool ready() const noexcept { return available; }
    bool has_external_presentation_target(std::uint32_t) const noexcept { return true; }
    epi::FeedbackExternalSubmissionResult submit_external_feedback(
        const epi::FeedbackExternalSubmissionRequest& request,
        epi::FeedbackExternalSlotOwnership<3>& ownership) noexcept {
        const epi::FeedbackExternalSubmissionBinding binding{
            request.allocationGeneration, request.fieldGeneration, request.resetEpoch, true};
        return epi::submitExternalFeedback(request, binding, ownership,
            [] { return true; }, [] { return true; }, [] {},
            [] { return true; }, [] { return true; }, [] { return true; });
    }
    epi::CanonicalFeedbackProductionResult produce_result(const epi::VisualMode& mode,
        float, std::uint64_t generation, std::uint64_t epoch, std::size_t,
        std::uint64_t imageRevision, const epi::SeedImageInput::Owner& image) {
        ++calls;
        observeInput(mode, imageRevision, image);
        if (!accepted) return {false, {}, requiredImageMissing
            ? epi::CanonicalFeedbackProductionRejection::RequiredImageUnavailable
            : epi::CanonicalFeedbackProductionRejection::Unspecified};
        if (!deliver) return {true, {}};
        EpiFeedbackFieldDelivery value;
        value.descriptor = {.generation = generation, .resetEpoch = epoch,
            .width = 2U, .height = 2U, .simulationTime = 0.125f,
            .format = EpiFeedbackFieldFormat::Rgba16Linear,
            .sourceStateId = wrongSource ? "other-source" : "producer-source"};
        value.transport = external ? EpiFeedbackFieldTransport::ExternalMemory
                                   : EpiFeedbackFieldTransport::HostStaged;
        if (!external) value.hostLinearRgba.assign(16U, 1.0f);
        return {true, std::move(value)};
    }
    bool restore_checkpoint(const epi::FeedbackFieldCheckpoint& checkpoint,
        const epi::VisualMode& mode, std::uint64_t epoch, std::uint64_t imageRevision,
        const epi::SeedImageInput::Owner& image) {
        ++restoreCalls;
        observeInput(mode, imageRevision, image);
        observedResumeEpoch = epoch;
        observedCheckpointGeneration = checkpoint.descriptor.generation;
        return restoreSucceeds;
    }
    bool restore_checkpoint(const epi::FeedbackFieldCheckpoint& checkpoint,
        const SculptureProgramParams&, std::uint64_t epoch) {
        ++legacyRestoreCalls;
        observedImage.reset();
        observedImageBytes.clear();
        observedImageRevision = 0U;
        observedResumeEpoch = epoch;
        observedCheckpointGeneration = checkpoint.descriptor.generation;
        return restoreSucceeds;
    }
};

using SculptureExternalSlotTicket = epi::FeedbackExternalSlotTicket;
struct EpiFeedbackFieldExternalTransport {
    static constexpr std::size_t kSlotCount = 3U;
    bool writable = true, releaseAccepted = true, leaseValid = true;
    unsigned quarantines = 0U;
    std::uint64_t allocation = 9U, serial = 10U;
    epi::FeedbackExternalSlotOwnership<3> ownership;
    struct Health { std::size_t unavailable = 0U; };
    Health health() const noexcept { return {}; }
    std::optional<std::uint32_t> findWritableSlot(std::uint32_t slot) const noexcept {
        return writable ? std::optional(slot) : std::nullopt;
    }
    bool markVulkanReleaseSubmitted(std::uint32_t slot, std::uint64_t generation,
                                   SculptureExternalSlotTicket* ticket) {
        if (!releaseAccepted) return false;
        ticket->generation = generation;
        return ownership.releaseFromVulkan(slot, &ticket->epoch, generation);
    }
    void quarantineSubmittedRelease(std::uint32_t slot, SculptureExternalSlotTicket ticket) {
        ++quarantines;
        static_cast<void>(ownership.quarantine(slot, ticket));
    }
    template<class Submit>
    std::optional<EpiFeedbackFieldExternalLease> submitOpenClWrite(
        std::uint32_t slot, std::uint64_t generation, std::uint64_t epoch,
        SculptureExternalSlotTicket ticket, Submit&& submit) {
        const epi::FeedbackExternalSubmissionRequest request{
            slot, allocation, generation, epoch, ticket};
        if (!submit(request, ownership).submitted()
            || !ownership.readyForVulkan(slot, ticket) || !leaseValid) return {};
        return EpiFeedbackFieldExternalLease{slot, allocation, ++serial};
    }
    unsigned vulkanReleaseSemaphore(std::uint32_t) const noexcept { return 0U; }
};

struct TestFrameLoop {
    struct Capacity { unsigned externalSignals, commitCallbacks; };
    bool capacity = true, queueAccepted = true;
    std::function<void(bool)> pending;
    bool canEnqueueSubmission(Capacity) const noexcept { return capacity; }
    template<class Fn> bool enqueueSubmitCommit(Fn fn) {
        static_assert(sizeof(Fn) <= 256U, "real FrameLoop inline budget");
        if (!queueAccepted) { fn(false); return false; }
        pending = std::move(fn);
        return true;
    }
    bool enqueueExternalSignal(unsigned, unsigned) const noexcept { return true; }
    void settle(bool submitted) {
        auto fn = std::move(pending);
        if (fn) fn(submitted);
    }
};
struct TestHost {
    TestFrameLoop loop;
    TestHost& engine() noexcept { return *this; }
    TestFrameLoop& frameLoop() noexcept { return loop; }
};
struct TestBindings {
    EpiFeedbackFieldExternalTransport transport;
    bool exists = true;
    auto* canonicalTransport() noexcept { return exists ? &transport : nullptr; }
};
struct ResetOwner {
    unsigned acknowledgements = 0U;
    void acknowledge(const SculptureTemporalResetIntent&, SculptureProductionRoute) noexcept {
        ++acknowledgements;
    }
};

#include "canonical_helpers.inc"
#include "canonical_restore.inc"

class SculptureApplication {
public:
    EpiFeedbackFieldProducer producer;
    EpiFeedbackFieldProducer* canonicalFeedbackProducer_ = &producer;
    struct { std::string sourceStateId = "producer-source"; } canonicalFeedbackProducerConfig_;
    EpiFeedbackFieldDeliveryRing canonicalFeedbackFields_;
    SculptureCanonicalPublicationInputs canonicalPublicationInputs_;
    SculptureProducerCadence<SculptureProgramParams> canonicalFeedbackCadence_;
    SculptureProductionControlPlane productionControl_;
    std::uint64_t canonicalFeedbackGeneration_ = 0U, canonicalFeedbackResetEpoch_ = 1U;
    std::uint64_t canonicalFeedbackTransportAttemptSequence_ = 0U;
    unsigned canonicalFeedbackProducerRejectStreak_ = 0U, presetReads = 0U;
    bool canonicalExternalDeliveryEnabled_ = false;
    struct { ResetOwner temporalReset; } appState_;
    struct Preset { std::string id = "authored/A", revision = "revision-A"; } preset;
    const Preset& presetAt(std::size_t) { ++presetReads; return preset; }
    TestHost host;
    TestHost* presentationHost_ = &host;
    TestBindings bindings;
    TestBindings* presentationBindings_ = &bindings;
    void tryRestoreCanonicalExternalDelivery() noexcept {}
    void disableCanonicalExternalDelivery(const char*) noexcept { canonicalExternalDeliveryEnabled_ = false; }
    void noteCanonicalFeedbackProducerRejection() noexcept { ++canonicalFeedbackProducerRejectStreak_; }
    void maybeRetainCanonicalFeedbackCheckpoint(const EpiFeedbackFieldDelivery&) noexcept {}
    void observeCanonicalProductionPublication(const EpiFeedbackFieldDelivery&) noexcept;
#include "canonical_execution_declarations.inc"
    void dispatchCanonicalFeedback(const SculptureFramePlan&, const SculptureProductionSchedule&,
        const SculptureProducerCadenceProposal<SculptureProgramParams>&);
    std::uint64_t publishedProductionReceiptSequence(SculptureProductionRoute route,
        std::uint64_t generation, std::uint64_t epoch) const noexcept {
        const auto* receipt = productionControl_.findPublished(route, generation, epoch);
        return receipt ? receipt->scheduleSequence : 0U;
    }
    struct Context {
        SculptureCanonicalPublicationInputs::Owner canonicalPublicationInput;
    };
    auto select(const SculptureFramePlan& framePlan, Context& ctx,
                const std::function<void()>& afterFirst = [] {}) {
        const auto production = framePlan.production();
#include "canonical_select.inc"
        const auto* first = selectCanonicalFieldForFrame();
        const auto owner = ctx.canonicalPublicationInput;
        afterFirst();
        assert(first == selectCanonicalFieldForFrame());
        assert(owner == ctx.canonicalPublicationInput);
        return owner;
    }
};

#include "canonical_observe.inc"
#include "canonical_execution.inc"
#include "canonical_dispatch.inc"
} // namespace epi_sculpt

namespace {
using namespace epi_sculpt;
using Owner = SculptureCanonicalPublicationInputs::Owner;
unsigned checks = 0U;
void check(bool value, std::source_location where = std::source_location::current()) {
    ++checks;
    if (!value) throw std::runtime_error("check " + std::to_string(checks)
        + " at line " + std::to_string(where.line()));
}

SculptureFramePlan frame(const epi::VisualMode* mode, const SculptureProgramParams* baseline,
    SculptureProgramParams params = {}, std::shared_ptr<const SculptureCanonicalFeedbackSource> source = {}) {
    SculptureProductionDecision decision;
    decision.route = SculptureProductionRoute::CanonicalFeedback;
    const auto revision = source ? source->seedImageSelectionRevision : 0U;
    return {params, mode, baseline, {}, decision, {}, {}, 30.0f, 0U,
        SculpturePresentationOwnership::CanonicalFeedback, 1U, 1U, {}, {}, nullptr,
        std::move(source), revision};
}

struct Attempt {
    SculptureProductionScheduleSet schedules;
    SculptureProducerCadenceProposal<SculptureProgramParams> proposal;
    const SculptureProductionSchedule* schedule = nullptr;
    Attempt(SculptureApplication& app, const SculptureFramePlan& plan, float time, std::uint64_t generation) {
        proposal = app.canonicalFeedbackCadence_.prepare(time,
            plan.paramsForCadence(SculptureProductionRoute::CanonicalFeedback));
        schedule = app.productionControl_.record(schedules, {
            .route = SculptureProductionRoute::CanonicalFeedback,
            .frameSequence = generation + 1U, .timing = makeProductionTiming(proposal),
            .generationIntent = generation, .resetEpoch = app.canonicalFeedbackResetEpoch_});
        assert(schedule);
    }
    void run(SculptureApplication& app, const SculptureFramePlan& plan) {
        app.dispatchCanonicalFeedback(plan, *schedule, proposal);
    }
};

using Source = std::shared_ptr<const SculptureCanonicalFeedbackSource>;
constexpr std::size_t kImageBytes = 128U;

Source imageSource(epi::SeedImageRetentionBudget& budget, char tag, std::uint64_t revision) {
    auto source = std::make_shared<SculptureCanonicalFeedbackSource>();
    source->mode.seed_type = 1;
    source->mode.seed_image_path = "captured/same-image.tga";
    source->mode.seed_pulse_freq = tag == 'A' ? 1.5f : 4.5f;
    source->presetId = std::string("captured/") + tag;
    source->presetRevision = std::string("revision-") + tag;
    source->seedImageSelectionRevision = revision;
    // S3 observes identity/ownership only; S2 exercises actual encoded images.
    source->seedImageInput = epi::SeedImageInput::retain(source->mode.seed_image_path,
        std::string(kImageBytes, tag), budget.reserve(kImageBytes));
    check(static_cast<bool>(source->seedImageInput));
    return source;
}

SculptureFramePlan sourceFrame(const Source& source) {
    return frame(&source->mode, &source->projectionBaseline, source->projectionBaseline, source);
}

void frozen_host_input_and_retirement() {
    epi::SeedImageRetentionBudget budget(4U * kImageBytes);
    SculptureApplication app;
    auto live = imageSource(budget, 'A', 11U);
    std::weak_ptr<const SculptureCanonicalFeedbackSource> oldSource = live;
    std::weak_ptr<const epi::SeedImageInput> oldImage = live->seedImageInput;
    const auto* originalBytes = live->seedImageInput->encoded().data();
    std::optional<SculptureFramePlan> plan = sourceFrame(live);
    live = imageSource(budget, 'B', 12U); // Live takeover after frame freeze.
    app.preset.id = "installed/B";
    app.preset.revision = "newer-library";
    check(plan->seedImageSelectionRevision() == 11U && budget.reservedBytes() == 2U * kImageBytes);
    Attempt first(app, *plan, 1.0f, 1U);
    first.run(app, *plan);
    SculptureApplication::Context ctx;
    auto selected = app.select(*plan, ctx);
    check(selected && selected->seedImageSelectionRevision == 11U);
    check(selected->seedImageInput == oldImage.lock());
    check(selected->seedImageInput != live->seedImageInput);
    check(selected->seedImageInput->encoded().data() == originalBytes);
    check(selected->presetId == "captured/A" && selected->presetRevision == "revision-A");
    check(app.producer.observedImage.lock() == selected->seedImageInput);
    check(app.producer.observedImageRevision == 11U
        && app.producer.observedImageBytes == std::string(kImageBytes, 'A'));
    plan.reset();
    check(oldSource.expired() && !oldImage.expired()); // Publication owns input, not source.
    check(selected->mode.seed_pulse_freq == 1.5f);
    const auto oldField = *app.canonicalFeedbackFields_.latest();
    std::optional<SculptureFramePlan> replacement = sourceFrame(live);
    for (unsigned generation = 2U; generation <= 5U; ++generation) {
        Attempt next(app, *replacement, static_cast<float>(generation), generation);
        next.run(app, *replacement);
    }
    check(!app.canonicalPublicationInputs_.find(oldField, selected->productionReceiptSequence));
    check(selected->seedImageInput == oldImage.lock() && !oldImage.expired());
    check(app.producer.observedImageRevision == 12U
        && app.producer.observedImage.lock() == live->seedImageInput);
    check(app.canonicalPublicationInputs_.invalidate(app.canonicalFeedbackFields_, 2U));
    check(!app.select(*replacement, ctx));
    selected.reset();
    check(oldImage.expired() && budget.reservedBytes() == kImageBytes);
    replacement.reset();
    live.reset();
    check(app.producer.observedImage.expired() && budget.reservedBytes() == 0U);
}

void frozen_deferred_input_and_abort() {
    for (bool submit : {false, true}) {
        epi::SeedImageRetentionBudget budget(4U * kImageBytes);
        SculptureApplication app;
        app.canonicalExternalDeliveryEnabled_ = app.producer.external = true;
        auto live = imageSource(budget, 'A', 21U);
        std::weak_ptr<const epi::SeedImageInput> oldImage = live->seedImageInput;
        std::optional<SculptureFramePlan> plan = sourceFrame(live);
        // Plan and Attempt own the borrowed values until settlement returns.
        Attempt pending(app, *plan, 1.0f, 1U);
        pending.run(app, *plan);
        check(app.producer.calls == 0U && static_cast<bool>(app.host.loop.pending));
        live = imageSource(budget, 'B', 22U);
        app.preset.id = "installed/B";
        app.host.loop.settle(submit);
        SculptureApplication::Context ctx;
        auto selected = app.select(*plan, ctx);
        if (submit) {
            check(selected && selected->seedImageInput == oldImage.lock());
            check(selected->seedImageInput != live->seedImageInput);
            check(selected->seedImageSelectionRevision == 21U && selected->presetId == "captured/A");
            check(app.producer.calls == 1U && app.producer.observedImageRevision == 21U);
            check(app.producer.observedImage.lock() == oldImage.lock()
                && app.producer.observedImageBytes == std::string(kImageBytes, 'A'));
            check(app.canonicalFeedbackGeneration_ == 1U
                && app.canonicalFeedbackCadence_.telemetry().totalDispatches == 1U);
            check(app.productionControl_.find(pending.schedule->scheduleSequence)->published());
            plan.reset();
            check(!oldImage.expired());
            check(app.canonicalPublicationInputs_.invalidate(app.canonicalFeedbackFields_, 2U));
            ctx.canonicalPublicationInput.reset();
            selected.reset();
        } else {
            check(!selected && app.producer.calls == 0U && app.canonicalFeedbackGeneration_ == 0U);
            check(app.canonicalFeedbackCadence_.telemetry().totalDispatches == 0U);
            check(!app.productionControl_.find(pending.schedule->scheduleSequence)->accepted());
            check(app.canonicalFeedbackProducerRejectStreak_ == 0U);
            plan.reset();
        }
        check(!app.host.loop.pending && oldImage.expired() && budget.reservedBytes() == kImageBytes);
        live.reset();
        check(budget.reservedBytes() == 0U);
    }
}

void frozen_image_failure_settlement() {
    for (bool external : {false, true}) {
        epi::SeedImageRetentionBudget budget(4U * kImageBytes);
        SculptureApplication app;
        app.canonicalExternalDeliveryEnabled_ = app.producer.external = external;
        auto live = imageSource(budget, 'A', 31U);
        auto firstPlan = sourceFrame(live);
        Attempt first(app, firstPlan, 1.0f, 1U);
        first.run(app, firstPlan);
        if (external) app.host.loop.settle(true);
        SculptureApplication::Context ctx;
        const auto selected = app.select(firstPlan, ctx);
        check(selected && selected->seedImageSelectionRevision == 31U);
        live = imageSource(budget, 'B', 32U);
        auto nextPlan = sourceFrame(live);
        app.producer.accepted = false;
        app.producer.requiredImageMissing = true;
        Attempt rejected(app, nextPlan, 2.0f, 2U);
        rejected.run(app, nextPlan);
        if (external) app.host.loop.settle(true);
        check(app.producer.observedImageRevision == 32U
            && app.producer.observedImage.lock() == live->seedImageInput);
        check(app.canonicalFeedbackGeneration_ == 1U
            && app.canonicalFeedbackCadence_.telemetry().totalDispatches == 1U);
        check(app.canonicalFeedbackProducerRejectStreak_ == 0U);
        check(!app.productionControl_.find(rejected.schedule->scheduleSequence)->accepted());
        check(app.select(nextPlan, ctx) == selected);

        app.producer.accepted = true;
        app.producer.requiredImageMissing = false;
        app.producer.deliver = false;
        app.canonicalExternalDeliveryEnabled_ = external;
        Attempt lost(app, nextPlan, 3.0f, 2U);
        lost.run(app, nextPlan);
        if (external) app.host.loop.settle(true);
        check(app.canonicalFeedbackGeneration_ == 2U
            && app.canonicalFeedbackCadence_.telemetry().totalDispatches == 2U);
        const auto* receipt = app.productionControl_.find(lost.schedule->scheduleSequence);
        check(receipt->accepted() && !receipt->published());
        check(app.select(nextPlan, ctx) == selected
            && selected->seedImageInput->encoded() == std::string(kImageBytes, 'A'));
        check(app.producer.calls == 3U && app.producer.observedImage.lock() == live->seedImageInput);
        Attempt idle(app, nextPlan, 3.0f, 3U);
        idle.run(app, nextPlan);
        check(app.producer.calls == 3U && app.canonicalFeedbackGeneration_ == 2U);
        check(app.canonicalFeedbackCadence_.telemetry().totalDispatches == 2U);
    }
}

void frozen_checkpoint_restore() {
    epi::SeedImageRetentionBudget budget(4U * kImageBytes);
    SculptureApplication app;
    app.canonicalFeedbackGeneration_ = 99U;
    app.canonicalFeedbackResetEpoch_ = 7U;
    auto live = imageSource(budget, 'A', 41U);
    auto plan = sourceFrame(live);
    const std::weak_ptr<const epi::SeedImageInput> frozenImage = live->seedImageInput;
    live = imageSource(budget, 'B', 42U);
    epi::FeedbackFieldCheckpoint checkpoint;
    checkpoint.descriptor.generation = 19U; // Forwarding fixture, not producer admission.
    checkpoint.descriptor.resetEpoch = 2U;
    check(restoreCanonicalFeedbackCheckpoint(app.producer, checkpoint, plan, 8U));
    check(app.producer.restoreCalls == 1U && app.producer.legacyRestoreCalls == 0U);
    check(app.producer.observedImage.lock() == frozenImage.lock()
        && app.producer.observedImage.lock() != live->seedImageInput);
    check(app.producer.observedImageRevision == 41U
        && app.producer.observedImageBytes == std::string(kImageBytes, 'A'));
    check(app.producer.observedMode == plan.canonicalFeedbackModeBase()->serialize());
    check(app.producer.observedCheckpointGeneration == 19U && app.producer.observedResumeEpoch == 8U);
    check(app.canonicalFeedbackGeneration_ == 99U && app.canonicalFeedbackResetEpoch_ == 7U);
    app.producer.restoreSucceeds = false;
    check(!restoreCanonicalFeedbackCheckpoint(app.producer, checkpoint, plan, 9U));
    check(app.producer.restoreCalls == 2U && app.producer.observedImageRevision == 41U);
    check(app.canonicalFeedbackGeneration_ == 99U && app.canonicalFeedbackResetEpoch_ == 7U);
    app.producer.restoreSucceeds = true;
    const auto legacy = frame(nullptr, nullptr);
    check(restoreCanonicalFeedbackCheckpoint(app.producer, checkpoint, legacy, 9U));
    check(app.producer.legacyRestoreCalls == 1U && app.producer.observedImage.expired());
    check(app.producer.observedImageRevision == 0U && app.producer.observedResumeEpoch == 9U);
}

void host_and_resolution() {
    SculptureApplication app;
    epi::VisualMode mode;
    mode.seed_pulse_freq = 1.37f;
    mode.chroma_breath_phase = 0.73f;
    SculptureProgramParams baseline;
    auto params = baseline;
    params.seedAlpha = 0.4f;
    auto plan = frame(&mode, &baseline, params);
    const auto expected = mode_projection::resolveCanonicalModeWithSculptureOverrides(mode, baseline, params);
    Attempt a(app, plan, 1.0f, 1U);
    a.run(app, plan);
    SculptureApplication::Context ctx;
    const auto owner = app.select(plan, ctx);
    check(owner && owner->mode.serialize() == expected.serialize());
    check(owner->sourceStateId == "producer-source" && owner->presetId == "authored/A");
    check(owner->presetRevision == "revision-A" && owner->productionReceiptSequence == a.schedule->scheduleSequence);
    check(owner->acceptedControlTime == 1.0f && owner->productionDelta == a.proposal.simulationDeltaSeconds);
    check(owner->publication().kernelTime == 0.125f && owner->publication().width == 2U);
    check(app.producer.observedAddress == &owner->mode && app.producer.calls == 1U);
    mode.seed_pulse_freq = 9.0f;
    app.preset.revision = "revision-B";
    check(owner->mode.seed_pulse_freq == 1.37f && owner->presetRevision == "revision-A");

    app.producer.deliver = false;
    Attempt b(app, plan, 2.0f, 2U);
    b.run(app, plan);
    check(app.canonicalFeedbackGeneration_ == 2U);
    check(app.canonicalFeedbackCadence_.telemetry().totalDispatches == 2U);
    check(app.select(plan, ctx) == owner);
    check(app.productionControl_.find(b.schedule->scheduleSequence)->accepted());

    app.producer.accepted = false;
    app.producer.requiredImageMissing = true;
    Attempt rejected(app, plan, 3.0f, 3U);
    rejected.run(app, plan);
    check(app.canonicalFeedbackGeneration_ == 2U && app.canonicalFeedbackProducerRejectStreak_ == 0U);
    check(app.canonicalFeedbackCadence_.telemetry().totalDispatches == 2U);
    check(app.select(plan, ctx) == owner);
    check(app.productionControl_.find(rejected.schedule->scheduleSequence)->attempt
        == SculptureProductionAttemptOutcome::Deferred);

    auto foreign = *app.canonicalFeedbackFields_.latest();
    const auto seq = owner->productionReceiptSequence;
    check(!app.canonicalPublicationInputs_.find(foreign, seq + 1U));
    foreign.descriptor.sourceStateId = "foreign";
    check(!app.canonicalPublicationInputs_.find(foreign, seq));
    foreign = *app.canonicalFeedbackFields_.latest();
    ++foreign.descriptor.resetEpoch;
    check(!app.canonicalPublicationInputs_.find(foreign, seq));
    foreign = *app.canonicalFeedbackFields_.latest();
    foreign.descriptor.simulationTime = 8.0f;
    check(!app.canonicalPublicationInputs_.find(foreign, seq));

    // A paused/clean, not-due opportunity performs no input preparation or production.
    const auto calls = app.producer.calls, reads = app.presetReads;
    Attempt idle(app, plan, 2.0f, 3U);
    idle.run(app, plan);
    check(app.producer.calls == calls && app.presetReads == reads);

    app.producer.accepted = app.producer.deliver = true;
    app.producer.wrongSource = true;
    Attempt wrong(app, plan, 4.0f, 3U);
    wrong.run(app, plan);
    check(app.canonicalFeedbackGeneration_ == 3U && app.select(plan, ctx) == owner);
    check(!app.productionControl_.find(wrong.schedule->scheduleSequence)->published());
}

void legacy_and_retention() {
    SculptureApplication app;
    auto plan = frame(nullptr, nullptr);
    epi::VisualMode expected;
    mode_projection::sculptureParamsToVisualMode(plan.paramsForProduction(
        SculptureProductionRoute::CanonicalFeedback), expected, "producer-source");
    Attempt a(app, plan, 1.0f, 1U);
    a.run(app, plan);
    SculptureApplication::Context ctx;
    const auto oldField = *app.canonicalFeedbackFields_.latest();
    const auto owner = app.select(plan, ctx);
    check(owner && owner->mode.serialize() == expected.serialize());
    std::weak_ptr<const SculptureCanonicalPublicationInput> oldest = owner;
    for (unsigned i = 2; i <= 7; ++i) {
        Attempt next(app, plan, static_cast<float>(i), i);
        next.run(app, plan);
    }
    check(!app.canonicalPublicationInputs_.find(oldField, owner->productionReceiptSequence));
    check(!oldest.expired() && owner->generation == 1U);
    check(!app.canonicalPublicationInputs_.invalidate(app.canonicalFeedbackFields_, 0U));
    check(app.select(plan, ctx)->generation == 7U);
    check(app.canonicalPublicationInputs_.invalidate(app.canonicalFeedbackFields_, 2U));
    check(!app.select(plan, ctx) && owner->generation == 1U);
    // An independently recovered field has no producing-mode evidence.
    auto restored = oldField;
    restored.descriptor.generation = 8U;
    restored.descriptor.resetEpoch = 2U;
    check(app.canonicalFeedbackFields_.publish(std::move(restored)));
    check(!app.select(plan, ctx));
}

void external_deferred() {
    SculptureApplication app;
    app.canonicalExternalDeliveryEnabled_ = app.producer.external = true;
    auto source = std::make_shared<SculptureCanonicalFeedbackSource>();
    source->mode.seed_pulse_freq = 3.0f;
    source->presetId = "captured/A";
    source->presetRevision = "captured-revision";
    auto plan = frame(&source->mode, &source->projectionBaseline, {}, source);
    Attempt a(app, plan, 1.0f, 1U);
    a.run(app, plan);
    check(app.producer.calls == 0U && !app.canonicalFeedbackFields_.latest());
    app.preset.id = "changed-before-submit";
    app.host.loop.settle(true);
    SculptureApplication::Context ctx;
    const auto owner = app.select(plan, ctx);
    check(owner && owner->mode.seed_pulse_freq == 3.0f);
    check(owner->presetId == "captured/A" && owner->presetRevision == "captured-revision");
    check(owner->publication().externalLease && owner->publication().externalLease->allocationGeneration == 9U);
    check(app.producer.observedAddress == &owner->mode && app.producer.calls == 1U);
    auto wrong = *app.canonicalFeedbackFields_.latest();
    ++wrong.externalLease->readySerial;
    check(!app.canonicalPublicationInputs_.find(wrong, owner->productionReceiptSequence));
    wrong = *app.canonicalFeedbackFields_.latest();
    ++wrong.externalLease->allocationGeneration;
    check(!app.canonicalPublicationInputs_.find(wrong, owner->productionReceiptSequence));
    wrong = *app.canonicalFeedbackFields_.latest();
    ++wrong.externalLease->slotIndex;
    check(!app.canonicalPublicationInputs_.find(wrong, owner->productionReceiptSequence));

    // Selection freezes once for all views, even if publication changes later.
    const auto sealed = app.select(plan, ctx, [&] {
        check(app.canonicalPublicationInputs_.invalidate(app.canonicalFeedbackFields_, 1U));
    });
    check(sealed == owner && owner->publication().externalLease->allocationGeneration == 9U);
    check(!app.select(plan, ctx));

    Attempt rejected(app, plan, 2.0f, 2U);
    rejected.run(app, plan);
    app.host.loop.settle(false);
    check(app.producer.calls == 1U && app.canonicalFeedbackGeneration_ == 1U);
    app.bindings.transport.writable = false;
    const auto reads = app.presetReads;
    Attempt pressure(app, plan, 3.0f, 2U);
    pressure.run(app, plan);
    check(app.presetReads == reads && app.producer.calls == 1U);
    app.bindings.transport.writable = true;

    Attempt stale(app, plan, 4.0f, 2U);
    stale.run(app, plan);
    app.canonicalFeedbackCadence_.setPaused(true);
    app.host.loop.settle(true);
    check(app.producer.calls == 1U && app.canonicalFeedbackGeneration_ == 1U);
    check(app.bindings.transport.quarantines == 1U);
}

void external_publication_failure() {
    SculptureApplication app;
    app.canonicalExternalDeliveryEnabled_ = app.producer.external = true;
    const auto plan = frame(nullptr, nullptr);
    Attempt a(app, plan, 1.0f, 1U);
    a.run(app, plan);
    app.host.loop.settle(true);
    SculptureApplication::Context ctx;
    const auto owner = app.select(plan, ctx);
    app.bindings.transport.leaseValid = false;
    Attempt b(app, plan, 2.0f, 2U);
    b.run(app, plan);
    app.host.loop.settle(true);
    check(app.producer.calls == 2U && app.canonicalFeedbackGeneration_ == 2U);
    check(app.canonicalFeedbackCadence_.telemetry().totalDispatches == 2U);
    check(app.select(plan, ctx) == owner && owner->generation == 1U);
    check(app.productionControl_.find(b.schedule->scheduleSequence)->accepted());
    check(!app.productionControl_.find(b.schedule->scheduleSequence)->published());
    check(app.bindings.transport.quarantines == 1U);
}
} // namespace

int main() {
    host_and_resolution();
    legacy_and_retention();
    external_deferred();
    external_publication_failure();
    frozen_host_input_and_retirement();
    frozen_deferred_input_and_abort();
    frozen_image_failure_settlement();
    frozen_checkpoint_restore();
    std::cout << checks << " canonical publication input checks passed\n";
}
