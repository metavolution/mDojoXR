// Contract: one latest-wins intent queue, one native transaction, and applied-only
// host workload/asset observations. No Vulkan device or audio backend is started.

#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#include "app/QuestGraphicsInput.h"
#include "app/SessionHostPresentation.h"
#include "mgfx/PresentationPathPolicy.h"

namespace {

int checks = 0;
int failures = 0;

void expect(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        ++failures;
        std::fprintf(stderr, "FAIL: %s\n", message);
    }
}

mdojo::GraphicsQualityTransitionReceipt receipt(
    mdojo::GraphicsQualityTransitionStatus status,
    mdojo::ResolvedGraphicsQuality requested,
    mdojo::ResolvedGraphicsQuality effective) {
    mdojo::GraphicsQualityTransitionReceipt value;
    value.status = status;
    value.requested = requested;
    value.effective = effective;
    return value;
}

void checkQueue(mdojo::ResolvedGraphicsQuality initial,
                mdojo::ResolvedGraphicsQuality first,
                mdojo::ResolvedGraphicsQuality latest) {
    using namespace mdojo;
    GraphicsQualityControl control(initial);
    expect(!control.hasPending() && !control.snapshot().pending,
           "initial controller fabricated pending work");
    expect(!control.requestLatest(initial), "effective initial intent was not a no-op");
    expect(control.requestLatest(first), "first intent was not queued");
    expect(!control.requestLatest(first), "duplicate pending intent was counted twice");
    expect(control.requestLatest(latest), "latest intent did not supersede the first");
    expect(control.hasPending() && control.snapshot().pending &&
           sameGraphicsSelection(control.requested(), latest) &&
           sameGraphicsSelection(control.effective(), initial) &&
           control.snapshot().requestSerial == 2 &&
           control.snapshot().supersededRequests == 1,
           "queued intent/provenance changed effective graphics before service");

    int calls = 0;
    const auto applied = control.service([&](ResolvedGraphicsQuality requested) {
        ++calls;
        expect(!control.hasPending() && !control.snapshot().pending,
               "serviced intent was not consumed before the backend call");
        expect(sameGraphicsSelection(requested, latest), "superseded work reached the backend");
        return receipt(GraphicsQualityTransitionStatus::Applied, requested, requested);
    });
    expect(applied && calls == 1 && !control.hasPending() &&
           control.snapshot().effectiveGeneration == 2 &&
           control.snapshot().appliedTransitions == 1 &&
           control.snapshot().rejectedRequests == 0 &&
           sameGraphicsSelection(control.effective(), latest),
           "applied receipt did not publish exactly one effective generation");
    expect(!control.service([&](ResolvedGraphicsQuality requested) {
        ++calls;
        return receipt(GraphicsQualityTransitionStatus::Applied, requested, requested);
    }) && calls == 1, "empty queue repeated a backend transaction");

    GraphicsQualityControl cancelled(initial);
    expect(cancelled.requestLatest(first) && cancelled.requestLatest(initial),
           "returning to effective quality did not cancel pending work");
    expect(!cancelled.hasPending() && !cancelled.snapshot().pending &&
           cancelled.snapshot().requestSerial == 2 &&
           cancelled.snapshot().supersededRequests == 1 &&
           cancelled.snapshot().effectiveGeneration == 1,
           "cancellation changed generation or left contradictory pending state");
    expect(!cancelled.service([&](ResolvedGraphicsQuality requested) {
        ++calls;
        return receipt(GraphicsQualityTransitionStatus::Applied, requested, requested);
    }) && calls == 1, "cancelled work reached the backend");

    GraphicsQualityControl rejected(initial);
    expect(rejected.requestLatest(first), "rejected-path request did not queue");
    int rejectionCalls = 0;
    const auto rejection = rejected.service([&](ResolvedGraphicsQuality requested) {
        ++rejectionCalls;
        auto result = receipt(GraphicsQualityTransitionStatus::Rejected, requested, initial);
        result.phase = GraphicsQualityTransitionPhase::Admission;
        result.failure = GraphicsQualityTransitionFailure::CandidatePreparationFailed;
        result.presentationResult = VK_SUCCESS;
        result.setDiagnostic("candidate admission rejected");
        return result;
    });
    expect(rejection && rejectionCalls == 1 && !rejected.hasPending() && !rejected.snapshot().pending &&
           sameGraphicsSelection(rejected.effective(), initial) &&
           sameGraphicsSelection(rejected.requested(), first) &&
           rejected.snapshot().rejectedRequests == 1 &&
           rejected.snapshot().effectiveGeneration == 1,
           "rejection overwrote effective quality or erased rejected intent provenance");
    expect(rejection && rejection->status == GraphicsQualityTransitionStatus::Rejected &&
           sameGraphicsSelection(rejection->requested, first) &&
           sameGraphicsSelection(rejection->effective, initial) &&
           rejection->phase == GraphicsQualityTransitionPhase::Admission &&
           rejection->failure == GraphicsQualityTransitionFailure::CandidatePreparationFailed &&
           rejection->presentationResult == VK_SUCCESS &&
           std::strcmp(rejection->diagnostic.data(), "candidate admission rejected") == 0 &&
           !rejection->diagnosticTruncated,
           "quality control did not preserve the admission rejection receipt");
    expect(graphicsQualityResultInvalidatesPresentation(VK_ERROR_DEVICE_LOST) &&
           graphicsQualityResultInvalidatesPresentation(VK_ERROR_SURFACE_LOST_KHR) &&
           !graphicsQualityResultInvalidatesPresentation(VK_SUCCESS),
           "content failure receipt changed native invalidation classification");
    expect(rejected.requestLatest(first), "deliberate retry after rejection was suppressed");
    const auto retry = rejected.service([](ResolvedGraphicsQuality requested) {
        return receipt(GraphicsQualityTransitionStatus::Applied, requested, requested);
    });
    expect(retry && rejected.snapshot().requestSerial == 2 &&
           rejected.snapshot().rejectedRequests == 1 &&
           rejected.snapshot().appliedTransitions == 1 &&
           rejected.snapshot().effectiveGeneration == 2,
           "successful retry lost rejection history or miscounted generations");

    GraphicsQualityControl failed(initial);
    expect(failed.requestLatest(first), "exception-path request did not queue");
    bool caught = false;
    try {
        (void)failed.service([](ResolvedGraphicsQuality) -> GraphicsQualityTransitionReceipt {
            throw std::runtime_error("backend failure");
        });
    } catch (const std::runtime_error&) {
        caught = true;
    }
    expect(caught && !failed.hasPending() && !failed.snapshot().pending &&
           sameGraphicsSelection(failed.effective(), initial) &&
           failed.snapshot().effectiveGeneration == 1 &&
           failed.snapshot().appliedTransitions == 0 &&
           failed.snapshot().rejectedRequests == 0,
           "backend exception retried implicitly or invented a transition receipt");
    expect(failed.requestLatest(first), "explicit retry after exception was suppressed");

    GraphicsQualityControl queuedDuringService(initial);
    expect(queuedDuringService.requestLatest(first), "callback-intent setup did not queue");
    const auto outer = queuedDuringService.service([&](ResolvedGraphicsQuality requested) {
        expect(queuedDuringService.requestLatest(latest), "new callback intent was discarded");
        return receipt(GraphicsQualityTransitionStatus::Applied, requested, requested);
    });
    expect(outer && queuedDuringService.hasPending() &&
           queuedDuringService.snapshot().pending &&
           sameGraphicsSelection(queuedDuringService.requested(), latest) &&
           sameGraphicsSelection(queuedDuringService.effective(), first) &&
           queuedDuringService.snapshot().supersededRequests == 0,
           "outer receipt erased new intent or counted serviced work as superseded");
    const auto inner = queuedDuringService.service([](ResolvedGraphicsQuality requested) {
        return receipt(GraphicsQualityTransitionStatus::Applied, requested, requested);
    });
    expect(inner && !queuedDuringService.hasPending() &&
           queuedDuringService.snapshot().effectiveGeneration == 3 &&
           sameGraphicsSelection(queuedDuringService.effective(), latest),
           "newly queued intent was not serviced at the next boundary");
}

