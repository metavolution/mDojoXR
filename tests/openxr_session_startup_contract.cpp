// Link the actual tracking-only provider to fake native entry points. No loader,
// GPU, graphics session or copied initialization implementation participates.
#include "xr/OpenXRSession.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <initializer_list>

#ifndef MDOJO_HAS_OPENXR
#error This contract must exercise the native tracking-only provider.
#endif
#define XR_USE_TIMESPEC 1
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include "mgfx/vk/XRSpaceTracking.h"

namespace {

enum class Stage {
    None, ExtensionCount, ExtensionValues, Instance, TimeProc, System, Session,
    LocalSpace, ViewSpace, LeftPath, RightPath, ActionSet, Pose, Trigger, Grip,
    Thumbstick, Primary, Secondary, Menu, Attach, LeftSpace, RightSpace,
};

enum class Kind { Instance, Session, ActionSet, Action, Space };

struct Handle {
    Kind kind{};
    std::uintptr_t parent = 0;
    bool pendingRelease = false;
    Stage role = Stage::None;
};

constexpr XrSpaceLocationFlags kTrackedLocation =
    XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT |
    XR_SPACE_LOCATION_POSITION_TRACKED_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;

struct FakeRuntime {
    Stage failure = Stage::None;
    bool failureReached = false;
    bool omitHeadless = false;
    bool omitTime = false;
    bool overCount = false;
    bool nullProc = false;
    bool rejectSuggestions = false;
    bool failFirstDestroy = false;
    bool destroyFailed = false;
    const mdojo::OpenXRSession* candidate = nullptr;
    std::array<Handle, 64> handles{};
    std::uintptr_t nextHandle = 1;
    XrSession session = XR_NULL_HANDLE;
    XrSessionState pendingState = XR_SESSION_STATE_UNKNOWN;
    int startupCalls = 0;
    int destroyCalls = 0;
    int suggestions = 0;
    int polls = 0;
    XrPath nextPath = 3;
    std::array<XrEventDataBuffer, 16> events{};
    std::size_t eventRead = 0;
    std::size_t eventCount = 0;
    bool allowSampling = false;
    bool nativeBegun = false;
    mdojo::OpenXRFailureStage sampleFailure = mdojo::OpenXRFailureStage::None;
    int failureHand = -1;
    XrTime sampleTime = 100;
    int beginCalls = 0;
    int endCalls = 0;
    int locations = 0;
    std::array<XrSpaceLocationFlags, 3> locationFlags{kTrackedLocation, kTrackedLocation, kTrackedLocation};
} fake;

int checks = 0;
int failures = 0;
const char* caseName = "startup";

void expect(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        ++failures;
        std::fprintf(stderr, "FAIL [%s]: %s\n", caseName, message);
    }
}

bool reject(Stage stage) {
    ++fake.startupCalls;
    expect(fake.candidate && !fake.candidate->running() &&
               fake.candidate->continuityGeneration() == 0,
           "a partial candidate became publicly active");
    if (fake.failure == stage) {
        fake.failureReached = true;
        return true;
    }
    return false;
}

template <typename T>
bool rejectCreation(Stage stage, T* output) {
    if (!reject(stage)) return false;
    // Error outputs are undefined by OpenXR. This value was never acquired:
    // rollback must not promote it to a native owner or try to destroy it.
    *output = reinterpret_cast<T>(std::uintptr_t{0x10000});
    return true;
}

template <typename T>
T acquire(Kind kind, std::uintptr_t parent = 0) {
    if (fake.nextHandle >= fake.handles.size()) {
        expect(false, "fake handle ledger exhausted");
        return XR_NULL_HANDLE;
    }
    const auto id = fake.nextHandle++;
    fake.handles[id] = {kind, parent, true};
    return reinterpret_cast<T>(id);
}

template <typename T>
std::uintptr_t idOf(T handle) { return reinterpret_cast<std::uintptr_t>(handle); }

