#pragma once

#include <cmath>
#include <cstddef>
#include <limits>

namespace mdojo {

inline constexpr const char* kAttackSchedulePolicyName = "fair-pressure-v1";

// One arena-local reservation. Roster indices are valid until arena reset;
// a launched bolt owns pressure independently of its shooter's later lifetime.
class AttackScheduleState {
public:
    static constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();

    [[nodiscard]] bool ready() const noexcept { return m_actor == kNone && m_delay <= 0.0f; }
    [[nodiscard]] std::size_t actor() const noexcept { return m_actor; }
    [[nodiscard]] std::size_t bolt() const noexcept { return m_bolt; }
    [[nodiscard]] bool launched() const noexcept { return m_launched; }
    [[nodiscard]] float delay() const noexcept { return m_delay; }
    [[nodiscard]] std::size_t cursor(std::size_t count) const noexcept {
        return count == 0 ? 0 : m_cursor % count;
    }

    void advance(float dt) noexcept {
        if (m_actor != kNone || !std::isfinite(dt) || dt <= 0.0f) return;
        m_delay = dt >= m_delay ? 0.0f : m_delay - dt;
    }

    [[nodiscard]] bool admit(std::size_t actor, std::size_t count,
                             std::size_t bolt = kNone) noexcept {
        if (!ready() || actor >= count) return false;
        m_actor = actor;
        m_bolt = bolt;
        m_launched = false;
        m_cursor = actor + 1 == count ? 0 : actor + 1;
        return true;
    }

    [[nodiscard]] bool launch(std::size_t actor, std::size_t bolt) noexcept {
        if (m_actor != actor || m_bolt != bolt || bolt == kNone || m_launched) return false;
        m_launched = true;
        return true;
    }

    void releaseActor(std::size_t actor, float cooldown) noexcept {
        // A returned shot can kill this shooter while its earlier hostile bolt
        // is still flying. Death releases a rev/reservation, never that bolt.
        if (m_actor == actor && !m_launched) clear(cooldown);
    }

    void releaseBolt(std::size_t bolt, float cooldown) noexcept {
        if (m_launched && m_bolt == bolt) clear(cooldown);
    }

    void quiesce(float minimumDelay) noexcept {
        const float retained = m_delay;
        clear(minimumDelay);
        if (retained > m_delay) m_delay = retained;
    }

    void reset() noexcept { *this = {}; }

private:
    void clear(float cooldown) noexcept {
        m_actor = m_bolt = kNone;
        m_launched = false;
        m_delay = std::isfinite(cooldown) && cooldown > 0.0f ? cooldown : 0.0f;
    }

    std::size_t m_actor = kNone;
    std::size_t m_bolt = kNone;
    std::size_t m_cursor = 0;
    float m_delay = 0.0f;
    bool m_launched = false;
};

} // namespace mdojo
