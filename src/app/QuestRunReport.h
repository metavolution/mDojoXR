#pragma once

// The native root consumes this value after all app-owned lifetimes unwind.
// Active termination, retirement and aggregate finalization status are separate
// facts: an exit code alone cannot identify an artifact or native failure.

#include <cstdint>
#include <type_traits>

#include "app/OperationalFailure.h"
#include "app/PresentationRetirement.h"
#include "session/SessionTermination.h"

namespace mdojo {

struct QuestRunReport {
    // A late operational failure can follow successful durable finalization.
    // Publish its process failure and sticky first cause together, without
    // changing the already-resolved termination, retirement or completion facts.
    void failOperation(OperationalFailureStage stage, const char* message,
                       const char* detail = nullptr,
                       OperationalResultKind kind = OperationalResultKind::None,
                       std::int32_t code = 0, std::uint32_t nativeStage = 0) noexcept {
        firstFailure.record(stage, message, detail, kind, code, nativeStage);
        exitStatus = 1;
    }

    int exitStatus = 1;
    OperationalFailure firstFailure{};
    bool hasActiveTermination = false;
    SessionTerminationReason activeTermination = SessionTerminationReason::WindowClosed;
    PresentationRetirementReceipt retirement{};
    bool finalizationAttempted = false;
    bool finalizationCompleted = false;
};

static_assert(std::is_trivially_copyable_v<QuestRunReport>);

}  // namespace mdojo
