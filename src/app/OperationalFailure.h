#pragma once

// Copy the first operational failure before its producer/exception expires.
// This is diagnostic evidence, independent of session termination and cleanup.
// Fixed storage makes reporting safe without an allocator or borrowed strings.

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace mdojo {

enum class OperationalFailureStage : std::uint8_t {
    None,
    AndroidStartup,
    PresentationPreparation,
    SessionPreparation,
    SessionExecution,
    OpenXRFramePreparation,
    TrackingCapture,
    PresentationRecovery,
    PresentationRetirement,
    SessionFinalization,
};

enum class OperationalResultKind : std::uint8_t {
    None,
    Vulkan,
    OpenXR,
    // Recovery receipts can contain policy-generated VkResult values. Do not
    // present those as proof that a particular native API call failed.
    RecoveryResult,
};

struct OperationalFailure {
    OperationalFailureStage stage = OperationalFailureStage::None;
    OperationalResultKind resultKind = OperationalResultKind::None;
    std::int32_t result = 0;
    std::uint32_t nativeStage = 0;  // XRFrameStage, when resultKind is OpenXR.
    std::array<char, 256> message{};
    std::array<char, 128> detail{};
    bool textTruncated = false;

    [[nodiscard]] bool present() const noexcept {
        return stage != OperationalFailureStage::None;
    }

    void record(OperationalFailureStage failureStage,
                const char* failureMessage,
                const char* failureDetail = nullptr,
                OperationalResultKind kind = OperationalResultKind::None,
                std::int32_t code = 0,
                std::uint32_t apiStage = 0) noexcept {
        if (present() || failureStage == OperationalFailureStage::None) return;
        stage = failureStage;
        resultKind = kind;
        result = code;
        nativeStage = apiStage;
        copyText(message, failureMessage);
        copyText(detail, failureDetail);
    }

private:
    template <std::size_t N>
    void copyText(std::array<char, N>& destination, const char* source) noexcept {
        if (source == nullptr) return;
        std::size_t count = 0;
        while (count + 1 < N && source[count] != '\0') {
            destination[count] = source[count];
            ++count;
        }
        destination[count] = '\0';
        textTruncated = textTruncated || source[count] != '\0';
    }
};

inline const char* operationalFailureStageName(OperationalFailureStage stage) noexcept {
    switch (stage) {
        case OperationalFailureStage::None: return "none";
        case OperationalFailureStage::AndroidStartup: return "android-startup";
        case OperationalFailureStage::PresentationPreparation: return "presentation-preparation";
        case OperationalFailureStage::SessionPreparation: return "session-preparation";
        case OperationalFailureStage::SessionExecution: return "session-execution";
        case OperationalFailureStage::OpenXRFramePreparation: return "xr-frame-preparation";
        case OperationalFailureStage::TrackingCapture: return "tracking-capture";
        case OperationalFailureStage::PresentationRecovery: return "presentation-recovery";
        case OperationalFailureStage::PresentationRetirement: return "presentation-retirement";
        case OperationalFailureStage::SessionFinalization: return "session-finalization";
    }
    return "unknown";
}

inline const char* operationalResultKindName(OperationalResultKind kind) noexcept {
    switch (kind) {
        case OperationalResultKind::None: return "none";
        case OperationalResultKind::Vulkan: return "vulkan";
        case OperationalResultKind::OpenXR: return "openxr";
        case OperationalResultKind::RecoveryResult: return "recovery-result";
    }
    return "unknown";
}

static_assert(std::is_trivially_copyable_v<OperationalFailure>);

}  // namespace mdojo