struct PresentationStub {
    mdojo::ResolvedGraphicsQuality active;
    mdojo::GraphicsQualityTransitionStatus status;
    int calls = 0;
    mutable int assetReads = 0;

    mdojo::GraphicsQualityTransitionReceipt transitionGraphicsQuality(
        mdojo::ResolvedGraphicsQuality requested) {
        ++calls;
        if (status == mdojo::GraphicsQualityTransitionStatus::Applied) active = requested;
        return receipt(status, requested, active);
    }

    mdojo::DojoSceneAssetStatus sceneAssetStatus() const {
        ++assetReads;
        mdojo::DojoSceneAssetStatus assets;
        assets.roomSourcePathFingerprint = 91;
        return assets;
    }
};

void checkHostService(mdojo::ResolvedGraphicsQuality initial,
                      mdojo::ResolvedGraphicsQuality requested) {
    using namespace mdojo;
    for (const auto status : {GraphicsQualityTransitionStatus::Applied,
                              GraphicsQualityTransitionStatus::Rejected,
                              GraphicsQualityTransitionStatus::Unchanged}) {
        GraphicsQualityControl control(initial);
        // An unchanged receipt may reconcile a stale controller with a native
        // runtime already using the requested selection; native facts still win.
        PresentationStub backend{
            status == GraphicsQualityTransitionStatus::Unchanged ? requested : initial,
            status};
        SessionRunResult result(0);
        result.gfxProfile.configure(GfxProfileMode::Room01);
        expect(!serviceHostGraphicsQuality(control, backend, result) &&
               backend.calls == 0 && backend.assetReads == 0 &&
               result.gfxProfile.status() == GfxProfileStatus::Waiting,
               "idle host service touched backend, assets or profile");
        expect(control.requestLatest(requested), "host-service request did not queue");
        const auto transition = serviceHostGraphicsQuality(control, backend, result);
        const bool applied = status == GraphicsQualityTransitionStatus::Applied;
        expect(transition && transition->status == status && backend.calls == 1 &&
               !control.hasPending() && !control.snapshot().pending &&
               sameGraphicsSelection(control.effective(), backend.active),
               "host service lost the native receipt or left work pending");
        expect(control.snapshot().effectiveGeneration == (applied ? 2u : 1u) &&
               control.snapshot().appliedTransitions == (applied ? 1u : 0u) &&
               control.snapshot().rejectedRequests ==
                   (status == GraphicsQualityTransitionStatus::Rejected ? 1u : 0u),
               "host service miscounted applied/rejected/unchanged generations");
        expect(backend.assetReads == (applied ? 1 : 0) &&
               result.sceneAssets.roomSourcePathFingerprint == (applied ? 91u : 0u) &&
               result.gfxProfile.status() ==
                   (applied ? GfxProfileStatus::Invalidated : GfxProfileStatus::Waiting),
               "only an applied transition may refresh assets and invalidate workload");
        expect(!result.hostFailure &&
               result.terminationReason == SessionTerminationReason::WindowClosed &&
               result.acceptedStepCadenceStats.frames() == 0,
               "quality service modified durable termination or accepted-step evidence");
    }
}

