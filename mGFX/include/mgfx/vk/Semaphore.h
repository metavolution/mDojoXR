#pragma once

#include <vulkan/vulkan.h>
#include <utility>

namespace mgfx::vk {

class Context;

class Semaphore {
public:
    explicit Semaphore(Context& ctx, bool exportable = false);
    ~Semaphore();

    Semaphore(const Semaphore&) = delete;
    Semaphore& operator=(const Semaphore&) = delete;

    Semaphore(Semaphore&& o) noexcept;
    Semaphore& operator=(Semaphore&& o) noexcept;

    [[nodiscard]] VkSemaphore handle() const noexcept { return m_semaphore; }
    [[nodiscard]] int exportFd() const;

private:
    void destroy() noexcept;

    Context* m_ctx = nullptr;
    VkSemaphore m_semaphore = VK_NULL_HANDLE;
    bool m_exportedFd = false;
};

} // namespace mgfx::vk
