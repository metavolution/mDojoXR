// Window.cpp — GLFW window + Vulkan surface creation.
//
// Desktop-only: the GLFW window is the default host. On Android the platform
// window lives in AndroidWindow.cpp (#ifdef ANDROID) and this whole TU compiles
// to nothing, so the unconditional <GLFW/glfw3.h> include never reaches an NDK
// build. The two are symmetric selectors of the same Context::CreateInfo seam.
#ifndef ANDROID

#include "mgfx/vk/Window.h"
#include "mgfx/vk/Common.h"

#include <atomic>
#include <cstdlib>
#include <regex>
#include <stdexcept>
#include <string>
#include <unordered_map>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

namespace mgfx::vk {

namespace {

std::atomic<bool> g_glfwInitialized{false};
std::unordered_map<GLFWwindow*, Window*> g_windowOwners;

struct DesktopExtent {
    int width = 0;
    int height = 0;
    int x = 0;
    int y = 0;
};

// The active X11 output is the actual desktop contract. A primary-monitor
// query alone can select the wrong display in a multi-monitor compositor,
// whereas xrandr's `connected primary WxH+X+Y` line names the live mode and
// desktop origin used by the X server. This probe is intentionally best-effort:
// kiosk/Wayland/headless sessions stay supported through the GLFW fallback.
bool readXrandrCurrentExtent(DesktopExtent& result) {
#if defined(__linux__)
    if (std::getenv("DISPLAY") == nullptr) return false;
    FILE* pipe = popen("xrandr --query --current 2>/dev/null", "r");
    if (pipe == nullptr) return false;

    std::string output;
    char buffer[512];
    while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr) {
        output += buffer;
    }
    const int status = pclose(pipe);
    if (status != 0) return false;

    static const std::regex kModePattern(
        R"((\d{2,5})x(\d{2,5})([+-]\d+)([+-]\d+))");
    std::string selectedLine;
    bool haveFallback = false;
    std::size_t lineBegin = 0U;
    while (lineBegin < output.size()) {
        const std::size_t lineEnd = output.find('\n', lineBegin);
        const std::string line = output.substr(
            lineBegin, lineEnd == std::string::npos ? std::string::npos : lineEnd - lineBegin);
        lineBegin = lineEnd == std::string::npos ? output.size() : lineEnd + 1U;
        if (line.find(" connected") == std::string::npos) continue;

        std::smatch mode;
        if (!std::regex_search(line, mode, kModePattern)) continue;
        if (!haveFallback) {
            selectedLine = line;
            haveFallback = true;
        }
        if (line.find(" connected primary") != std::string::npos) {
            selectedLine = line;
            break;
        }
    }
    std::smatch selected;
    if (!haveFallback || !std::regex_search(selectedLine, selected, kModePattern)) return false;
    try {
        result.width = std::stoi(selected[1].str());
        result.height = std::stoi(selected[2].str());
        result.x = std::stoi(selected[3].str());
        result.y = std::stoi(selected[4].str());
    } catch (const std::exception&) {
        return false;
    }
    return result.width > 0 && result.height > 0;
#else
    (void)result;
    return false;
#endif
}

DesktopExtent primaryMonitorExtent(int fallbackWidth, int fallbackHeight) {
    DesktopExtent result{.width = fallbackWidth, .height = fallbackHeight};
    GLFWmonitor* monitor = glfwGetPrimaryMonitor();
    if (monitor == nullptr) return result;
    const GLFWvidmode* mode = glfwGetVideoMode(monitor);
    if (mode != nullptr) {
        result.width = mode->width;
        result.height = mode->height;
    }
    glfwGetMonitorPos(monitor, &result.x, &result.y);
    return result;
}

}  // namespace

void initGLFW() {
    bool expected = false;
    if (!g_glfwInitialized.compare_exchange_strong(expected, true)) {
        return;  // already initialized
    }
    if (glfwInit() != GLFW_TRUE) {
        g_glfwInitialized.store(false);
        const char* desc = nullptr;
        glfwGetError(&desc);
        throw std::runtime_error(std::string("glfwInit failed: ") +
                                 (desc ? desc : "unknown error"));
    }
    if (glfwVulkanSupported() != GLFW_TRUE) {
        g_glfwInitialized.store(false);
        glfwTerminate();
        throw std::runtime_error("glfw reports no Vulkan support on this system");
    }
}

