#pragma once

#include <chrono>
#include <cmath>
#include <cstdint>
#include <future>
#include <limits>
#include <memory>
#include <optional>
#include <utility>

#include "app/PresentationCaptureStamp.h"
#include "render/ScreenshotPublicationReceipt.h"

// App-owned terminal state for an explicitly requested desktop screenshot.
// FrameLoop owns native readback and callback delivery; this value only turns
// those facts into one clear operator/process outcome. It deliberately has no
// tracking, gameplay, recording, or persistence dependency.

namespace mdojo {

enum class ScreenshotEvidenceStatus {
    NotRequested,
    PendingTarget,
    Scheduled,
    AwaitingCompletion,
    AdmissionRejected,
    ReadbackFailed,
    Cancelled,
    PublicationFailed,
    BindingFailed,
    Published,
    NotReached,
    TargetFrameSkipped,
};

class ScreenshotEvidence {
public:
    struct AsyncPublicationResult {
        bool published = false;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::optional<ScreenshotPublicationReceipt> receipt;
    };

    explicit ScreenshotEvidence(int targetFrame,bool timed = false)
        : m_requested(timed || targetFrame > 0),
          m_status(timed ? ScreenshotEvidenceStatus::PendingTarget :
                   m_requested ? ScreenshotEvidenceStatus::Scheduled : ScreenshotEvidenceStatus::NotRequested),
          m_detail(timed ? "pending-target" : m_requested ? "scheduled" : "not-requested"),
          m_targetFrame(!timed && targetFrame>0 ? static_cast<std::uint32_t>(targetFrame) : 0) {}

    [[nodiscard]] bool requested() const noexcept { return m_requested; }
    [[nodiscard]] bool awaitingCompletion() const noexcept {
        return m_status == ScreenshotEvidenceStatus::AwaitingCompletion;
    }
    [[nodiscard]] bool succeeded() const noexcept {
        return m_status == ScreenshotEvidenceStatus::Published;
    }
    [[nodiscard]] ScreenshotEvidenceStatus status() const noexcept { return m_status; }
    [[nodiscard]] std::uint32_t targetFrame() const noexcept { return m_targetFrame; }
    // Timed runs choose exactly one frame; admission cannot be silently moved
    // to a later frame after that step has been selected.
    [[nodiscard]] bool selectTargetFrame(std::uint32_t frame) noexcept {
        if (m_status != ScreenshotEvidenceStatus::PendingTarget || frame == 0 ||
            frame > static_cast<std::uint32_t>(std::numeric_limits<int>::max())) return false;
        m_targetFrame = frame;
        m_status = ScreenshotEvidenceStatus::Scheduled;
        m_detail = "scheduled";
        return true;
    }
    [[nodiscard]] const char* detailName() const noexcept { return m_detail; }
    // Copied image facts from successful publication, independent of optional
    // renderer provenance. Zero means no published extent was supplied.
    [[nodiscard]] std::uint32_t publishedWidth() const noexcept { return m_publishedWidth; }
    [[nodiscard]] std::uint32_t publishedHeight() const noexcept { return m_publishedHeight; }
    [[nodiscard]] const ScreenshotPublicationReceipt* publicationReceipt() const noexcept {
        return m_publicationReceipt ? &*m_publicationReceipt : nullptr;
    }
    [[nodiscard]] const PresentationCaptureStamp* captureStamp() const noexcept {
        return m_captureStamp ? &*m_captureStamp : nullptr;
    }

    [[nodiscard]] bool hasPendingAsyncPublication() const noexcept {
        return m_asyncPublication && !m_asyncPublication->settled && m_asyncPublication->future.valid();
    }

    template <typename Fn>
    void beginAsyncPublication(Fn&& task) {
        if (!awaitingCompletion() || hasPendingAsyncPublication()) return;
        using TaskType = std::decay_t<Fn>;
        auto taskPtr = std::make_shared<TaskType>(std::forward<Fn>(task));
        try {
            auto state = std::make_shared<AsyncPublicationState>();
            state->future = std::async(std::launch::async, [taskPtr]() -> AsyncPublicationResult {
                return (*taskPtr)();
            });
            m_asyncPublication = std::move(state);
        } catch (...) {
            try {
                AsyncPublicationResult r = (*taskPtr)();
                markPublication(r.published, r.width, r.height, std::move(r.receipt));
            } catch (...) {
                markPublication(false);
            }
        }
    }