template <typename T>
void queueEvent(const T& event) {
    static_assert(sizeof(T) <= sizeof(XrEventDataBuffer));
    if (fake.eventCount == fake.events.size()) {
        expect(false, "fake event queue exhausted");
        return;
    }
    std::memcpy(&fake.events[fake.eventCount++], &event, sizeof(event));
}

void queueState(XrSessionState state, XrSession session) {
    XrEventDataSessionStateChanged event{};
    event.type = XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED;
    event.session = session;
    event.state = state;
    queueEvent(event);
}

void queueOrigin(XrTime time, XrSession session,
                 XrReferenceSpaceType type = XR_REFERENCE_SPACE_TYPE_LOCAL) {
    XrEventDataReferenceSpaceChangePending event{};
    event.type = XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING;
    event.session = session;
    event.referenceSpaceType = type;
    event.changeTime = time;
    // An unknown origin transform must still break continuity at its deadline.
    event.poseValid = XR_FALSE;
    queueEvent(event);
}

XrResult sampleResult(mdojo::OpenXRFailureStage stage, int hand = -1) {
    expect(fake.allowSampling, "startup-only fixture unexpectedly sampled native state");
    if (fake.sampleFailure == stage && (fake.failureHand < 0 || fake.failureHand == hand)) {
        return XR_ERROR_RUNTIME_FAILURE;
    }
    return XR_SUCCESS;
}

bool emptyLedger() {
    for (const auto& handle : fake.handles) {
        if (handle.pendingRelease) return false;
    }
    return true;
}

XrResult release(std::uintptr_t id, Kind kind) {
    ++fake.destroyCalls;
    if (id == 0 || id >= fake.nextHandle) {
        expect(false, "destroyed an unacquired handle");
        return XR_ERROR_HANDLE_INVALID;
    }
    auto& handle = fake.handles[id];
    expect(handle.kind == kind && handle.pendingRelease, "wrong-kind or duplicate destruction");
    for (std::uintptr_t child = 1; child < fake.nextHandle; ++child) {
        auto& dependent = fake.handles[child];
        if (!dependent.pendingRelease) continue;
        if (kind == Kind::ActionSet && dependent.kind == Kind::Action && dependent.parent == id) {
            // Action-set destruction owns its actions; no xrDestroyAction loop.
            dependent.pendingRelease = false;
        } else {
            expect(dependent.parent != id, "destroyed a parent before its dependents");
            if (kind == Kind::Instance) expect(child == id, "instance retired before a native owner");
            if (kind == Kind::ActionSet && dependent.kind == Kind::Space) {
                expect(false, "action set retired before action spaces");
            }
        }
    }
    // Ledger entries record release attempts. A destruction error cannot prove
    // that a real runtime released a resource; it must not stop later attempts.
    handle.pendingRelease = false;
    if (fake.failFirstDestroy && !fake.destroyFailed) {
        fake.destroyFailed = true;
        return XR_ERROR_RUNTIME_FAILURE;
    }
    return XR_SUCCESS;
}

void expectEmpty(mdojo::OpenXRSession& provider) {
    expect(!provider.running(), "failed/retired provider still reports running");
    expect(provider.continuityGeneration() == 0, "empty provider retained acquisition identity");
    const int polls = fake.polls;
    mdojo::XRSample out;
    out.headTracked = true;
    out.sourceTimestampNs = 123;
    const auto result = provider.sample(out);
    expect(result.status == mdojo::OpenXRSampleStatus::SessionEnded &&
               result.failureStage == mdojo::OpenXRFailureStage::None && result.nativeResult == 0 &&
               !out.headTracked && out.sourceTimestampNs == 0 && fake.polls == polls,
           "empty provider sampled native state or retained a stale observation");
    expect(emptyLedger(), "native ownership remained after failed startup/retirement");
}