Window::Window(const CreateInfo& info) {
    initGLFW();
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_VISIBLE, info.visible ? GLFW_TRUE : GLFW_FALSE);
    glfwWindowHint(GLFW_FOCUSED, info.visible ? GLFW_TRUE : GLFW_FALSE);
    glfwWindowHint(GLFW_FOCUS_ON_SHOW, info.visible ? GLFW_TRUE : GLFW_FALSE);
    const bool borderless = info.visible && (info.fullscreen || info.fullscreenWindowed);
    glfwWindowHint(GLFW_RESIZABLE,
        borderless ? GLFW_FALSE : GLFW_TRUE);
    glfwWindowHint(GLFW_DECORATED,
        borderless ? GLFW_FALSE : GLFW_TRUE);

    DesktopExtent extent{.width = info.width, .height = info.height};
    GLFWmonitor* fullscreenMonitor = nullptr;
    bool usedXrandr = false;
    if (info.visible && info.fullscreen) {
        fullscreenMonitor = glfwGetPrimaryMonitor();
        const GLFWvidmode* mode = fullscreenMonitor != nullptr
            ? glfwGetVideoMode(fullscreenMonitor) : nullptr;
        if (mode == nullptr) {
            throw std::runtime_error("Fullscreen requested but no primary monitor video mode is available");
        }
        // Matching the current mode avoids requesting a resolution/refresh
        // change. Supplying the monitor gives the OS an actual fullscreen
        // request instead of relying on borderless window placement.
        extent.width = mode->width;
        extent.height = mode->height;
        glfwWindowHint(GLFW_RED_BITS, mode->redBits);
        glfwWindowHint(GLFW_GREEN_BITS, mode->greenBits);
        glfwWindowHint(GLFW_BLUE_BITS, mode->blueBits);
        glfwWindowHint(GLFW_REFRESH_RATE, mode->refreshRate);
        std::fprintf(stderr, "[mgfx::vk] desktop fullscreen: %dx%d @ %d Hz\n",
            extent.width, extent.height, mode->refreshRate);
    } else if (info.visible && info.fullscreenWindowed) {
        usedXrandr = info.preferX11CurrentMode
            && readXrandrCurrentExtent(extent);
        if (!usedXrandr) {
            extent = primaryMonitorExtent(info.width, info.height);
        }
        std::fprintf(stderr,
            "[mgfx::vk] desktop fullscreen-windowed: %dx%d%+d%+d (%s)\n",
            extent.width, extent.height, extent.x, extent.y,
            usedXrandr ? "xrandr" : "GLFW monitor fallback");
    }

    m_window = glfwCreateWindow(
        extent.width, extent.height, info.title, fullscreenMonitor, nullptr);
    if (m_window == nullptr) {
        const char* desc = nullptr;
        glfwGetError(&desc);
        throw std::runtime_error(std::string("glfwCreateWindow failed: ") +
                                 (desc ? desc : "unknown error"));
    }
    if (!info.visible && (glfwGetWindowAttrib(m_window, GLFW_VISIBLE) == GLFW_TRUE ||
                         glfwGetWindowAttrib(m_window, GLFW_FOCUSED) == GLFW_TRUE)) {
        glfwDestroyWindow(m_window);
        m_window = nullptr;
        throw std::runtime_error("Quiet window creation failed: window visible or focused; no visible fallback");
    }
    if (info.visible && info.fullscreenWindowed && !info.fullscreen) {
        glfwSetWindowPos(m_window, extent.x, extent.y);
    }

    // X11 compositors may expose a physical xrandr mode and a different GLFW
    // coordinate scale (notably under Xwayland/HiDPI). Log both domains at the
    // one shared boundary so an extent mismatch is diagnosable before Vulkan
    // allocates a swapchain from the framebuffer size.
    int actualWindowWidth = 0;
    int actualWindowHeight = 0;
    int framebufferWidth = 0;
    int framebufferHeight = 0;
    float contentScaleX = 1.0f;
    float contentScaleY = 1.0f;
    glfwGetWindowSize(m_window, &actualWindowWidth, &actualWindowHeight);
    glfwGetFramebufferSize(m_window, &framebufferWidth, &framebufferHeight);
    m_framebufferWidth = framebufferWidth;
    m_framebufferHeight = framebufferHeight;
    m_iconified = glfwGetWindowAttrib(m_window, GLFW_ICONIFIED) == GLFW_TRUE;
    glfwGetWindowContentScale(m_window, &contentScaleX, &contentScaleY);
    std::fprintf(stderr,
        "[mgfx::vk] window=%dx%d framebuffer=%dx%d content-scale=%.2fx%.2f mode=%s\n",
        actualWindowWidth, actualWindowHeight, framebufferWidth, framebufferHeight,
        contentScaleX, contentScaleY, info.visible ? "visible-wsi" : "hidden-wsi");
    g_windowOwners[m_window] = this;
    glfwSetWindowUserPointer(m_window, this);
    glfwSetFramebufferSizeCallback(m_window, &Window::onFramebufferResize);
    glfwSetWindowIconifyCallback(m_window, &Window::onIconify);
}

