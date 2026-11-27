#pragma once

// mgfx/core/ScopeGuard.h — the one "undo on failure" idiom used by owners of
// raw Vulkan handles.
//
// The problem it solves
// ---------------------
// In C++ a constructor that throws never runs its class destructor. Members
// that are themselves RAII objects (unique_ptr, vectors, ...) are still
// destroyed, but plain handles such as VkPipelineLayout or
// VkDescriptorSetLayout are just integers: whatever was created before the
// throw leaks, and the validation layer reports it at vkDestroyDevice.
//
// The pattern
// -----------
//     Owner::Owner(...) {
//         RollbackOnThrow rollback([&]() noexcept { releaseRawHandles(); });
//         createA();          // may throw -> rollback runs during unwinding
//         createB();          // may throw -> rollback runs during unwinding
//         rollback.commit();  // success: the destructor owns cleanup now
//     }
//
// The cleanup must tolerate partially created state (check each handle for
// VK_NULL_HANDLE) and must not throw. Objects that were never submitted to a
// queue can be destroyed immediately without GPU synchronization.

#include <utility>

namespace mgfx::core {

template <class Cleanup>
class RollbackOnThrow {
public:
    explicit RollbackOnThrow(Cleanup cleanup) noexcept : m_cleanup(std::move(cleanup)) {}
    ~RollbackOnThrow() { if (m_armed) m_cleanup(); }

    RollbackOnThrow(const RollbackOnThrow&) = delete;
    RollbackOnThrow& operator=(const RollbackOnThrow&) = delete;

    // Disarm: reached only when construction completed without throwing.
    void commit() noexcept { m_armed = false; }

private:
    Cleanup m_cleanup;
    bool m_armed = true;
};

}  // namespace mgfx::core
