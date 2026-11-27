#pragma once

// Linux-kernel-inspired Kconfig module registry for `mgfx::procedural2B`.
//
// Exposes both compile-time capability macros (`<mgfx/procedural2B/Proc2BConfig.h>`)
// and a lightweight runtime introspection table so worlds, demos, and diagnostic
// tools can query which synthesis subsystems are compiled into the active binary.

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "mgfx/procedural2B/Proc2BConfig.h"

namespace mgfx::procedural2B {

enum class ModuleId : std::uint8_t {
    Core        = 0,
    Math        = 1,
    Patterns    = 2,
    Surfaces    = 3,
    Geometry    = 4,
    Botany      = 5,
    Environment = 6,
    Worlds      = 7,
    Count       = 8,
};

struct ModuleDescriptor {
    ModuleId id = ModuleId::Core;
    std::string_view name;
    std::string_view kconfigOption;
    std::string_view description;
    std::uint32_t version = 1;
    bool compiledIn = false;
};

[[nodiscard]] std::span<const ModuleDescriptor> moduleTable() noexcept;
[[nodiscard]] bool isModuleCompiled(ModuleId id) noexcept;
[[nodiscard]] std::string kconfigModuleSummary();

} // namespace mgfx::procedural2B