mdojo::TrackingFrame questTracking(std::uint32_t buttons = 0) {
    mdojo::TrackingFrame tracking;
    tracking.frameIndex = 73;
    tracking.appTimeSeconds = 2.5;
    tracking.sourceTimestampNs = 987654321;
    tracking.headsetTracked = tracking.leftControllerTracked = 1;
    // X/Y must remain usable when only the right controller is unavailable.
    tracking.rightControllerTracked = 0;
    tracking.leftController.buttons = buttons;
    return tracking;
}

mdojo::QuestGraphicsIntent observeQuestInput(
    mdojo::QuestGraphicsInput& input, const mdojo::TrackingFrame& tracking,
    bool live = true, bool continuous = true) {
    // Snapshot this object's bytes, including padding, rather than comparing
    // independent struct copies. Operator intent must preserve recorder truth.
    std::array<unsigned char, sizeof(tracking)> before;
    std::memcpy(before.data(), &tracking, sizeof(tracking));
    const auto intent = input.observe(tracking, live, continuous);
    expect(std::memcmp(before.data(), &tracking, sizeof(tracking)) == 0,
           "Quest graphics observation modified canonical tracking bytes");
    return intent;
}

void expectQuestInput(mdojo::QuestGraphicsInput& input,
                      const mdojo::TrackingFrame& tracking,
                      bool detail, bool profile, const char* message,
                      bool live = true, bool continuous = true) {
    const auto intent = observeQuestInput(input, tracking, live, continuous);
    expect(intent.toggleDetail == detail && intent.toggleProfile == profile, message);
}

