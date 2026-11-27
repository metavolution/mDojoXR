#pragma once

// Showcase-only presentation state. Fixed views make surface/plant comparisons
// repeatable while resident animation or cold content changes independently.
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

#include "mgfx/Camera.h"

namespace mgfx::proc2b_showcase {

class InspectionViewControl {
public:
    enum class View : std::uint8_t { Orbit, Front, Garden, Ceiling, Floor };
    static constexpr std::string_view kOption = "--view=";

    explicit InspectionViewControl(View initial = View::Orbit) noexcept
        : m_view(static_cast<unsigned>(initial) <= static_cast<unsigned>(View::Floor)
                     ? initial : View::Orbit) {}

    [[nodiscard]] static constexpr bool isOption(std::string_view arg) noexcept {
        return arg == "--view" || arg.starts_with(kOption);
    }

    [[nodiscard]] static constexpr std::optional<View> parseOption(std::string_view arg) noexcept {
        if (!arg.starts_with(kOption)) return std::nullopt;
        const auto value = arg.substr(kOption.size());
        if (value == "orbit") return View::Orbit;
        if (value == "front") return View::Front;
        if (value == "garden") return View::Garden;
        if (value == "ceiling") return View::Ceiling;
        if (value == "floor") return View::Floor;
        return std::nullopt;
    }

    [[nodiscard]] bool updateNext(bool down) noexcept {
        const bool pressed = down && !m_held;
        m_held = down;
        if (pressed) {
            switch (m_view) {
                case View::Orbit: m_view = View::Front; break;
                case View::Front: m_view = View::Garden; break;
                case View::Garden: m_view = View::Ceiling; break;
                case View::Ceiling: m_view = View::Floor; break;
                case View::Floor: m_view = View::Orbit; break;
            }
        }
        return pressed;
    }

    [[nodiscard]] View view() const noexcept { return m_view; }
    [[nodiscard]] const char* label() const noexcept {
        switch (m_view) {
            case View::Orbit: return "orbit";
            case View::Front: return "front";
            case View::Garden: return "garden";
            case View::Ceiling: return "ceiling";
            case View::Floor: return "floor";
        }
        return "orbit";
    }

    // floorY/centerZ come from the admitted WorldIntent. Camera motion uses the
    // existing host elapsed time; this adds no animation clock or simulation step.
    [[nodiscard]] Camera camera(double elapsedSeconds, float floorY = 0.0f,
                                float centerZ = -2.0f) const noexcept {
        Camera result;
        result.fovYRad = math::radians(55.0f);
        switch (m_view) {
            case View::Orbit: {
                // Retain the original modern showcase orbit at its default frame.
                const float t = std::isfinite(elapsedSeconds) &&
                    std::abs(elapsedSeconds) <= std::numeric_limits<float>::max()
                    ? static_cast<float>(elapsedSeconds) : 0.0f;
                const float angle = 0.16f * std::sin(t * 0.25f);
                result.eye = {std::sin(angle) * 3.2f,
                              1.75f + 0.15f * std::sin(t * 0.4f), 3.6f};
                result.target = {0.0f, 1.35f, -4.5f};
                break;
            }
            case View::Front:
                result.eye = {0.0f, 1.65f, 4.5f};
                result.target = {0.0f, 1.35f, -5.0f};
                break;
            case View::Garden:
                result.eye = {-4.2f, 1.35f, -4.0f};
                result.target = {-6.3f, 1.3f, -6.0f};
                break;
            case View::Ceiling:
                result.eye = {0.0f, 1.65f, 1.0f};
                result.target = {0.0f, 5.0f, -3.0f};
                break;
            case View::Floor:
                result.eye = {0.0f, 1.4f, 1.0f};
                result.target = {0.0f, 0.0f, -6.0f};
                break;
        }
        // Translate both endpoints once to retain the authored framing at
        // ordinary world scales. Extreme finite offsets can collapse float
        // differences; capture owners must admit the resulting camera basis.
        const math::vec3 offset(0.0f, floorY, centerZ + 2.0f);
        result.eye += offset;
        result.target += offset;
        return result;
    }

private:
    View m_view;
    bool m_held = false;
};

} // namespace mgfx::proc2b_showcase