    void settleAsyncPublication() noexcept {
        if (!m_asyncPublication) return;
        if (!m_asyncPublication->settled) {
            m_asyncPublication->settled = true;
            try {
                if (m_asyncPublication->future.valid()) {
                    m_asyncPublication->result = m_asyncPublication->future.get();
                }
            } catch (...) {
                m_asyncPublication->result = AsyncPublicationResult{};
            }
        }
        if (m_asyncPublication->result) {
            auto& r = *m_asyncPublication->result;
            markPublication(r.published, r.width, r.height, r.receipt);
        } else {
            markPublication(false);
        }
        m_asyncPublication.reset();
    }

    bool pollAsyncPublication() noexcept {
        if (!hasPendingAsyncPublication()) {
            if (m_asyncPublication && m_asyncPublication->settled) {
                settleAsyncPublication();
                return true;
            }
            return false;
        }
        if (m_asyncPublication->future.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            settleAsyncPublication();
            return true;
        }
        return false;
    }

    void markAdmission(bool accepted, PresentationCaptureStamp stamp,
                       const char* rejectedDetail = "admission-rejected") {
        if (m_status != ScreenshotEvidenceStatus::Scheduled) return;
        m_status = accepted ? ScreenshotEvidenceStatus::AwaitingCompletion
                            : ScreenshotEvidenceStatus::AdmissionRejected;
        m_detail = accepted ? "awaiting-readback" : rejectedDetail;
        if (accepted) {
            m_captureStamp = std::move(stamp);
        } else {
            m_captureStamp.reset();
        }
    }

    void markReadbackFailure(bool cancelled,
                             const char* failedDetail = "readback-failed") noexcept {
        if (hasPendingAsyncPublication()) {
            settleAsyncPublication();
            return;
        }
        if (!awaitingCompletion()) return;
        m_status = cancelled ? ScreenshotEvidenceStatus::Cancelled
                             : ScreenshotEvidenceStatus::ReadbackFailed;
        m_detail = cancelled ? "cancelled" : failedDetail;
    }

    void markPublication(bool published, std::uint32_t width = 0,
                         std::uint32_t height = 0,
                         std::optional<ScreenshotPublicationReceipt> receipt = std::nullopt) noexcept {
        if (!awaitingCompletion()) return;
        m_status = published ? ScreenshotEvidenceStatus::Published
                             : ScreenshotEvidenceStatus::PublicationFailed;
        m_detail = published ? "published" : "publication-failed";
        if (published) {
            m_publishedWidth = width;
            m_publishedHeight = height;
            m_publicationReceipt = receipt && receipt->valid() ? receipt : std::nullopt;
        }
    }

    void bindCompletedRenderInputs(CapturedRenderInputs inputs) {
        if (awaitingCompletion() && m_captureStamp && inputs.valid())
            m_captureStamp->captureRenderInputs = std::move(inputs);
    }

    // Only the draw callback of the admitted target step may bind this value.
    void bindRoom03B2RenderedTime(std::uint32_t step, double seconds, float windSeconds) noexcept {
        if (!awaitingCompletion() || !m_captureStamp ||
            (!m_captureStamp->room03b2Capture && !m_captureStamp->room03bCapture) ||
            !m_captureStamp->presentationSample ||
            m_captureStamp->presentationSample->completedStep != step ||
            !std::isfinite(seconds) || seconds < 0 ||
            seconds > static_cast<double>(std::numeric_limits<float>::max()) ||
            !std::isfinite(windSeconds) || windSeconds < 0 ||
            static_cast<float>(seconds) != windSeconds) return;
        if (m_captureStamp->room03b2Capture) {
            m_captureStamp->room03b2Capture->presentationTimeSeconds = seconds;
            m_captureStamp->room03b2Capture->windUniformTimeSeconds = windSeconds;
        }
        if (m_captureStamp->room03bCapture) {
            m_captureStamp->room03bCapture->presentationTimeSeconds = seconds;
            m_captureStamp->room03bCapture->windUniformTimeSeconds = windSeconds;
        }
    }

