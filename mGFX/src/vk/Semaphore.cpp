#include "mgfx/vk/Semaphore.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Common.h"

#include <stdexcept>

namespace mgfx::vk {

Semaphore::Semaphore(Context& ctx, bool exportable)
    : m_ctx(&ctx), m_exportedFd(exportable) {

    auto dev = ctx.device().logical();

    if (exportable && !ctx.device().supportsExternalSemaphoreFd()) {
        throw std::runtime_error("Semaphore created with exportable=true, but VK_KHR_external_semaphore_fd is not supported");
    }

    VkExportSemaphoreCreateInfo exportInfo{};
    if (exportable) {
        exportInfo.sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO;
        exportInfo.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
    }

    VkSemaphoreCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    if (exportable) {
        info.pNext = &exportInfo;
    }

    VK_CHECK(vkCreateSemaphore(dev, &info, nullptr, &m_semaphore));
}

Semaphore::~Semaphore() {
    destroy();
}

Semaphore::Semaphore(Semaphore&& o) noexcept
    : m_ctx(o.m_ctx), m_semaphore(o.m_semaphore), m_exportedFd(o.m_exportedFd) {
    o.m_ctx = nullptr;
    o.m_semaphore = VK_NULL_HANDLE;
}

Semaphore& Semaphore::operator=(Semaphore&& o) noexcept {
    if (this != &o) {
        destroy();
        m_ctx = o.m_ctx;
        m_semaphore = o.m_semaphore;
        m_exportedFd = o.m_exportedFd;
        o.m_ctx = nullptr;
        o.m_semaphore = VK_NULL_HANDLE;
    }
    return *this;
}

void Semaphore::destroy() noexcept {
    if (!m_ctx || !m_semaphore) return;
    auto dev = m_ctx->device().logical();
    if (dev != VK_NULL_HANDLE) {
        vkDestroySemaphore(dev, m_semaphore, nullptr);
    }
    m_semaphore = VK_NULL_HANDLE;
}

int Semaphore::exportFd() const {
    if (!m_exportedFd || !m_ctx || !m_semaphore) return -1;
    
    auto dev = m_ctx->device().logical();
    VkSemaphoreGetFdInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR;
    info.semaphore = m_semaphore;
    info.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
    
    int fd = -1;
    const auto getFd = reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(
        vkGetDeviceProcAddr(dev, "vkGetSemaphoreFdKHR"));
    if (getFd != nullptr && getFd(dev, &info, &fd) == VK_SUCCESS) {
        return fd;
    }
    return -1;
}

} // namespace mgfx::vk
