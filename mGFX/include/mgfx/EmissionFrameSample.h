#pragma once

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace mgfx {
// Encoded per-draw GPU parameters, rather than an authored motion recipe.
struct EmissionPathTravelSample {
    bool enabled=false;
    float phase=0,amplitude=0,halfWindow=0;
    bool closedLoop=false;

    [[nodiscard]] bool empty() const noexcept {
        return !enabled && std::bit_cast<std::uint32_t>(phase)==0 &&
               std::bit_cast<std::uint32_t>(amplitude)==0 &&
               std::bit_cast<std::uint32_t>(halfWindow)==0 && !closedLoop;
    }
    [[nodiscard]] bool valid() const noexcept {
        return enabled && std::isfinite(phase) && phase>=0.f && phase<1.f &&
               std::isfinite(amplitude) && amplitude>=0.f && amplitude<=.5f &&
               std::isfinite(halfWindow) && halfWindow>=.025f && halfWindow<=.25f;
    }
    bool operator==(const EmissionPathTravelSample&) const = default;
};
// Translation resolved at the draw boundary, in the same units as the draw.
struct EmissionOffsetSample {
    bool enabled=false;
    float x=0,y=0;

    [[nodiscard]] bool empty() const noexcept {
        return !enabled && std::bit_cast<std::uint32_t>(x)==0 &&
               std::bit_cast<std::uint32_t>(y)==0;
    }
    [[nodiscard]] bool valid() const noexcept {
        return enabled && std::isfinite(x) && std::abs(x)<=.15f &&
               std::isfinite(y) && std::abs(y)<=.075f;
    }
    bool operator==(const EmissionOffsetSample&) const = default;
};
// Positive radial XY scaling, resolved about a content-space centre at enqueue.
// Disabled records are all zero; they cannot smuggle an unreported transform.
struct EmissionScaleSample {
    bool enabled=false;
    float factor=0,centerX=0,centerY=0;
    [[nodiscard]] bool empty() const noexcept {
        return !enabled && std::bit_cast<std::uint32_t>(factor)==0 &&
            std::bit_cast<std::uint32_t>(centerX)==0 && std::bit_cast<std::uint32_t>(centerY)==0;
    }
    [[nodiscard]] bool valid() const noexcept {
        return enabled && std::isfinite(factor) && factor>=.25f && factor<=1.f &&
            std::isfinite(centerX) && std::abs(centerX)<=1000.f &&
            std::isfinite(centerY) && std::abs(centerY)<=1000.f;
    }
    bool operator==(const EmissionScaleSample&) const = default;
};
// A bounded record of resolved draw modulation collected for one frame.
// This value alone is not completion authority: a capture may claim it only
// after the corresponding submitted readback has retired.
struct EmissionFrameSample {
    std::array<std::uint64_t,8> contentIds{};
    std::array<float,8> gains{};
    std::uint32_t count=0;
    double logicalSeconds=0;
    std::array<EmissionPathTravelSample,8> pathTravels{};
    std::array<EmissionOffsetSample,8> offsets{};
    std::array<EmissionScaleSample,8> scales{};

    [[nodiscard]] bool empty() const noexcept {
        if(count!=0 || logicalSeconds!=0)return false;
        for(std::size_t i=0;i<contentIds.size();++i)
            if(contentIds[i]!=0 || std::bit_cast<std::uint32_t>(gains[i])!=0 || !pathTravels[i].empty() || !offsets[i].empty() || !scales[i].empty())return false;
        return true;
    }
    [[nodiscard]] bool valid() const noexcept {
        if(!count || count>contentIds.size() || !std::isfinite(logicalSeconds) ||
           std::abs(logicalSeconds)>1099511627776.0)return false;
        for(std::size_t i=0;i<contentIds.size();++i) {
            if(i<count) {
                if(!contentIds[i] || (i && contentIds[i]<=contentIds[i-1]) ||
                   !std::isfinite(gains[i]) || gains[i]<0.f || gains[i]>16.f ||
                   (!pathTravels[i].empty() && !pathTravels[i].valid()) ||
                   (!offsets[i].empty() && !offsets[i].valid()) ||
                   (!scales[i].empty() && !scales[i].valid()) ||
                   (unsigned(pathTravels[i].enabled)+unsigned(offsets[i].enabled)+unsigned(scales[i].enabled)>1))return false;
            } else if(contentIds[i]!=0 || std::bit_cast<std::uint32_t>(gains[i])!=0 || !pathTravels[i].empty() || !offsets[i].empty() || !scales[i].empty())return false;
        }
        return true;
    }
    [[nodiscard]] bool hasPathTravel() const noexcept {
        for(std::size_t i=0;i<count && i<pathTravels.size();++i)
            if(pathTravels[i].enabled)return true;
        return false;
    }
    [[nodiscard]] bool hasOffsets() const noexcept {
        for(std::size_t i=0;i<count && i<offsets.size();++i)
            if(offsets[i].enabled)return true;
        return false;
    }
    [[nodiscard]] bool hasScales() const noexcept {
        for(std::size_t i=0;i<count && i<scales.size();++i)
            if(scales[i].enabled)return true;
        return false;
    }
    // Order-independent and allocation-free. Every failure leaves all fields
    // unchanged, including a malformed existing sample or a mixed clock bit.
    [[nodiscard]] bool add(std::uint64_t id,double seconds,float gain,
                           EmissionPathTravelSample pathTravel={},
                           EmissionOffsetSample offset={}, EmissionScaleSample scale={}) noexcept {
        if(!id || !std::isfinite(seconds) || std::abs(seconds)>1099511627776.0 ||
           !std::isfinite(gain) || gain<0.f || gain>16.f || count>=contentIds.size() ||
           (!pathTravel.empty() && !pathTravel.valid()) ||
           (!offset.empty() && !offset.valid()) || (!scale.empty() && !scale.valid()) ||
           (unsigned(pathTravel.enabled)+unsigned(offset.enabled)+unsigned(scale.enabled)>1) ||
           (count ? !valid() : !empty()))return false;
        if(count && std::bit_cast<std::uint64_t>(seconds)!=std::bit_cast<std::uint64_t>(logicalSeconds))return false;
        std::size_t at=0;
        while(at<count && contentIds[at]<id)++at;
        if(at<count && contentIds[at]==id)return false;
        for(std::size_t i=count;i>at;--i) {contentIds[i]=contentIds[i-1];gains[i]=gains[i-1];pathTravels[i]=pathTravels[i-1];offsets[i]=offsets[i-1];scales[i]=scales[i-1];}
        contentIds[at]=id;gains[at]=gain;pathTravels[at]=pathTravel;offsets[at]=offset;scales[at]=scale;++count;logicalSeconds=seconds;
        return true;
    }
    bool operator==(const EmissionFrameSample&) const = default;
};
} // namespace mgfx
