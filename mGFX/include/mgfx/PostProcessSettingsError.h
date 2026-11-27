#pragma once

#include <stdexcept>

namespace mgfx {

enum class PostProcessSettingsRejection {
    HdrFormatRequiresReconstruction,
    AutoExposureRequiresReconstruction,
    AutoExposureIncompatibleWithDirect,
    DirectTonemapRequiresReconstruction,
    DirectDitherIncompatibleWithComposite,
};

// Runtime setters cannot replace construction-owned resources. Callers can
// choose reconstruction from this reason without parsing exception text.
class PostProcessSettingsError : public std::invalid_argument {
public:
    explicit PostProcessSettingsError(PostProcessSettingsRejection reason)
        : std::invalid_argument(message(reason)), m_reason(reason) {}

    [[nodiscard]] PostProcessSettingsRejection reason() const noexcept {
        return m_reason;
    }

private:
    static const char* message(PostProcessSettingsRejection reason) noexcept {
        switch (reason) {
        case PostProcessSettingsRejection::HdrFormatRequiresReconstruction:
            return "Changing the owned HDR format requires presentation reconstruction";
        case PostProcessSettingsRejection::AutoExposureRequiresReconstruction:
            return "Enabling unowned auto-exposure resources requires presentation reconstruction";
        case PostProcessSettingsRejection::AutoExposureIncompatibleWithDirect:
            return "Auto exposure is incompatible with the accepted direct presentation path";
        case PostProcessSettingsRejection::DirectTonemapRequiresReconstruction:
            return "Changing the specialized direct tone-map curve requires presentation reconstruction";
        case PostProcessSettingsRejection::DirectDitherIncompatibleWithComposite:
            return "Disabling direct output dither requires an accepted direct presentation path";
        }
        return "Unsupported post-process settings mutation";
    }

    PostProcessSettingsRejection m_reason;
};

}  // namespace mgfx
