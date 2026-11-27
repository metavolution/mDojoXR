#pragma once

// Windowing-agnostic snapshot of desktop input for --basic-game mode.
// The app host reads GLFW once before canonical capture and fills this; the
// tracking source consumes it without seeing any windowing API, so the truth
// pipeline stays free of renderer/window dependencies and testable headless.

namespace mdojo {

struct DesktopInputState {
    float aimX  = 0.0f;   // cursor, -1..1 from window centre (+right)
    float aimY  = 0.0f;   // cursor, -1..1 from window centre (+up)
    bool  swing = false;  // left mouse button — thrust/extend the saber
    bool  autoSwing = false;  // middle mouse button — scripted forward swing
    bool  block = false;      // right mouse button held — guard stance
    // F held — raise the tracked off-hand into the existing guard band. This
    // is body input, not a gameplay command: rules still decide whether it
    // blocks anything from the resulting controller pose.
    bool  offHandGuard = false;
    float moveX = 0.0f;   // A/D strafe, -1..1 (+right)
    float moveY = 0.0f;   // E/Q fly, -1..1 (+up)
    float moveZ = 0.0f;   // W/S walk, -1..1 (+forward, towards -Z)
    // The desktop host clears this until deliberate mouse/controller input.
    // Programmatic input retains the historical immediately active behavior.
    bool aimEngaged = true;
    // Explicit presentation capture pose, authored by the desktop sequence.
    bool galleryHover = false;
};

}  // namespace mdojo