void checkQuestInputEdges() {
    using namespace mdojo;
    constexpr auto x = ControllerButton::Primary;
    constexpr auto y = ControllerButton::Secondary;
    for (const auto held : {x, y, x | y}) {
        QuestGraphicsInput input;
        auto tracking = questTracking(held);
        expectQuestInput(input, tracking, false, false, "initial held X/Y emitted an edge");
        expectQuestInput(input, tracking, false, false, "continued initial hold emitted an edge");
        tracking.leftController.buttons = 0;
        expectQuestInput(input, tracking, false, false, "X/Y release emitted an edge");
        tracking.leftController.buttons = held;
        expectQuestInput(input, tracking, (held & x) != 0, (held & y) != 0,
                         "fresh X/Y press lost independent/simultaneous intent");
        for (int sample = 0; sample < 8; ++sample)
            expectQuestInput(input, tracking, false, false, "held X/Y repeated an edge");
        input.reset();
        expectQuestInput(input, tracking, false, false, "reset fabricated a held-button edge");
        tracking.leftController.buttons = 0;
        expectQuestInput(input, tracking, false, false, "post-reset release emitted an edge");
        tracking.leftController.buttons = held;
        expectQuestInput(input, tracking, (held & x) != 0, (held & y) != 0,
                         "post-reset fresh press was suppressed");
        // A new acquisition/source segment can have different held buttons.
        tracking.leftController.buttons = held ^ (x | y);
        expectQuestInput(input, tracking, false, false, "discontinuity emitted an edge",
                         true, false);
        expectQuestInput(input, tracking, false, false, "post-discontinuity hold emitted an edge");
        tracking.leftController.buttons = 0;
        expectQuestInput(input, tracking, false, false, "post-discontinuity release emitted an edge");
        tracking.leftController.buttons = held;
        expectQuestInput(input, tracking, (held & x) != 0, (held & y) != 0,
                         "post-discontinuity fresh press was suppressed");
    }

    QuestGraphicsInput input;
    auto tracking = questTracking();
    expectQuestInput(input, tracking, false, false, "released input did not prime silently");
    tracking.leftController.buttons = x;
    expectQuestInput(input, tracking, true, false, "X press did not toggle detail alone");
    tracking.leftController.buttons = x | y;
    expectQuestInput(input, tracking, false, true, "Y press retriggered held X");
    tracking.leftController.buttons = y;
    expectQuestInput(input, tracking, false, false, "X release retriggered held Y");
    tracking.leftController.buttons = x;
    expectQuestInput(input, tracking, true, false, "X press with Y release lost its edge");
}

void checkQuestInputEligibility() {
    using namespace mdojo;
    struct Unavailable {
        bool live;
        TrackingSourceKind source;
        std::uint8_t head, left;
    };
    const std::array unavailable{
        Unavailable{false, TrackingSourceKind::LiveXR, 1, 1}, // recorded live XR
        Unavailable{true, TrackingSourceKind::Desktop, 1, 1},
        Unavailable{true, TrackingSourceKind::MockSaber, 1, 1},
        Unavailable{true, TrackingSourceKind::MockGuardDrill, 1, 1},
        Unavailable{true, TrackingSourceKind::LiveXR, 0, 1},
        Unavailable{true, TrackingSourceKind::LiveXR, 1, 0},
    };
    for (const auto& missing : unavailable) {
        QuestGraphicsInput input;
        auto tracking = questTracking();
        expectQuestInput(input, tracking, false, false, "eligibility setup emitted intent");
        tracking.leftController.buttons = ControllerButton::Primary;
        expectQuestInput(input, tracking, true, false, "eligible X press was suppressed");
        auto rejected = questTracking(ControllerButton::Primary | ControllerButton::Secondary);
        rejected.sourceKind = static_cast<std::uint8_t>(missing.source);
        rejected.headsetTracked = missing.head;
        rejected.leftControllerTracked = missing.left;
        expectQuestInput(input, rejected, false, false, "ineligible input emitted intent", missing.live);
        // If the unavailable sample kept the old latch, Y would rise on return.
        tracking.leftController.buttons = ControllerButton::Primary | ControllerButton::Secondary;
        expectQuestInput(input, tracking, false, false, "held return across unavailable input emitted intent");
        expectQuestInput(input, tracking, false, false, "returned hold emitted repeated intent");
        tracking.leftController.buttons = 0;
        expectQuestInput(input, tracking, false, false, "returned release emitted intent");
        tracking.leftController.buttons = ControllerButton::Primary | ControllerButton::Secondary;
        expectQuestInput(input, tracking, true, true, "fresh press after unavailable input was suppressed");
    }

    QuestGraphicsInput input;
    auto tracking = questTracking();
    expectQuestInput(input, tracking, false, false, "non-graphics setup emitted intent");
    tracking.rightController.buttons = ControllerButton::Primary | ControllerButton::Secondary;
    tracking.leftController.trigger = tracking.leftController.grip = 1.0f;
    tracking.leftController.thumbstickX = tracking.leftController.thumbstickY = 1.0f;
    for (const auto buttons : {ControllerButton::Menu, ControllerButton::Thumb,
                               ControllerButton::Menu | ControllerButton::Thumb}) {
        tracking.leftController.buttons = buttons;
        expectQuestInput(input, tracking, false, false,
                         "right-hand/menu/thumb/analog input masqueraded as X/Y");
    }
}

