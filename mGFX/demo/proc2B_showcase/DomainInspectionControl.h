#pragma once

// Presentation-only solo selection. Stores an index, never a borrowed domain
// name or scene owner. Replacement selection is prepared privately and committed
// only after native generation publication.
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

namespace mgfx::proc2b_showcase {

class DomainInspectionControl {
public:
    [[nodiscard]] std::optional<std::size_t> selected() const noexcept {
        return m_slot == 0 ? std::nullopt : std::optional<std::size_t>(m_slot - 1);
    }
    [[nodiscard]] bool visible(std::size_t domain) const noexcept {
        return m_slot == 0 || m_slot - 1 == domain;
    }
    // Resolve once per draw, then replay each phase over this same borrowed
    // view. Solo work visits one domain instead of scanning hidden domains in
    // every phase. No elements are copied; the caller retains their lifetime.
    template<class Domain, std::size_t Extent>
    [[nodiscard]] std::span<Domain> visibleDomains(std::span<Domain, Extent> domains) const noexcept {
        if (m_slot == 0) return domains;
        const auto index = m_slot - 1;
        return index < domains.size() ? domains.subspan(index, 1) : domains.first(0);
    }
    // Resolve against the actual completed CPU composition before native startup.
    // Unknown names leave selection unchanged; "all" is the full-scene default.
    [[nodiscard]] bool selectNamed(std::string_view name,
                                  std::span<const std::string_view> domains) noexcept {
        if (name == "all") { reset(); return true; }
        for (std::size_t i = 0; i < domains.size(); ++i) {
            if (domains[i] == name) { m_slot = i + 1; return true; }
        }
        return false;
    }
    [[nodiscard]] bool updateNext(bool down, std::size_t domainCount) noexcept {
        const bool pressed = down && !m_held;
        m_held = down;
        if (!pressed || domainCount == 0) return false;
        // Avoid count+1 arithmetic; even the full size_t range stays representable.
        m_slot = m_slot >= domainCount ? 0 : m_slot + 1;
        return true;
    }
    // Preserve focus by semantic ID, not a slot that could name another layer
    // after regeneration. The returned copy owns no views into either list.
    [[nodiscard]] DomainInspectionControl forReplacement(
        std::span<const std::string_view> currentDomains,
        std::span<const std::string_view> replacementDomains) const noexcept {
        auto candidate = *this;
        candidate.reset();
        const auto previous = selected();
        if (previous && *previous < currentDomains.size())
            (void)candidate.selectNamed(currentDomains[*previous], replacementDomains);
        return candidate;
    }
    // Keep the held-key latch: publishing while Tab is down is not a new press.
    void reset() noexcept { m_slot = 0; }

private:
    std::size_t m_slot = 0;
    bool m_held = false;
};

} // namespace mgfx::proc2b_showcase