Window::~Window() {
    if (m_window) {
        g_windowOwners.erase(m_window);
        glfwDestroyWindow(m_window);
        m_window = nullptr;
    }
    // Note: we deliberately do NOT call glfwTerminate(). Some platforms
    // leak per-thread state across re-init cycles; the OS reclaims on
    // process exit anyway. This matches the older codebase's behavior.
}

bool Window::shouldClose() const {
    return glfwWindowShouldClose(m_window) == GLFW_TRUE;
}

void Window::pollEvents() const {
    glfwPollEvents();
}

void Window::waitEvents() const {
    glfwWaitEvents();
}

void Window::requestResize(int width, int height) const {
    if (m_window && width > 0 && height > 0) {
        glfwSetWindowSize(m_window, width, height);
    }
}

std::pair<int, int> Window::framebufferSize() const {
    // Event callbacks own this cache. Avoid a synchronous native-window query
    // in the render hot path and report an iconified host as non-drawable even
    // on platforms which retain the old framebuffer dimensions.
    return m_iconified
        ? std::pair<int, int>{0, 0}
        : std::pair<int, int>{m_framebufferWidth, m_framebufferHeight};
}

bool Window::consumeResizedFlag() noexcept {
    bool was = m_resized;
    m_resized = false;
    return was;
}

std::vector<const char*> Window::requiredInstanceExtensions() {
    initGLFW();
    std::uint32_t count = 0;
    const char** names = glfwGetRequiredInstanceExtensions(&count);
    if (names == nullptr) {
        throw std::runtime_error(
            "glfwGetRequiredInstanceExtensions returned null — "
            "no Vulkan-compatible windowing system?");
    }
    return std::vector<const char*>(names, names + count);
}

VkSurfaceKHR Window::createSurface(VkInstance instance) const {
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VK_CHECK(glfwCreateWindowSurface(instance, m_window, nullptr, &surface));
    return surface;
}

void Window::onFramebufferResize(GLFWwindow* w, int width, int height) {
    const auto it = g_windowOwners.find(w);
    auto* self = it != g_windowOwners.end()
        ? it->second
        : static_cast<Window*>(glfwGetWindowUserPointer(w));
    if (self) {
        self->m_framebufferWidth = width;
        self->m_framebufferHeight = height;
        self->m_resized = true;
    }
}

void Window::onIconify(GLFWwindow* w, int iconified) {
    const auto it = g_windowOwners.find(w);
    auto* self = it != g_windowOwners.end()
        ? it->second
        : static_cast<Window*>(glfwGetWindowUserPointer(w));
    if (self) {
        self->m_iconified = iconified == GLFW_TRUE;
        self->m_resized = true;
    }
}

}  // namespace mgfx::vk

#else  // ANDROID

#include "mgfx/vk/Window.h"

#include <stdexcept>

namespace mgfx::vk {

// Context keeps the desktop Window type in its ABI even when an external
// Android surface is supplied. The external-surface path never constructs or
// calls these methods, but the symbols must still exist when Context.cpp is
// linked with libc++'s strict undefined-symbol checks.
void initGLFW() {
    throw std::runtime_error("mGFX GLFW Window is unavailable on Android");
}

Window::Window(const CreateInfo&) {
    throw std::runtime_error("mGFX GLFW Window is unavailable on Android");
}

Window::~Window() = default;

bool Window::shouldClose() const { return true; }
void Window::pollEvents() const {}
void Window::waitEvents() const {}
void Window::requestResize(int, int) const {}
std::pair<int, int> Window::framebufferSize() const { return {0, 0}; }
bool Window::consumeResizedFlag() noexcept { return false; }
std::vector<const char*> Window::requiredInstanceExtensions() { return {}; }

VkSurfaceKHR Window::createSurface(VkInstance) const {
    throw std::runtime_error("mGFX GLFW surface is unavailable on Android");
}

}  // namespace mgfx::vk

#endif  // !ANDROID
