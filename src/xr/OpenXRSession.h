#pragma once

// Tracking-only OpenXR session (XR_MND_headless).
//
// mDojoXR renders on mGFX's desktop window; OpenXR supplies session, poses,
// and input state only. Sampling returns a typed outcome so temporary runtime
// unavailability, a clean session end, and an actual API failure cannot be
// collapsed into one boolean fallback signal.

#include <cstdint>

#include "xr/XRTrackingSource.h"

namespace mdojo {

class OpenXRSession final : public XRTrackingSource {
public:
    OpenXRSession() = default;
    ~OpenXRSession() override;

    OpenXRSession(const OpenXRSession&) = delete;
    OpenXRSession& operator=(const OpenXRSession&) = delete;

    // Repeated calls retain an active provider. A new candidate is published
    // only on complete success; failed construction leaves this object empty.
    bool initialize();
    bool running() const { return m_running; }

    // Pump events + sync actions + locate poses. Invalid tracking flags are
    // ordinary missing observation inside a Sampled result. Negative OpenXR
    // API results are Failure and clean runtime EXITING/LOSS_PENDING is
    // SessionEnded. Before xrBeginSession succeeds the result is temporary.
    OpenXRSampleResult sample(XRSample& out) override;

    // Latest successfully sampled LOCAL origin; no native handles escape.
    // The non-OpenXR provider remains constant zero.
    [[nodiscard]] std::uint64_t continuityGeneration() const noexcept override;

    void shutdown() noexcept;

private:
    bool m_running = false;
#ifdef MDOJO_HAS_OPENXR
    struct Impl;
    Impl* m_impl = nullptr;
#endif
};

}  // namespace mdojo