void checkRequiredFailures() {
    struct FailureCase { Stage stage; const char* name; };
    constexpr FailureCase cases[] = {
        {Stage::ExtensionCount, "extension count"}, {Stage::ExtensionValues, "extension values"},
        {Stage::Instance, "instance"}, {Stage::TimeProc, "time procedure"}, {Stage::System, "system"},
        {Stage::Session, "session"}, {Stage::LocalSpace, "LOCAL space"}, {Stage::ViewSpace, "VIEW space"},
        {Stage::LeftPath, "left hand path"}, {Stage::RightPath, "right hand path"},
        {Stage::ActionSet, "action set"}, {Stage::Pose, "pose action"}, {Stage::Trigger, "trigger action"},
        {Stage::Grip, "grip action"}, {Stage::Thumbstick, "thumbstick action"},
        {Stage::Primary, "primary action"}, {Stage::Secondary, "secondary action"}, {Stage::Menu, "menu action"},
        {Stage::Attach, "attach action set"}, {Stage::LeftSpace, "left action space"},
        {Stage::RightSpace, "right action space"},
    };
    for (const auto& entry : cases) {
        caseName = entry.name;
        fake = {};
        {
            mdojo::OpenXRSession provider;
            fake.candidate = &provider;
            fake.failure = entry.stage;
            expect(!provider.initialize() && fake.failureReached, "required failure did not reject startup");
            expectEmpty(provider);
            const int retired = fake.destroyCalls;
            provider.shutdown();
            provider.shutdown();
            expect(fake.destroyCalls == retired, "repeated shutdown retried a retired owner");

            fake.failure = Stage::None;
            fake.failureReached = false;
            expect(provider.initialize() && provider.running(), "explicit retry did not acquire a fresh provider");
            const auto acquired = fake.nextHandle;
            const int calls = fake.startupCalls;
            expect(provider.initialize() && fake.nextHandle == acquired && fake.startupCalls == calls,
                   "repeated active initialize acquired another provider");
        }
        expect(emptyLedger(), "provider destructor left native ownership behind");
    }
}

void checkAdmissionAndOptionalBindings() {
    for (int mode = 0; mode < 5; ++mode) {
        caseName = "required capability admission";
        fake = {};
        fake.omitHeadless = mode == 0;
        fake.omitTime = mode == 1;
        fake.overCount = mode == 2;
        fake.nullProc = mode == 3;
        fake.rejectSuggestions = mode == 4;
        mdojo::OpenXRSession provider;
        fake.candidate = &provider;
        const bool optionalFailure = mode == 4;
        expect(provider.initialize() == optionalFailure, "capability/optional-binding policy changed");
        if (optionalFailure) {
            expect(provider.running() && fake.suggestions == 2, "optional suggestions blocked complete startup");
            mdojo::XRSample out;
            expect(provider.sample(out).status == mdojo::OpenXRSampleStatus::TemporarilyUnavailable,
                   "created but unbegun session must remain temporarily unavailable");
        }
        provider.shutdown();
        expectEmpty(provider);
    }
}

void checkRetirementAndReinitialize() {
    caseName = "ended owner replacement";
    fake = {};
    mdojo::OpenXRSession provider;
    fake.candidate = &provider;
    expect(provider.initialize(), "initial provider creation failed");
    const auto oldSession = idOf(fake.session);
    fake.pendingState = XR_SESSION_STATE_EXITING;
    mdojo::XRSample out;
    expect(provider.sample(out).status == mdojo::OpenXRSampleStatus::SessionEnded && !provider.running(),
           "EXITING did not end the provider");
    expect(provider.initialize() && !fake.handles[oldSession].pendingRelease &&
               idOf(fake.session) != oldSession, "explicit retry reused an ended native session");
    provider.shutdown();
    expectEmpty(provider);

    caseName = "best-effort destruction";
    fake = {};
    fake.candidate = &provider;
    expect(provider.initialize(), "cleanup fixture did not initialize");
    fake.failFirstDestroy = true;
    provider.shutdown();
    expect(fake.destroyFailed && fake.destroyCalls == 7 && emptyLedger(),
           "a destruction failure prevented remaining release attempts");
    const int attempted = fake.destroyCalls;
    provider.shutdown();
    expect(fake.destroyCalls == attempted, "shutdown repeated a failed native destruction");
    expectEmpty(provider);
}

