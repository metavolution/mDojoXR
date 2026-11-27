#pragma once

// Minimal platform boundary required by the standalone XR host.
//
// Android owns native lifecycle/events. QuestRunLoop owns session admission.
// Keeping this interface at the app layer prevents android_native_app_glue from
// leaking into tracking, gameplay, persistence, or mGFX, while avoiding a broad
// platform framework for the one capability the loop actually needs.

namespace mdojo {

class QuestHostLifecycle {
public:
    virtual ~QuestHostLifecycle() = default;

    // Pump pending native lifecycle events. `timeoutMs == 0` is non-blocking;
    // a small positive timeout is used only while OpenXR has no runnable frame
    // so a paused session does not spin a CPU core.
    virtual void pollEvents(int timeoutMs) = 0;

    // Once true, no additional canonical tracking/session sample may be
    // admitted. The caller still finalizes already-accepted evidence normally.
    [[nodiscard]] virtual bool exitRequested() const noexcept = 0;
};

}  // namespace mdojo
