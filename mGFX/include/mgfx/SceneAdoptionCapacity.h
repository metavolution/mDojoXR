#pragma once

#include <stdexcept>

namespace mgfx {

// CPU admission and Engine share this error without sharing the renderer facade.
// Admission policy rejection is separate from decoder corruption/native faults.
class SceneAdoptionCapacityError : public std::runtime_error {
public:
    explicit SceneAdoptionCapacityError(const char* message) : std::runtime_error(message) {}
};

} // namespace mgfx
