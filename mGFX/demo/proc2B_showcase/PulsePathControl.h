#pragma once

// Host-owned hot control. Holds only a path and key-edge state; it cannot queue
// generation work or own native resources. Kept separate from GLFW for CPU tests.
#include <optional>
#include <string_view>

#include "mgfx/procedural2B/surfaces/LivingMaterialCompiler.h"

namespace mgfx::proc2b_showcase {

class PulsePathControl {
public:
    using Path = procedural2B::surfaces::LivingPulsePath;
    static constexpr std::string_view kOption = "--pulsepath=";

    explicit PulsePathControl(Path initial = Path::Loop) noexcept : m_path(initial) {}

    [[nodiscard]] static constexpr std::optional<Path> parseValue(std::string_view value) noexcept {
        if (value == "loop") return Path::Loop;
        if (value == "pingpong") return Path::PingPong;
        return std::nullopt;
    }

    [[nodiscard]] static constexpr bool isOption(std::string_view arg) noexcept {
        return arg == "--pulsepath" || arg.starts_with(kOption);
    }

    [[nodiscard]] static constexpr std::optional<Path> parseOption(std::string_view arg) noexcept {
        if (!arg.starts_with(kOption)) return std::nullopt;
        return parseValue(arg.substr(kOption.size()));
    }

    // One change per press, regardless of frame rate or OS key repeat.
    [[nodiscard]] bool updateToggle(bool down) noexcept {
        const bool pressed = down && !m_held;
        m_held = down;
        if (pressed) m_path = m_path == Path::Loop ? Path::PingPong : Path::Loop;
        return pressed;
    }

    [[nodiscard]] Path path() const noexcept { return m_path; }
    [[nodiscard]] const char* label() const noexcept {
        return m_path == Path::PingPong ? "pingpong" : "loop";
    }

private:
    Path m_path;
    bool m_held = false;
};

} // namespace mgfx::proc2b_showcase
