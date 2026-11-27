#pragma once

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace mgfx {
// Recording-local facts from actual resolved panel draw items. This value has
// no completion authority until the corresponding capture submission retires.
struct DigitalPanelFrameSample {
    std::array<std::uint64_t,8> contentIds{};
    std::uint32_t count=0;
    double logicalSeconds=0;

    [[nodiscard]] bool empty() const noexcept {
        if (count!=0 || logicalSeconds!=0) return false;
        for (auto id:contentIds) if (id!=0) return false;
        return true;
    }
    [[nodiscard]] bool valid() const noexcept {
        if (!count || count>contentIds.size() || !std::isfinite(logicalSeconds) ||
            std::abs(logicalSeconds)>1099511627776.0) return false;
        for (std::size_t i=0;i<contentIds.size();++i) {
            if (i<count) {
                if (!contentIds[i] || (i && contentIds[i]<=contentIds[i-1])) return false;
            } else if (contentIds[i]) return false;
        }
        return true;
    }
    // Order-independent, allocation-free collection. Failure leaves the
    // original sample untouched, including on duplicate or mixed time.
    [[nodiscard]] bool add(std::uint64_t id,double seconds) noexcept {
        if (!id || !std::isfinite(seconds) || std::abs(seconds)>1099511627776.0 ||
            count>=contentIds.size() || (count? !valid():!empty())) return false;
        if (count && std::bit_cast<std::uint64_t>(seconds)!=std::bit_cast<std::uint64_t>(logicalSeconds)) return false;
        std::size_t at=0;
        while (at<count && contentIds[at]<id) ++at;
        if (at<count && contentIds[at]==id) return false;
        for (std::size_t i=count;i>at;--i) contentIds[i]=contentIds[i-1];
        contentIds[at]=id; ++count; logicalSeconds=seconds;
        return true;
    }
    bool operator==(const DigitalPanelFrameSample&) const = default;
};
} // namespace mgfx
