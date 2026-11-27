#include "xr/OpenXRSession.h"

#include <cstdio>

#ifdef MDOJO_HAS_OPENXR

#include <cstring>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

#include "mgfx/vk/XRReferenceSpaceContinuity.h"
#include "mgfx/vk/XRSpaceTracking.h"

#define XR_USE_TIMESPEC 1
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

// Action-set recipe mined from MeTaDoJoXR src/core/SessionManagerInput.cpp,
// reduced to the v1 channel set: hand poses, trigger, grip, thumbstick,
// primary/secondary/menu buttons.

namespace mdojo {

namespace {

constexpr int kLeft  = 0;
constexpr int kRight = 1;

bool xrOk(XrResult r, const char* what) {
    if (XR_SUCCEEDED(r)) return true;
    std::fprintf(stderr, "[mdojoxr::xr] %s failed: %d\n", what, static_cast<int>(r));
    return false;
}

TrackingPose toTrackingPose(const XrPosef& p) {
    TrackingPose out;
    out.position[0] = p.position.x;
    out.position[1] = p.position.y;
    out.position[2] = p.position.z;
    out.orientation[0] = p.orientation.x;
    out.orientation[1] = p.orientation.y;
    out.orientation[2] = p.orientation.z;
    out.orientation[3] = p.orientation.w;
    return out;
}

}  // namespace

struct OpenXRSession::Impl {
    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    XrInstance instance = XR_NULL_HANDLE;
    XrSystemId systemId = XR_NULL_SYSTEM_ID;
    XrSession  session  = XR_NULL_HANDLE;
    XrSessionState state = XR_SESSION_STATE_UNKNOWN;
    bool sessionBegun = false;

    XrSpace refSpace  = XR_NULL_HANDLE;   // LOCAL
    XrSpace viewSpace = XR_NULL_HANDLE;   // head
    mgfx::vk::XRReferenceSpaceContinuity referenceSpaceContinuity{};

    XrActionSet actionSet = XR_NULL_HANDLE;
    XrAction poseAction      = XR_NULL_HANDLE;
    XrAction triggerAction   = XR_NULL_HANDLE;
    XrAction gripAction      = XR_NULL_HANDLE;
    XrAction thumbstickAction= XR_NULL_HANDLE;
    XrAction primaryAction   = XR_NULL_HANDLE;
    XrAction secondaryAction = XR_NULL_HANDLE;
    XrAction menuAction      = XR_NULL_HANDLE;
    XrPath handPath[2]  = {XR_NULL_PATH, XR_NULL_PATH};
    XrSpace handSpace[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};

    PFN_xrConvertTimespecTimeToTimeKHR convertTimespec = nullptr;

    ~Impl() noexcept {
        // Spaces depend on the session and (for hands) its actions. Release
        // them before their owners. Destroying the action set owns its actions.
        for (int hand : {kLeft, kRight}) {
            if (handSpace[hand] != XR_NULL_HANDLE) xrDestroySpace(handSpace[hand]);
        }
        if (viewSpace != XR_NULL_HANDLE) xrDestroySpace(viewSpace);
        if (refSpace != XR_NULL_HANDLE) xrDestroySpace(refSpace);
        if (session != XR_NULL_HANDLE) xrDestroySession(session);
        if (actionSet != XR_NULL_HANDLE) xrDestroyActionSet(actionSet);
        if (instance != XR_NULL_HANDLE) xrDestroyInstance(instance);
    }

