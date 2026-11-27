#pragma once

#include <array>
#include <cstdint>

namespace mgfx::vk {

// Source of the resolved render view, not proof of tracking quality, native
// submission, compositor display, or a measurement of motion-to-photon time.
enum class RecordedViewOrigin : std::uint8_t {
    Unknown, DesktopCamera, LiveOpenXr, SyntheticDiagnostic
};

[[nodiscard]] constexpr const char* recordedViewOriginName(RecordedViewOrigin origin) noexcept {
    switch(origin) {
        case RecordedViewOrigin::DesktopCamera:return "desktop_camera";
        case RecordedViewOrigin::LiveOpenXr:return "live_openxr";
        case RecordedViewOrigin::SyntheticDiagnostic:return "synthetic_diagnostic";
        case RecordedViewOrigin::Unknown:return "unknown";
    }
    return "unknown";
}

// Do not infer a live origin from an absent diagnostic recipe. Inconsistent
// transport/pose combinations and missing camera input remain unknown.
[[nodiscard]] constexpr RecordedViewOrigin resolvedViewOrigin(
    bool usesOpenXr,bool hasXrPose,bool hasCamera,RecordedViewOrigin xrOrigin) noexcept {
    if(!hasCamera)return RecordedViewOrigin::Unknown;
    if(!usesOpenXr)return hasXrPose ? RecordedViewOrigin::Unknown : RecordedViewOrigin::DesktopCamera;
    if(!hasXrPose)return RecordedViewOrigin::Unknown;
    if(xrOrigin==RecordedViewOrigin::LiveOpenXr || xrOrigin==RecordedViewOrigin::SyntheticDiagnostic)
        return xrOrigin;
    return RecordedViewOrigin::Unknown;
}

struct RecordedViewOrigins {
    static constexpr std::uint32_t kMaxViews=2;
    std::uint32_t viewCount=0;
    std::array<RecordedViewOrigin,kMaxViews> eyes{};

    // Coverage only: callers must separately check sampled/submitted/outcome.
    // Mixed known origins stay distinct in eyes rather than being collapsed.
    [[nodiscard]] constexpr bool complete() const noexcept {
        if(viewCount==0 || viewCount>kMaxViews)return false;
        for(std::uint32_t i=0;i<viewCount;++i)
            if(eyes[i]!=RecordedViewOrigin::DesktopCamera && eyes[i]!=RecordedViewOrigin::LiveOpenXr &&
               eyes[i]!=RecordedViewOrigin::SyntheticDiagnostic)return false;
        for(std::uint32_t i=viewCount;i<kMaxViews;++i)
            if(eyes[i]!=RecordedViewOrigin::Unknown)return false;
        return true;
    }
    bool operator==(const RecordedViewOrigins&) const = default;
};
}