void checkSessionEventOwnership() {
    const auto foreign = reinterpret_cast<XrSession>(std::uintptr_t{0x20000});
    constexpr XrSessionState states[] = {XR_SESSION_STATE_READY, XR_SESSION_STATE_STOPPING,
                                       XR_SESSION_STATE_EXITING, XR_SESSION_STATE_LOSS_PENDING};
    for (const bool begun : {false, true}) {
        for (const auto state : states) {
            caseName = "foreign session event";
            fake = {};
            mdojo::OpenXRSession provider;
            fake.candidate = &provider;
            fake.allowSampling = true;
            expect(provider.initialize(), "session-event fixture failed startup");
            mdojo::XRSample out;
            if (begun) {
                queueState(XR_SESSION_STATE_READY, fake.session);
                expect(provider.sample(out).sampled(), "own READY did not begin sampling");
            }
            const int begins = fake.beginCalls, ends = fake.endCalls;
            queueState(state, foreign);
            const auto result = provider.sample(out);
            expect(result.status == (begun ? mdojo::OpenXRSampleStatus::Sampled
                                         : mdojo::OpenXRSampleStatus::TemporarilyUnavailable) &&
                       provider.running() && fake.beginCalls == begins && fake.endCalls == ends,
                   "another session's lifecycle event changed this provider");
            provider.shutdown();
            expectEmpty(provider);
        }
    }
}

void checkNativeRecenterTiming() {
    caseName = "native LOCAL recenter timing";
    fake = {};
    mdojo::OpenXRSession provider;
    fake.candidate = &provider;
    fake.allowSampling = true;
    expect(provider.initialize(), "recenter fixture failed startup");
    const auto foreign = reinterpret_cast<XrSession>(std::uintptr_t{0x20000});
    queueState(XR_SESSION_STATE_READY, fake.session);
    queueOrigin(50, foreign);
    queueOrigin(50, fake.session, XR_REFERENCE_SPACE_TYPE_VIEW);
    queueOrigin(50, fake.session, XR_REFERENCE_SPACE_TYPE_STAGE);
    fake.sampleTime = 100;
    mdojo::XRSample out;
    expect(provider.sample(out).sampled() && provider.continuityGeneration() == 0,
           "unrelated origin changes reached canonical acquisition identity");
    queueOrigin(200, fake.session);
    fake.sampleTime = 199;
    fake.locations = 0;
    expect(provider.sample(out).sampled() && provider.continuityGeneration() == 0 &&
               out.sourceTimestampNs == 199 && fake.locations == 3,
           "event polling consumed a future deadline before pose-location time");
    fake.sampleTime = 200;
    fake.locations = 0;
    expect(provider.sample(out).sampled() && provider.continuityGeneration() == 1 &&
               out.sourceTimestampNs == 200 && fake.locations == 3 && out.headTracked &&
               out.leftTracked && out.rightTracked && out.head.position[1] == 1.5f &&
               out.rightState.trigger == 0.75f && out.rightSecondaryAvailable,
           "successful deadline crossing lost identity or source evidence");
    expect(provider.sample(out).sampled() && provider.continuityGeneration() == 1,
           "the same successful native timestamp consumed a deadline twice");
    provider.shutdown();
    expectEmpty(provider);
}