void checkQuestInputQueue() {
    using namespace mdojo;
    const auto initial = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High);
    struct Press {
        std::uint32_t buttons;
        GraphicsProfile profile;
        GraphicsDetail detail;
    };
    const std::array presses{
        Press{ControllerButton::Primary, GraphicsProfile::Mobile, GraphicsDetail::Low},
        Press{ControllerButton::Secondary, GraphicsProfile::Desktop, GraphicsDetail::High},
        Press{ControllerButton::Primary | ControllerButton::Secondary,
              GraphicsProfile::Desktop, GraphicsDetail::Low},
    };
    for (const auto& press : presses) {
        QuestGraphicsInput input;
        GraphicsQualityControl control(initial);
        PresentationStub backend{initial, GraphicsQualityTransitionStatus::Applied};
        SessionRunResult result(0);
        auto tracking = questTracking();
        const auto observe = [&](bool live = true) {
            const auto intent = observeQuestInput(input, tracking, live);
            if (intent.toggleDetail || intent.toggleProfile)
                (void)control.requestLatest(applyGraphicsQualityToggles(
                    control.requested(), intent.toggleDetail, intent.toggleProfile));
        };
        observe();
        tracking.leftController.buttons = press.buttons;
        observe();
        const auto requested = resolveGraphicsQuality(press.profile, press.detail);
        expect(control.hasPending() && control.snapshot().requestSerial == 1 &&
               sameGraphicsSelection(control.requested(), requested),
               "fresh Quest input did not queue the expected combined selection once");
        for (int sample = 0; sample < 8; ++sample) observe();
        tracking.leftControllerTracked = 0;
        observe();
        tracking.leftControllerTracked = 1;
        observe();
        observe(false); // replayed LiveXR button bits have no operator authority
        observe();
        input.reset(); // host suspension/reconstruction uses this same reset
        observe();
        expect(control.hasPending() && control.snapshot().requestSerial == 1 &&
               control.snapshot().effectiveGeneration == 1 &&
               sameGraphicsSelection(control.requested(), requested) &&
               sameGraphicsSelection(control.effective(), initial) && backend.calls == 0,
               "held/dropout/replay/reset changed pending intent or serviced the backend");

        const auto applied = serviceHostGraphicsQuality(control, backend, result);
        expect(applied && backend.calls == 1 && backend.assetReads == 1 &&
               !control.hasPending() && control.snapshot().appliedTransitions == 1 &&
               control.snapshot().effectiveGeneration == 2 &&
               sameGraphicsSelection(control.effective(), requested),
               "explicit service did not apply the admitted Quest intent exactly once");
        observe();
        expect(!serviceHostGraphicsQuality(control, backend, result) && backend.calls == 1 &&
               control.snapshot().requestSerial == 1 && !result.hostFailure &&
               result.terminationReason == SessionTerminationReason::WindowClosed &&
               result.acceptedStepCadenceStats.frames() == 0,
               "held input after service rebuilt again or changed durable session facts");
    }
}

void checkReentrantReconciliation() {
    using namespace mdojo;
    const auto bloom = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High);
    const auto halo = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High,
                                             GlowMode::ModeledHalo);
    GraphicsQualityControl control(bloom);
    expect(control.requestLatest(halo), "glow-only request was swallowed");
    const auto outer = control.service([&](ResolvedGraphicsQuality requested) {
        expect(control.requestLatest(bloom), "callback return-to-old intent was discarded");
        return receipt(GraphicsQualityTransitionStatus::Applied, requested, requested);
    });
    expect(outer && control.hasPending() && control.effective().glow == GlowMode::ModeledHalo &&
           control.requested().glow == GlowMode::ScreenSpaceBloom,
           "accepted outer result erased a reentrant return-to-old request");
    const auto back = control.service([](ResolvedGraphicsQuality requested) {
        return receipt(GraphicsQualityTransitionStatus::Applied, requested, requested);
    });
    expect(back && !control.hasPending() && control.snapshot().effectiveGeneration == 3,
           "reentrant return-to-old request was not serviced exactly once");

    GraphicsQualityControl duplicate(bloom);
    expect(duplicate.requestLatest(halo), "duplicate reconciliation setup failed");
    const auto applied = duplicate.service([&](ResolvedGraphicsQuality requested) {
        // This arrives after the serviced request was consumed; the old
        // effective state alone would incorrectly schedule a second rebuild.
        expect(duplicate.requestLatest(halo), "in-service duplicate intent was lost");
        return receipt(GraphicsQualityTransitionStatus::Applied, requested, requested);
    });
    expect(applied && !duplicate.hasPending() && duplicate.snapshot().effectiveGeneration == 2,
           "already-adopted reentrant intent scheduled a redundant generation");
}

} // namespace

