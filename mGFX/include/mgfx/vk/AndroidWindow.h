// mgfx/vk/AndroidWindow.h — Android native app window + Vulkan surface integration.
#pragma once

#include <utility>
#include <vector>

#include <vulkan/vulkan.h>

struct android_app;
struct ANativeWindow;

namespace mgfx::vk {

class AndroidWindow {
public:
    explicit AndroidWindow(android_app* app);
    ~AndroidWindow();

    AndroidWindow(const AndroidWindow&) = delete;
    AndroidWindow& operator=(const AndroidWindow&) = delete;
    AndroidWindow(AndroidWindow&&) = delete;
    AndroidWindow& operator=(AndroidWindow&&) = delete;

    // Callbacks for Context::CreateInfo
    bool shouldClose() const;
    void pollEvents() const;
    void waitEvents() const;
    std::pair<int, int> framebufferSize() const;
    bool consumeResizedFlag() noexcept;

    static std::vector<const char*> requiredInstanceExtensions();
    VkSurfaceKHR createSurface(VkInstance instance) const;

private:
    android_app* m_app = nullptr;
    mutable bool m_shouldClose = false;
    bool m_resized = false;
    int m_width = 0;
    int m_height = 0;

    static void onAppCmd(android_app* app, int32_t cmd);
};

}  // namespace mgfx::vk