void checkTrackedPoseFlags() {
    caseName = "canonical tracked pose flags";
    fake = {};
    mdojo::OpenXRSession provider;
    fake.candidate = &provider;
    fake.allowSampling = true;
    expect(provider.initialize(), "tracking flags fixture failed startup");
    queueState(XR_SESSION_STATE_READY, fake.session);
    constexpr std::array<XrSpaceLocationFlags, 4> bits{
        XR_SPACE_LOCATION_POSITION_VALID_BIT, XR_SPACE_LOCATION_ORIENTATION_VALID_BIT,
        XR_SPACE_LOCATION_POSITION_TRACKED_BIT, XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT};
    for (unsigned mask = 0; mask < 16; ++mask) {
        XrSpaceLocationFlags flags = 0;
        for (unsigned bit = 0; bit < bits.size(); ++bit)
            if (mask & (1u << bit)) flags |= bits[bit];
        const bool tracked = mask == 15;
        expect(mgfx::vk::isFullyTrackedSpacePose(flags) == tracked,
               "flag predicate accepted an incomplete pose or rejected a tracked pose");
        expect(mgfx::vk::isFullyTrackedSpacePose(flags | XrSpaceLocationFlags{0x1000}) == tracked,
               "unrelated flags changed tracking classification");
        for (std::size_t changed = 0; changed < fake.locationFlags.size(); ++changed) {
            fake.locationFlags = {kTrackedLocation, kTrackedLocation, kTrackedLocation};
            fake.locationFlags[changed] = flags;
            mdojo::XRSample out;
            expect(provider.sample(out).sampled(), "native pose sample failed");
            const bool observed[] = {out.headTracked, out.leftTracked, out.rightTracked};
            for (std::size_t index = 0; index < 3; ++index)
                expect(observed[index] == (index == changed ? tracked : true),
                       "head or controller tracking did not reflect its own pose flags");
        }
    }
    provider.shutdown();
    expectEmpty(provider);
}

void checkSampleFailurePreservesPendingOrigin() {
    using mdojo::OpenXRFailureStage;
    constexpr OpenXRFailureStage stages[] = {
        OpenXRFailureStage::ConvertTime, OpenXRFailureStage::SyncActions,
        OpenXRFailureStage::LocateHead, OpenXRFailureStage::LocateLeftHand,
        OpenXRFailureStage::LocateRightHand, OpenXRFailureStage::ReadTrigger,
        OpenXRFailureStage::ReadGrip, OpenXRFailureStage::ReadThumbstick,
        OpenXRFailureStage::ReadPrimary, OpenXRFailureStage::ReadSecondary,
        OpenXRFailureStage::ReadMenu,
    };
    for (const auto stage : stages) {
        // Action-stage failures must be exercised after both left- and
        // right-hand work: a late failure must not publish partial identity.
        const bool action = stage >= OpenXRFailureStage::ReadTrigger;
        for (int hand = 0; hand < (action ? 2 : 1); ++hand) {
            caseName = mdojo::openXRFailureStageName(stage);
            fake = {};
            mdojo::OpenXRSession provider;
            fake.candidate = &provider;
            fake.allowSampling = true;
            expect(provider.initialize(), "sample-failure fixture failed startup");
            queueState(XR_SESSION_STATE_READY, fake.session);
            mdojo::XRSample out;
            fake.sampleTime = 99;
            expect(provider.sample(out).sampled(), "sample-failure fixture did not begin");
            queueOrigin(100, fake.session);
            fake.sampleTime = 100;
            fake.sampleFailure = stage;
            fake.failureHand = action ? hand : -1;
            const auto failed = provider.sample(out);
            expect(failed.status == mdojo::OpenXRSampleStatus::Failure &&
                       failed.failureStage == stage && failed.nativeResult == XR_ERROR_RUNTIME_FAILURE &&
                       provider.continuityGeneration() == 0,
                   "failed native channel consumed the origin or lost failure provenance");
            fake.sampleFailure = OpenXRFailureStage::None;
            fake.sampleTime = 101;
            expect(provider.sample(out).sampled() && provider.continuityGeneration() == 1 &&
                       out.sourceTimestampNs == 101, "successful retry lost a pending acquisition boundary");
            expect(provider.sample(out).sampled() && provider.continuityGeneration() == 1,
                   "retry published the same acquisition boundary twice");
            provider.shutdown();
            expectEmpty(provider);
        }
    }
}