    // A PPM without a trustworthy recording-bound sidecar remains an image,
    // but cannot be reported as reviewable presentation evidence.
    void markBindingFailure() noexcept {
        if (succeeded()) {
            m_status = ScreenshotEvidenceStatus::BindingFailed;
            m_detail = "image-binding-failed";
        }
    }

    // finishCaptures() could not retire the GPU work. Do not overwrite an
    // already observed callback result; that result is more specific.
    void markRetirementFailure() noexcept {
        settleAsyncPublication();
        if (awaitingCompletion()) {
            m_status = ScreenshotEvidenceStatus::ReadbackFailed;
            m_detail = "retirement-failed";
        }
    }

    // A finite run can terminate before the requested capture frame. It is a
    // requested-but-missing artifact, not a successful empty screenshot.
    void markNotReached() noexcept {
        if (m_status == ScreenshotEvidenceStatus::Scheduled || m_status == ScreenshotEvidenceStatus::PendingTarget) {
            m_status = ScreenshotEvidenceStatus::NotReached;
            m_detail = "frame-not-reached";
        }
    }

    // A screenshot frame denotes one simulation/presentation step. If that
    // step cannot submit, do not let FrameLoop defer its queued readback to a
    // later step with different gameplay state and call it the requested one.
    // A scheduled request must become skipped even when presentation vanished
    // before native admission. Keep prior terminal outcomes.
    void markTargetFrameSkipped() noexcept {
        if (hasPendingAsyncPublication()) {
            settleAsyncPublication();
            return;
        }
        if (m_status != ScreenshotEvidenceStatus::Scheduled && !awaitingCompletion()) return;
        m_status = ScreenshotEvidenceStatus::TargetFrameSkipped;
        m_detail = "target-frame-not-submitted";
    }

    [[nodiscard]] const char* statusName() const noexcept {
        switch (m_status) {
            case ScreenshotEvidenceStatus::NotRequested: return "not-requested";
            case ScreenshotEvidenceStatus::PendingTarget: return "pending-target";
            case ScreenshotEvidenceStatus::Scheduled: return "scheduled";
            case ScreenshotEvidenceStatus::AwaitingCompletion: return "awaiting-completion";
            case ScreenshotEvidenceStatus::AdmissionRejected: return "admission-rejected";
            case ScreenshotEvidenceStatus::ReadbackFailed: return "readback-failed";
            case ScreenshotEvidenceStatus::Cancelled: return "cancelled";
            case ScreenshotEvidenceStatus::PublicationFailed: return "publication-failed";
            case ScreenshotEvidenceStatus::BindingFailed: return "evidence-binding-failed";
            case ScreenshotEvidenceStatus::Published: return "published";
            case ScreenshotEvidenceStatus::NotReached: return "frame-not-reached";
            case ScreenshotEvidenceStatus::TargetFrameSkipped: return "target-frame-skipped";
        }
        return "unknown";
    }

private:
    struct AsyncPublicationState {
        std::future<AsyncPublicationResult> future;
        std::optional<AsyncPublicationResult> result;
        bool settled = false;
        ~AsyncPublicationState() noexcept {
            if (future.valid()) {
                try {
                    future.wait();
                } catch (...) {
                }
            }
        }
    };
    std::shared_ptr<AsyncPublicationState> m_asyncPublication;

    bool m_requested = false;
    ScreenshotEvidenceStatus m_status = ScreenshotEvidenceStatus::NotRequested;
    // Stable app-owned diagnostic: it explains capture/publishing failure but
    // never changes tracking, gameplay, renderer, or persistence authority.
    const char* m_detail = "not-requested";
    std::uint32_t m_targetFrame = 0;
    std::uint32_t m_publishedWidth = 0;
    std::uint32_t m_publishedHeight = 0;
    std::optional<ScreenshotPublicationReceipt> m_publicationReceipt;
    std::optional<PresentationCaptureStamp> m_captureStamp;
};

}  // namespace mdojo