    XrPath path(const char* s) const {
        XrPath p = XR_NULL_PATH;
        if (!xrOk(xrStringToPath(instance, s, &p), s)) return XR_NULL_PATH;
        return p;
    }
};

OpenXRSession::~OpenXRSession() { shutdown(); }

bool OpenXRSession::initialize() {
    if (m_running) return true;
    // A completed but ended session may still own resources. Retire it before
    // an explicit retry; ordinary initialization failures publish no owner.
    shutdown();
    auto candidate = std::make_unique<Impl>();
    Impl& xr = *candidate;

    // ── Runtime + extension probe ────────────────────────────────────────
    uint32_t extCount = 0;
    if (!xrOk(xrEnumerateInstanceExtensionProperties(nullptr, 0, &extCount, nullptr),
              "enumerate extensions (no runtime?)")) {
        return false;
    }
    std::vector<XrExtensionProperties> exts(extCount, {XR_TYPE_EXTENSION_PROPERTIES});
    if (!xrOk(xrEnumerateInstanceExtensionProperties(
                  nullptr, extCount, &extCount, exts.data()),
              "enumerate extension properties")) return false;
    if (extCount > exts.size()) {
        std::fprintf(stderr, "[mdojoxr::xr] extension count exceeds supplied storage\n");
        return false;
    }
    exts.resize(extCount);

    auto hasExt = [&](const char* name) {
        for (const auto& e : exts) {
            if (std::strcmp(e.extensionName, name) == 0) return true;
        }
        return false;
    };

    if (!hasExt(XR_MND_HEADLESS_EXTENSION_NAME) ||
        !hasExt(XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME)) {
        std::fprintf(stderr,
            "[mdojoxr::xr] runtime lacks %s / %s — tracking-only session not possible\n",
            XR_MND_HEADLESS_EXTENSION_NAME, XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME);
        return false;
    }

    const char* enabled[] = {
        XR_MND_HEADLESS_EXTENSION_NAME,
        XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME,
    };

    XrInstanceCreateInfo ici{XR_TYPE_INSTANCE_CREATE_INFO};
    std::snprintf(ici.applicationInfo.applicationName,
                  sizeof(ici.applicationInfo.applicationName), "mDojoXR");
    ici.applicationInfo.applicationVersion = 1;
    std::snprintf(ici.applicationInfo.engineName,
                  sizeof(ici.applicationInfo.engineName), "mGFX");
    ici.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    ici.enabledExtensionCount = 2;
    ici.enabledExtensionNames = enabled;
    // Failed OpenXR calls leave outputs undefined. Adopt each native handle
    // only after success, so candidate rollback destroys acquired owners only.
    XrInstance instance = XR_NULL_HANDLE;
    if (!xrOk(xrCreateInstance(&ici, &instance), "xrCreateInstance")) return false;
    xr.instance = instance;

    if (!xrOk(xrGetInstanceProcAddr(
                  xr.instance, "xrConvertTimespecTimeToTimeKHR",
                  reinterpret_cast<PFN_xrVoidFunction*>(&xr.convertTimespec)),
              "load xrConvertTimespecTimeToTimeKHR")) return false;
    if (!xr.convertTimespec) {
        std::fprintf(stderr, "[mdojoxr::xr] missing xrConvertTimespecTimeToTimeKHR\n");
        return false;
    }

    XrSystemGetInfo sgi{XR_TYPE_SYSTEM_GET_INFO};
    sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    if (!xrOk(xrGetSystem(xr.instance, &sgi, &xr.systemId), "xrGetSystem")) return false;

    // ── Headless session (no graphics binding) ──────────────────────────
    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.systemId = xr.systemId;
    XrSession session = XR_NULL_HANDLE;
    if (!xrOk(xrCreateSession(xr.instance, &sci, &session), "xrCreateSession(headless)")) {
        return false;
    }
    xr.session = session;

    XrReferenceSpaceCreateInfo rci{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rci.poseInReferenceSpace.orientation.w = 1.0f;
    rci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    XrSpace localSpace = XR_NULL_HANDLE;
    if (!xrOk(xrCreateReferenceSpace(xr.session, &rci, &localSpace),
              "create LOCAL space")) return false;
    xr.refSpace = localSpace;
    rci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    XrSpace viewSpace = XR_NULL_HANDLE;
    if (!xrOk(xrCreateReferenceSpace(xr.session, &rci, &viewSpace),
              "create VIEW space")) return false;
    xr.viewSpace = viewSpace;

    // ── Actions ──────────────────────────────────────────────────────────
    xr.handPath[kLeft]  = xr.path("/user/hand/left");
    xr.handPath[kRight] = xr.path("/user/hand/right");
    if (xr.handPath[kLeft] == XR_NULL_PATH || xr.handPath[kRight] == XR_NULL_PATH) {
        return false;
    }

    XrActionSetCreateInfo asci{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::snprintf(asci.actionSetName, sizeof(asci.actionSetName), "gameplay");
    std::snprintf(asci.localizedActionSetName, sizeof(asci.localizedActionSetName), "Gameplay");
    XrActionSet actionSet = XR_NULL_HANDLE;
    if (!xrOk(xrCreateActionSet(xr.instance, &asci, &actionSet), "create action set")) {
        return false;
    }
    xr.actionSet = actionSet;

    auto makeAction = [&](const char* name, XrActionType type, XrAction& out) {
        XrActionCreateInfo aci{XR_TYPE_ACTION_CREATE_INFO};
        aci.actionType = type;
        std::snprintf(aci.actionName, sizeof(aci.actionName), "%s", name);
        std::snprintf(aci.localizedActionName, sizeof(aci.localizedActionName), "%s", name);
        aci.countSubactionPaths = 2;
        aci.subactionPaths = xr.handPath;
        XrAction action = XR_NULL_HANDLE;
        if (!xrOk(xrCreateAction(xr.actionSet, &aci, &action), name)) return false;
        out = action;
        return true;
    };

    if (!makeAction("hand_pose",  XR_ACTION_TYPE_POSE_INPUT,     xr.poseAction))       return false;
    if (!makeAction("trigger",    XR_ACTION_TYPE_FLOAT_INPUT,    xr.triggerAction))    return false;
    if (!makeAction("grip",       XR_ACTION_TYPE_FLOAT_INPUT,    xr.gripAction))       return false;
    if (!makeAction("thumbstick", XR_ACTION_TYPE_VECTOR2F_INPUT, xr.thumbstickAction)) return false;
    if (!makeAction("primary",    XR_ACTION_TYPE_BOOLEAN_INPUT,  xr.primaryAction))    return false;
    if (!makeAction("secondary",  XR_ACTION_TYPE_BOOLEAN_INPUT,  xr.secondaryAction))  return false;
    if (!makeAction("menu",       XR_ACTION_TYPE_BOOLEAN_INPUT,  xr.menuAction))       return false;

    // Oculus Touch (Quest) — full binding set.
    {
        std::vector<XrActionSuggestedBinding> b = {
            {xr.poseAction,       xr.path("/user/hand/left/input/grip/pose")},
            {xr.poseAction,       xr.path("/user/hand/right/input/grip/pose")},
            {xr.triggerAction,    xr.path("/user/hand/left/input/trigger/value")},
            {xr.triggerAction,    xr.path("/user/hand/right/input/trigger/value")},
            {xr.gripAction,       xr.path("/user/hand/left/input/squeeze/value")},
            {xr.gripAction,       xr.path("/user/hand/right/input/squeeze/value")},
            {xr.thumbstickAction, xr.path("/user/hand/left/input/thumbstick")},
            {xr.thumbstickAction, xr.path("/user/hand/right/input/thumbstick")},
            {xr.primaryAction,    xr.path("/user/hand/left/input/x/click")},
            {xr.primaryAction,    xr.path("/user/hand/right/input/a/click")},
            {xr.secondaryAction,  xr.path("/user/hand/left/input/y/click")},
            {xr.secondaryAction,  xr.path("/user/hand/right/input/b/click")},
            {xr.menuAction,       xr.path("/user/hand/left/input/menu/click")},
        };
        XrInteractionProfileSuggestedBinding spb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        spb.interactionProfile = xr.path("/interaction_profiles/oculus/touch_controller");
        spb.suggestedBindings = b.data();
        spb.countSuggestedBindings = static_cast<uint32_t>(b.size());
        xrOk(xrSuggestInteractionProfileBindings(xr.instance, &spb), "suggest touch bindings");
    }
    // Khronos simple controller — pose + select-as-trigger fallback.
    {
        std::vector<XrActionSuggestedBinding> b = {
            {xr.poseAction,    xr.path("/user/hand/left/input/grip/pose")},
            {xr.poseAction,    xr.path("/user/hand/right/input/grip/pose")},
            {xr.triggerAction, xr.path("/user/hand/left/input/select/click")},
            {xr.triggerAction, xr.path("/user/hand/right/input/select/click")},
            {xr.menuAction,    xr.path("/user/hand/left/input/menu/click")},
        };
        XrInteractionProfileSuggestedBinding spb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        spb.interactionProfile = xr.path("/interaction_profiles/khr/simple_controller");
        spb.suggestedBindings = b.data();
        spb.countSuggestedBindings = static_cast<uint32_t>(b.size());
        xrOk(xrSuggestInteractionProfileBindings(xr.instance, &spb), "suggest simple bindings");
    }

    XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attach.countActionSets = 1;
    attach.actionSets = &xr.actionSet;
    if (!xrOk(xrAttachSessionActionSets(xr.session, &attach), "attach action sets")) return false;

    for (int hand : {kLeft, kRight}) {
        XrActionSpaceCreateInfo asi{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        asi.action = xr.poseAction;
        asi.subactionPath = xr.handPath[hand];
        asi.poseInActionSpace.orientation.w = 1.0f;
        XrSpace handSpace = XR_NULL_HANDLE;
        if (!xrOk(xrCreateActionSpace(xr.session, &asi, &handSpace),
                  "create hand action space")) return false;
        xr.handSpace[hand] = handSpace;
    }

    // All fallible construction is complete. Publish the coherent owner once;
    // any earlier return or exception destroys the private candidate instead.
    m_impl = candidate.release();
    m_running = true;
    std::printf("[mdojoxr::xr] headless OpenXR session created (tracking-only)\n");
    return true;
}

OpenXRSampleResult OpenXRSession::sample(XRSample& out) {
    out = XRSample{};
    if (!m_running || !m_impl) {
        return {OpenXRSampleStatus::SessionEnded, OpenXRFailureStage::None, 0};
    }
    Impl& xr = *m_impl;

    const auto fail = [](OpenXRFailureStage stage, XrResult result) {
        return OpenXRSampleResult{
            OpenXRSampleStatus::Failure, stage, static_cast<int32_t>(result)};
    };

    // ── Event pump / session state machine ──────────────────────────────
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    for (;;) {
        const XrResult poll = xrPollEvent(xr.instance, &ev);
        if (poll == XR_EVENT_UNAVAILABLE) break;
        if (XR_FAILED(poll)) return fail(OpenXRFailureStage::PollEvents, poll);

        if (ev.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
            const auto& change =
                *reinterpret_cast<const XrEventDataReferenceSpaceChangePending*>(&ev);
            if (change.session == xr.session &&
                change.referenceSpaceType == XR_REFERENCE_SPACE_TYPE_LOCAL) {
                // Retain the effective source time, not the host event-poll
                // instant. Even an unknown origin transform breaks history.
                xr.referenceSpaceContinuity.schedule(
                    static_cast<std::int64_t>(change.changeTime));
            }
        } else if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            const auto& sc = *reinterpret_cast<const XrEventDataSessionStateChanged*>(&ev);
            if (sc.session != xr.session) {
                // Instance events belong to the session named by the event.
                // Ignore unrelated lifecycles before changing this owner.
                ev = {XR_TYPE_EVENT_DATA_BUFFER};
                continue;
            }
            xr.state = sc.state;
            if (sc.state == XR_SESSION_STATE_READY && !xr.sessionBegun) {
                XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
                bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                const XrResult begin = xrBeginSession(xr.session, &bi);
                if (XR_FAILED(begin)) return fail(OpenXRFailureStage::BeginSession, begin);
                xr.sessionBegun = true;
            } else if (sc.state == XR_SESSION_STATE_STOPPING && xr.sessionBegun) {
                const XrResult finish = xrEndSession(xr.session);
                // EndSession stops the native session even when it returns an
                // error; retain that state before reporting the typed failure.
                xr.sessionBegun = false;
                if (XR_FAILED(finish)) return fail(OpenXRFailureStage::EndSession, finish);
            } else if (sc.state == XR_SESSION_STATE_EXITING ||
                       sc.state == XR_SESSION_STATE_LOSS_PENDING) {
                m_running = false;
                return {OpenXRSampleStatus::SessionEnded, OpenXRFailureStage::None, 0};
            }
        }
        ev = {XR_TYPE_EVENT_DATA_BUFFER};
    }
    if (!xr.sessionBegun) {
        return {OpenXRSampleStatus::TemporarilyUnavailable, OpenXRFailureStage::None, 0};
    }

    // ── Time: host monotonic now → XrTime ────────────────────────────────
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    XrTime now = 0;
    const XrResult converted = xr.convertTimespec(xr.instance, &ts, &now);
    if (XR_FAILED(converted)) return fail(OpenXRFailureStage::ConvertTime, converted);
    out.sourceTimestampNs = now;

    // ── Input sync ───────────────────────────────────────────────────────
    XrActiveActionSet active{xr.actionSet, XR_NULL_PATH};
    XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
    sync.countActiveActionSets = 1;
    sync.activeActionSets = &active;
    const XrResult synced = xrSyncActions(xr.session, &sync);
    if (XR_FAILED(synced)) return fail(OpenXRFailureStage::SyncActions, synced);

    // ── Head pose ────────────────────────────────────────────────────────
    XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
    const XrResult headLocated = xrLocateSpace(xr.viewSpace, xr.refSpace, now, &loc);
    if (XR_FAILED(headLocated)) return fail(OpenXRFailureStage::LocateHead, headLocated);
    out.headTracked = mgfx::vk::isFullyTrackedSpacePose(loc.locationFlags);
    if (out.headTracked) out.head = toTrackingPose(loc.pose);

    // ── Controllers ──────────────────────────────────────────────────────
    for (int hand : {kLeft, kRight}) {
        TrackingPose* pose = hand == kLeft ? &out.leftPose : &out.rightPose;
        bool* tracked = hand == kLeft ? &out.leftTracked : &out.rightTracked;
        ControllerState* state = hand == kLeft ? &out.leftState : &out.rightState;
        bool* secondaryAvailable = hand == kLeft
            ? &out.leftSecondaryAvailable : &out.rightSecondaryAvailable;

        XrSpaceLocation hl{XR_TYPE_SPACE_LOCATION};
        const XrResult handLocated = xrLocateSpace(xr.handSpace[hand], xr.refSpace, now, &hl);
        if (XR_FAILED(handLocated)) {
            return fail(hand == kLeft ? OpenXRFailureStage::LocateLeftHand
                                      : OpenXRFailureStage::LocateRightHand,
                        handLocated);
        }
        *tracked = mgfx::vk::isFullyTrackedSpacePose(hl.locationFlags);
        if (*tracked) *pose = toTrackingPose(hl.pose);

        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        gi.subactionPath = xr.handPath[hand];

        XrActionStateFloat f{XR_TYPE_ACTION_STATE_FLOAT};
        gi.action = xr.triggerAction;
        XrResult actionResult = xrGetActionStateFloat(xr.session, &gi, &f);
        if (XR_FAILED(actionResult)) return fail(OpenXRFailureStage::ReadTrigger, actionResult);
        if (f.isActive) state->trigger = f.currentState;

        f = {XR_TYPE_ACTION_STATE_FLOAT};
        gi.action = xr.gripAction;
        actionResult = xrGetActionStateFloat(xr.session, &gi, &f);
        if (XR_FAILED(actionResult)) return fail(OpenXRFailureStage::ReadGrip, actionResult);
        if (f.isActive) state->grip = f.currentState;

        XrActionStateVector2f v2{XR_TYPE_ACTION_STATE_VECTOR2F};
        gi.action = xr.thumbstickAction;
        actionResult = xrGetActionStateVector2f(xr.session, &gi, &v2);
        if (XR_FAILED(actionResult)) return fail(OpenXRFailureStage::ReadThumbstick, actionResult);
        if (v2.isActive) {
            state->thumbstickX = v2.currentState.x;
            state->thumbstickY = v2.currentState.y;
        }

        state->buttons = 0;
        XrActionStateBoolean bl{XR_TYPE_ACTION_STATE_BOOLEAN};
        gi.action = xr.primaryAction;
        actionResult = xrGetActionStateBoolean(xr.session, &gi, &bl);
        if (XR_FAILED(actionResult)) return fail(OpenXRFailureStage::ReadPrimary, actionResult);
        if (bl.isActive && bl.currentState) state->buttons |= ControllerButton::Primary;

        bl = {XR_TYPE_ACTION_STATE_BOOLEAN};
        gi.action = xr.secondaryAction;
        actionResult = xrGetActionStateBoolean(xr.session, &gi, &bl);
        if (XR_FAILED(actionResult)) return fail(OpenXRFailureStage::ReadSecondary, actionResult);
        *secondaryAvailable = bl.isActive;
        if (bl.isActive && bl.currentState) state->buttons |= ControllerButton::Secondary;

        bl = {XR_TYPE_ACTION_STATE_BOOLEAN};
        gi.action = xr.menuAction;
        actionResult = xrGetActionStateBoolean(xr.session, &gi, &bl);
        if (XR_FAILED(actionResult)) return fail(OpenXRFailureStage::ReadMenu, actionResult);
        if (bl.isActive && bl.currentState) state->buttons |= ControllerButton::Menu;
    }
    // Use the same XrTime as all locations above. A failed channel returns
    // before this point and leaves pending origin changes unconsumed.
    xr.referenceSpaceContinuity.observe(out.sourceTimestampNs);
    return {OpenXRSampleStatus::Sampled, OpenXRFailureStage::None, 0};
}

std::uint64_t OpenXRSession::continuityGeneration() const noexcept {
    return m_impl != nullptr ? m_impl->referenceSpaceContinuity.generation() : 0;
}

void OpenXRSession::shutdown() noexcept {
    Impl* retired = m_impl;
    m_impl = nullptr;
    m_running = false;
    delete retired;
}

}  // namespace mdojo

#else  // !MDOJO_HAS_OPENXR — desktop-only build

namespace mdojo {

OpenXRSession::~OpenXRSession() = default;

bool OpenXRSession::initialize() {
    std::fprintf(stderr, "[mdojoxr::xr] built without OpenXR — mock tracking only\n");
    return false;
}

OpenXRSampleResult OpenXRSession::sample(XRSample& out) {
    out = XRSample{};
    return {OpenXRSampleStatus::SessionEnded, OpenXRFailureStage::None, 0};
}

std::uint64_t OpenXRSession::continuityGeneration() const noexcept { return 0; }

void OpenXRSession::shutdown() noexcept { m_running = false; }

}  // namespace mdojo

#endif