int main() {
    using namespace mdojo;
    const std::array selections{
        resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::Low),
        resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High),
        resolveGraphicsQuality(GraphicsProfile::Desktop, GraphicsDetail::Low),
        resolveGraphicsQuality(GraphicsProfile::Desktop, GraphicsDetail::High),
    };
    for (std::size_t i = 0; i < selections.size(); ++i) {
        checkQueue(selections[i], selections[(i + 1) % selections.size()],
                   selections[(i + 2) % selections.size()]);
        checkHostService(selections[i], selections[(i + 1) % selections.size()]);
    }
    checkQuestInputEdges();
    checkQuestInputEligibility();
    checkQuestInputQueue();
    checkReentrantReconciliation();
    {
        // GlowMode: the default is unchanged; halo opts Mobile into direct-forward.
        const auto def = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High);
        expect(kDefaultMobileGlowMode == GlowMode::ScreenSpaceBloom &&
                   def.glow == GlowMode::ScreenSpaceBloom && def.rendererFeatures.bloom,
               "default mobile glow must stay screen-space bloom");
        const auto defRenderer = resolveRendererQuality(def);
        expect(defRenderer.presentationPath == mgfx::PresentationPath::HdrComposite &&
                   defRenderer.bloomEnabled,
               "default mobile renderer request must stay HdrComposite with bloom");

        const auto halo = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High,
                                                 GlowMode::ModeledHalo);
        const auto haloRenderer = resolveRendererQuality(halo);
        expect(!halo.rendererFeatures.bloom && !haloRenderer.bloomEnabled &&
                   haloRenderer.presentationPath == mgfx::PresentationPath::DirectForward &&
                   haloRenderer.directForwardSamples == 2u && haloRenderer.antialiasingFXAA,
               "halo requests direct2 while retaining FXAA fallback intent");
        const auto fallback = mgfx::resolvePresentationPathPlan(haloRenderer);
        expect(!fallback.directForward() && fallback.downgraded && fallback.fxaa &&
                   fallback.blocker == mgfx::DirectForwardBlocker::GraphUnavailable,
               "unintegrated direct graph must retain explicit composite fallback");
        expect(!sameGraphicsSelection(def, halo), "glow intent missing from selection equality");
        checkQueue(def, halo, selections[0]);
        checkHostService(def, halo);
        auto drawBudget = def;
        ++drawBudget.content.maxDrawItemsPerFrame;
        auto cullBudget = def;
        ++cullBudget.content.maxCullingDrawsPerFrame;
        expect(!sameGraphicsSelection(def, drawBudget) && !sameGraphicsSelection(def, cullBudget),
               "construction budget request was treated as unchanged");
        checkQueue(def, drawBudget, cullBudget);
        expect(!halo.scene.meleeGlowBloomEnabled || halo.rendererFeatures.bloom,
               "melee glow bloom must follow the bloom flag");

        const auto haloLow = resolveRendererQuality(resolveGraphicsQuality(
            GraphicsProfile::Mobile, GraphicsDetail::Low, GlowMode::ModeledHalo));
        expect(haloLow.presentationPath == mgfx::PresentationPath::DirectForward &&
                   haloLow.directForwardSamples == 1u,
               "low halo request must be direct-forward at 1x");

        const auto desktop = resolveRendererQuality(resolveGraphicsQuality(
            GraphicsProfile::Desktop, GraphicsDetail::High, GlowMode::ModeledHalo));
        expect(desktop.presentationPath == mgfx::PresentationPath::HdrComposite,
               "desktop must never request direct-forward");

        GlowMode parsed{};
        expect(parseGlowMode("halo", parsed) && parsed == GlowMode::ModeledHalo &&
                   parseGlowMode("bloom", parsed) && parsed == GlowMode::ScreenSpaceBloom &&
                   !parseGlowMode("x", parsed),
               "glow mode parsing mismatch");
    }
    std::printf("graphics_quality_control_contract: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