void checkFailedEndStopsSampling() {
    caseName = "failed end transitions to not-running";
    fake = {};
    mdojo::OpenXRSession provider;
    fake.candidate = &provider;
    fake.allowSampling = true;
    expect(provider.initialize(), "end fixture failed startup");
    queueState(XR_SESSION_STATE_READY, fake.session);
    mdojo::XRSample out;
    expect(provider.sample(out).sampled(), "end fixture did not begin");
    fake.sampleFailure = mdojo::OpenXRFailureStage::EndSession;
    queueState(XR_SESSION_STATE_STOPPING, fake.session);
    const auto ended = provider.sample(out);
    expect(ended.status == mdojo::OpenXRSampleStatus::Failure &&
               ended.failureStage == mdojo::OpenXRFailureStage::EndSession &&
               ended.nativeResult == XR_ERROR_RUNTIME_FAILURE, "end failure lost its typed result");
    fake.sampleFailure = mdojo::OpenXRFailureStage::None;
    const int locations = fake.locations;
    expect(provider.sample(out).status == mdojo::OpenXRSampleStatus::TemporarilyUnavailable &&
               fake.locations == locations, "provider sampled after native EndSession stopped it");
    queueState(XR_SESSION_STATE_READY, fake.session);
    expect(provider.sample(out).sampled() && fake.beginCalls == 2,
           "a later own READY could not restart the stopped session");
    provider.shutdown();
    expectEmpty(provider);
}

XRAPI_ATTR XrResult XRAPI_CALL convertTime(XrInstance, const timespec*, XrTime* time) {
    *time = fake.sampleTime;
    return sampleResult(mdojo::OpenXRFailureStage::ConvertTime);
}

} // namespace

