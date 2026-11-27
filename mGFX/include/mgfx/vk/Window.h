// mgfx/vk/Window.h — GLFW window + Vulkan surface integration.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// Window is the *display target host*. It owns:
//   - a GLFW window handle
//   - the OS-level resize state (consumed by Swapchain when it recreates)
//   - the static query for "what instance extensions does this window
//     surface need" (VK_KHR_surface + the platform surface, e.g.,
//     VK_KHR_xcb_surface on Linux/X11, VK_KHR_wayland_surface on Wayland,
//     VK_KHR_win32_surface on Windows)
//
// What it does NOT own:
//   - the Vulkan instance (Instance does)
//   - the VkSurfaceKHR (Surface in Context.h does)
//   - the queue/device negotiation (Device does)
//
// This split mirrors `src/rendering/vulkan/StandaloneRenderWindow.cpp` from
// the older codebase but cleaner: one type, one job. The older type also
// tracked input + free-cam keys; mGFX leaves input handling to the demo
// app (we don't want a free-cam dependency baked into the library).
//
// Window construction calls `mgfx::vk::initGLFW()` if not already done; it
// is *idempotent* and can be called from anywhere. We deliberately do not
// call glfwTerminate() because some windowing systems leak per-thread state
// across re-init cycles; the OS reclaims it on process exit anyway.
// ───────────────────────────────────────────────────────────────────────────
#pragma once

#include <utility>
#include <vector>

#include <vulkan/vulkan.h>

struct GLFWwindow;

namespace mgfx::vk {

// Idempotent GLFW init (calls glfwInit once, sets the no-API hint, throws
// on failure). Demo apps don't need to call this; Window calls it for you.
void initGLFW();

class Window {
public:
    struct CreateInfo {
        int width = 2560;
        int height = 1440;
        const char* title = "mGFX";
        // Borderless, monitor-sized, and still windowed: Vulkan remains on
        // GLFW's normal desktop surface instead of acquiring exclusive mode.
        bool fullscreenWindowed = false;
        bool preferX11CurrentMode = true;
        // Request monitor-backed fullscreen at the primary display's current
        // video mode. Takes precedence over fullscreenWindowed.
        bool fullscreen = false;
        // Hidden WSI keeps a drawable surface without mapping/focusing a
        // desktop window. It always ignores fullscreen/monitor placement.
        bool visible = true;
    };

    explicit Window(const CreateInfo& info);
    Window(int width, int height, const char* title)
        : Window(CreateInfo{.width = width, .height = height, .title = title}) {}
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    Window(Window&&) = delete;
    Window& operator=(Window&&) = delete;

    GLFWwindow* glfw() const noexcept { return m_window; }
    bool shouldClose() const;
    void pollEvents() const;
    void waitEvents() const;

    // Request an OS-managed resize. This is an explicit desktop-host action;
    // framebuffer callback delivery remains asynchronous and Swapchain owns
    // the resulting Vulkan recreation.
    void requestResize(int width, int height) const;

    // Returns (width, height) in *pixels*, not screen-coords. This is what
    // the swapchain wants. On HiDPI / Retina displays the two differ.
    std::pair<int, int> framebufferSize() const;

    // Atomic test-and-clear of the framebuffer-resize flag. Returns true
    // exactly once after each resize event. Swapchain calls this each
    // frame and recreates if it returns true.
    bool consumeResizedFlag() noexcept;

    // What VK_KHR_* surface extensions does GLFW report this platform
    // needs? Pass the result into Instance::CreateInfo::extraExtensions.
    static std::vector<const char*> requiredInstanceExtensions();

    // Create the platform-specific VkSurfaceKHR. Caller owns destruction
    // (Surface in Context.h wraps this in RAII).
    VkSurfaceKHR createSurface(VkInstance instance) const;

private:
    GLFWwindow* m_window  = nullptr;
    bool        m_resized = false;
    int         m_framebufferWidth = 0;
    int         m_framebufferHeight = 0;
    bool        m_iconified = false;

    static void onFramebufferResize(GLFWwindow* w, int width, int height);
    static void onIconify(GLFWwindow* w, int iconified);
};

}  // namespace mgfx::vk
