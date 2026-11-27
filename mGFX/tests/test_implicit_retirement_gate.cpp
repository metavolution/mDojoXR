#include "ImplicitRetirementGate.h"
#include "mgfx/vk/CheckedRetirement.h"

#include <cassert>
#include <iostream>
#include <vector>

namespace {
VkResult nextResult = VK_SUCCESS;
int waitCalls = 0;
VkDevice observedDevice = VK_NULL_HANDLE;

VKAPI_ATTR VkResult VKAPI_CALL fakeWait(VkDevice device) {
    ++waitCalls;
    observedDevice = device;
    return nextResult;
}
}

int main() {
    int deviceIdentity = 0;
    const auto device = reinterpret_cast<VkDevice>(&deviceIdentity);
    const auto wait = [&]() noexcept {
        return mgfx::vk::checkedDeviceWaitIdle(device, fakeWait);
    };

    for (VkResult error : {VK_ERROR_DEVICE_LOST, VK_ERROR_OUT_OF_HOST_MEMORY,
                           VK_TIMEOUT}) {
        epi_sculpt::ImplicitRetirementGate gate;
        nextResult = error;
        waitCalls = 0;
        int ownerIdentity = 17;
        int descriptorIdentity = 23;
        int replacementCalls = 0;
        const auto replace = [&] {
            ++replacementCalls;
            ownerIdentity = 18;
            descriptorIdentity = 24;
            return true;
        };
        // Real native-call wrapper -> real production gate -> replacement closure.
        assert(!gate.replaceAfterRetirement(wait, replace));
        assert(observedDevice == device && waitCalls == 1);
        assert(gate.stopped() && gate.result() == error);
        assert(ownerIdentity == 17 && descriptorIdentity == 23 && replacementCalls == 0);
        // Even if a later wait could succeed, this failed session cannot retry.
        nextResult = VK_SUCCESS;
        assert(!gate.replaceAfterRetirement(wait, replace));
        assert(waitCalls == 1 && replacementCalls == 0 && gate.result() == error);
    }

    epi_sculpt::ImplicitRetirementGate gate;
    nextResult = VK_SUCCESS;
    waitCalls = 0;
    std::vector<int> events;
    assert(gate.replaceAfterRetirement(
        [&] { events.push_back(1); return wait(); },
        [&] {
            events.push_back(2); // release importer
            events.push_back(3); // release exporter
            events.push_back(4); // publish replacement
            return true;
        }));
    assert((events == std::vector<int>{1, 2, 3, 4}));
    assert(waitCalls == 1 && !gate.stopped() && gate.result() == VK_SUCCESS);

    // An allocation failure after successful retirement is not a device error;
    // it retains the caller's existing allocation-backoff policy.
    assert(!gate.replaceAfterRetirement(wait, [] { return false; }));
    assert(!gate.stopped());
    assert(gate.replaceAfterRetirement(wait, [] { return true; }));

    const int callsBeforeInvalid = waitCalls;
    assert(mgfx::vk::checkedDeviceWaitIdle(VK_NULL_HANDLE, fakeWait)
        == VK_ERROR_INITIALIZATION_FAILED);
    assert(mgfx::vk::checkedDeviceWaitIdle(device, nullptr)
        == VK_ERROR_INITIALIZATION_FAILED);
    assert(waitCalls == callsBeforeInvalid);
    std::cout << "Implicit retirement gate checks passed\n";
}
