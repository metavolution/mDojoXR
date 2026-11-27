#pragma once
namespace mgfx::vk {
class FrameLoop {
public:
    bool active = false;
    [[nodiscard]] bool frameActive() const noexcept { return active; }
};
}