extern "C" {

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateInstanceExtensionProperties(
    const char*, std::uint32_t capacity, std::uint32_t* count, XrExtensionProperties* properties) {
    if (reject(properties ? Stage::ExtensionValues : Stage::ExtensionCount)) return XR_ERROR_RUNTIME_FAILURE;
    *count = 2;
    if (properties) {
        if (capacity < 2) return XR_ERROR_SIZE_INSUFFICIENT;
        std::snprintf(properties[0].extensionName, sizeof(properties[0].extensionName), "%s",
                      fake.omitHeadless ? "unrelated.extension" : XR_MND_HEADLESS_EXTENSION_NAME);
        std::snprintf(properties[1].extensionName, sizeof(properties[1].extensionName), "%s",
                      fake.omitTime ? "unrelated.extension" : XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME);
        if (fake.overCount) *count = capacity + 1;
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateInstance(const XrInstanceCreateInfo*, XrInstance* instance) {
    if (rejectCreation(Stage::Instance, instance)) return XR_ERROR_RUNTIME_FAILURE;
    *instance = acquire<XrInstance>(Kind::Instance);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetInstanceProcAddr(XrInstance, const char* name, PFN_xrVoidFunction* function) {
    if (reject(Stage::TimeProc)) return XR_ERROR_RUNTIME_FAILURE;
    expect(std::strcmp(name, "xrConvertTimespecTimeToTimeKHR") == 0, "unexpected native procedure request");
    *function = fake.nullProc ? nullptr : reinterpret_cast<PFN_xrVoidFunction>(&convertTime);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetSystem(XrInstance, const XrSystemGetInfo*, XrSystemId* system) {
    if (reject(Stage::System)) return XR_ERROR_RUNTIME_FAILURE;
    *system = 1;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateSession(XrInstance instance, const XrSessionCreateInfo* info, XrSession* session) {
    if (rejectCreation(Stage::Session, session)) return XR_ERROR_RUNTIME_FAILURE;
    expect(info->next == nullptr, "tracking-only provider requested a graphics binding");
    fake.session = *session = acquire<XrSession>(Kind::Session, idOf(instance));
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateReferenceSpace(
    XrSession session, const XrReferenceSpaceCreateInfo* info, XrSpace* space) {
    const Stage stage = info->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_LOCAL ? Stage::LocalSpace : Stage::ViewSpace;
    if (rejectCreation(stage, space)) return XR_ERROR_RUNTIME_FAILURE;
    *space = acquire<XrSpace>(Kind::Space, idOf(session));
    fake.handles[idOf(*space)].role = stage;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrStringToPath(XrInstance, const char* name, XrPath* path) {
    if (std::strcmp(name, "/user/hand/left") == 0) {
        if (reject(Stage::LeftPath)) return XR_ERROR_PATH_INVALID;
        *path = 1;
    } else if (std::strcmp(name, "/user/hand/right") == 0) {
        if (reject(Stage::RightPath)) return XR_ERROR_PATH_INVALID;
        *path = 2;
    } else {
        *path = fake.nextPath++;
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateActionSet(
    XrInstance instance, const XrActionSetCreateInfo*, XrActionSet* actionSet) {
    if (rejectCreation(Stage::ActionSet, actionSet)) return XR_ERROR_RUNTIME_FAILURE;
    *actionSet = acquire<XrActionSet>(Kind::ActionSet, idOf(instance));
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateAction(XrActionSet actionSet, const XrActionCreateInfo* info, XrAction* action) {
    struct ActionStage { const char* name; Stage stage; };
    constexpr ActionStage stages[] = {{"hand_pose", Stage::Pose}, {"trigger", Stage::Trigger},
        {"grip", Stage::Grip}, {"thumbstick", Stage::Thumbstick}, {"primary", Stage::Primary},
        {"secondary", Stage::Secondary}, {"menu", Stage::Menu}};
    for (const auto& entry : stages) {
        if (std::strcmp(info->actionName, entry.name) != 0) continue;
        if (rejectCreation(entry.stage, action)) return XR_ERROR_RUNTIME_FAILURE;
        *action = acquire<XrAction>(Kind::Action, idOf(actionSet));
        fake.handles[idOf(*action)].role = entry.stage;
        return XR_SUCCESS;
    }
    expect(false, "unexpected action recipe");
    return XR_ERROR_VALIDATION_FAILURE;
}

XRAPI_ATTR XrResult XRAPI_CALL xrSuggestInteractionProfileBindings(XrInstance, const XrInteractionProfileSuggestedBinding*) {
    ++fake.suggestions;
    return fake.rejectSuggestions ? XR_ERROR_PATH_UNSUPPORTED : XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrAttachSessionActionSets(XrSession, const XrSessionActionSetsAttachInfo*) {
    return reject(Stage::Attach) ? XR_ERROR_RUNTIME_FAILURE : XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateActionSpace(XrSession session, const XrActionSpaceCreateInfo* info, XrSpace* space) {
    if (rejectCreation(info->subactionPath == 1 ? Stage::LeftSpace : Stage::RightSpace, space)) return XR_ERROR_RUNTIME_FAILURE;
    *space = acquire<XrSpace>(Kind::Space, idOf(session));
    fake.handles[idOf(*space)].role = info->subactionPath == 1 ? Stage::LeftSpace : Stage::RightSpace;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrDestroySpace(XrSpace space) { return release(idOf(space), Kind::Space); }
XRAPI_ATTR XrResult XRAPI_CALL xrDestroySession(XrSession session) { return release(idOf(session), Kind::Session); }
XRAPI_ATTR XrResult XRAPI_CALL xrDestroyActionSet(XrActionSet actionSet) { return release(idOf(actionSet), Kind::ActionSet); }
XRAPI_ATTR XrResult XRAPI_CALL xrDestroyInstance(XrInstance instance) { return release(idOf(instance), Kind::Instance); }

XRAPI_ATTR XrResult XRAPI_CALL xrPollEvent(XrInstance, XrEventDataBuffer* event) {
    ++fake.polls;
    expect(event->type == XR_TYPE_EVENT_DATA_BUFFER && event->next == nullptr,
           "event buffer was not reset before polling");
    if (fake.eventRead < fake.eventCount) {
        *event = fake.events[fake.eventRead++];
        return XR_SUCCESS;
    }
    if (fake.pendingState == XR_SESSION_STATE_UNKNOWN) return XR_EVENT_UNAVAILABLE;
    XrEventDataSessionStateChanged change{};
    change.type = XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED;
    change.session = fake.session;
    change.state = fake.pendingState;
    std::memcpy(event, &change, sizeof(change));
    fake.pendingState = XR_SESSION_STATE_UNKNOWN;
    return XR_SUCCESS;
}

// Deterministic reads exercise the production sample transaction without
// pretending to prove actual tracking/display behavior.
XRAPI_ATTR XrResult XRAPI_CALL xrBeginSession(XrSession session, const XrSessionBeginInfo*) {
    ++fake.beginCalls;
    expect(session == fake.session, "began a session this provider does not own");
    const auto result = sampleResult(mdojo::OpenXRFailureStage::BeginSession);
    if (XR_SUCCEEDED(result)) fake.nativeBegun = true;
    return result;
}
XRAPI_ATTR XrResult XRAPI_CALL xrEndSession(XrSession) {
    ++fake.endCalls;
    // OpenXR specifies that EndSession stops it even when returning an error.
    fake.nativeBegun = false;
    return sampleResult(mdojo::OpenXRFailureStage::EndSession);
}
XRAPI_ATTR XrResult XRAPI_CALL xrSyncActions(XrSession, const XrActionsSyncInfo*) {
    expect(fake.nativeBegun, "synchronized actions on a non-running session");
    return sampleResult(mdojo::OpenXRFailureStage::SyncActions);
}
XRAPI_ATTR XrResult XRAPI_CALL xrLocateSpace(XrSpace space, XrSpace base, XrTime time, XrSpaceLocation* location) {
    ++fake.locations;
    expect(time == fake.sampleTime && fake.handles[idOf(base)].role == Stage::LocalSpace,
           "pose location did not use the converted time and LOCAL reference space");
    const Stage role = fake.handles[idOf(space)].role;
    const auto stage = role == Stage::ViewSpace ? mdojo::OpenXRFailureStage::LocateHead :
        role == Stage::LeftSpace ? mdojo::OpenXRFailureStage::LocateLeftHand : mdojo::OpenXRFailureStage::LocateRightHand;
    const auto result = sampleResult(stage);
    if (XR_SUCCEEDED(result)) {
        const std::size_t index = role == Stage::ViewSpace ? 0u : role == Stage::LeftSpace ? 1u : 2u;
        location->locationFlags = fake.locationFlags[index];
        location->pose.orientation.w = 1.0f;
        location->pose.position.y = 1.5f;
    }
    return result;
}
XRAPI_ATTR XrResult XRAPI_CALL xrGetActionStateFloat(XrSession, const XrActionStateGetInfo* info, XrActionStateFloat* state) {
    const bool trigger = fake.handles[idOf(info->action)].role == Stage::Trigger;
    state->isActive = XR_TRUE;
    state->currentState = trigger ? 0.75f : 0.5f;
    return sampleResult(trigger ? mdojo::OpenXRFailureStage::ReadTrigger : mdojo::OpenXRFailureStage::ReadGrip,
                        info->subactionPath == 1 ? 0 : 1);
}
XRAPI_ATTR XrResult XRAPI_CALL xrGetActionStateVector2f(XrSession, const XrActionStateGetInfo* info, XrActionStateVector2f* state) {
    state->isActive = XR_TRUE;
    state->currentState = {0.25f, -0.5f};
    return sampleResult(mdojo::OpenXRFailureStage::ReadThumbstick, info->subactionPath == 1 ? 0 : 1);
}
XRAPI_ATTR XrResult XRAPI_CALL xrGetActionStateBoolean(XrSession, const XrActionStateGetInfo* info, XrActionStateBoolean* state) {
    const Stage role = fake.handles[idOf(info->action)].role;
    state->isActive = XR_TRUE;
    state->currentState = role == Stage::Secondary ? XR_TRUE : XR_FALSE;
    const auto stage = role == Stage::Primary ? mdojo::OpenXRFailureStage::ReadPrimary :
        role == Stage::Secondary ? mdojo::OpenXRFailureStage::ReadSecondary : mdojo::OpenXRFailureStage::ReadMenu;
    return sampleResult(stage, info->subactionPath == 1 ? 0 : 1);
}

} // extern "C"

int main() {
    checkRequiredFailures();
    checkAdmissionAndOptionalBindings();
    checkRetirementAndReinitialize();
    checkSessionEventOwnership();
    checkNativeRecenterTiming();
    checkTrackedPoseFlags();
    checkSampleFailurePreservesPendingOrigin();
    checkFailedEndStopsSampling();
    std::printf("OpenXR tracking-only startup/sampling contract: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
