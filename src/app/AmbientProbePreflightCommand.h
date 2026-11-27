#pragma once

// Renderer-free command for checking the operator's ambient diagnostic
// request. It validates request policy only: effective device quality and
// per-process probe acknowledgement remain renderer/runtime facts.

#include <cstdio>
#include <filesystem>
#include <sstream>

#include "app/AmbientProbePolicy.h"
#include "app/AppOptions.h"
#include "app/DesktopQualityPolicy.h"
#include "persistence/SidecarFile.h"

namespace mdojo {

// This receipt records only app-policy admission. It deliberately does not
// claim a selected GPU feature set, compiled shader variant, or successful
// producer response; those remain facts of the later display-backed capture.
inline bool writeAmbientProbePreflightReceipt(const AppOptions& options,
                                              const DesktopQualityResolution& quality,
                                              bool admitted,
                                              const char* reason) {
    if (options.ambientProbePreflightReportPath.empty()) return true;
    namespace fs = std::filesystem;
    const fs::path receiptPath(options.ambientProbePreflightReportPath);
    std::error_code error;
    if (!receiptPath.parent_path().empty()) {
        fs::create_directories(receiptPath.parent_path(), error);
        if (error) return false;
    }

    std::ostringstream receipt;
    receipt << "{\n"
            << "  \"schema\": \"mdojoxr.ambientProbePreflight.v1\",\n"
            << "  \"requestedProbe\": \"" << ambientProbeName(options.ambientProbe) << "\",\n"
            << "  \"requestedGraphicsProfile\": \""
            << quality.graphics.profileName() << "\",\n"
            << "  \"requestedGraphicsDetail\": \""
            << quality.graphics.detailName() << "\",\n"
            << "  \"effectiveRendererTier\": \""
            << quality.effective << "\",\n"
            << "  \"requestedQualityHigh\": "
            << (quality.graphics.detail == GraphicsDetail::High ? "true" : "false") << ",\n"
            << "  \"admitted\": " << (admitted ? "true" : "false") << ",\n"
            << "  \"reason\": \"" << reason << "\",\n"
            << "  \"runtimeEvidenceRequired\": true\n"
            << "}\n";
    // Preflight receipts are derived evidence. Reuse the one sidecar writer so
    // a crash cannot replace a prior complete receipt with partial JSON.
    return writeSidecarText(options.ambientProbePreflightReportPath, receipt.str());
}

inline int runAmbientProbePreflightCommand(const AppOptions& options) {
    const DesktopQualityResolution quality = resolveDesktopQuality(options);
    const char* reason = "accepted";
    bool admitted = true;
    if (options.ambientProbe == AmbientProbe::Stable) {
        reason = "probe-not-requested";
        admitted = false;
        std::fprintf(stderr,
                     "[mdojoxr] ambient probe preflight requires "
                     "--ambient-probe=zero|sky|env|room\n");
    } else if (quality.invalid || quality.graphics.profile != GraphicsProfile::Desktop ||
               quality.graphics.detail != GraphicsDetail::High) {
        reason = quality.invalid ? "invalid-graphics-selection" : "desktop-high-required";
        admitted = false;
        std::fprintf(stderr,
                     "[mdojoxr] ambient probe preflight requires Desktop High; "
                     "effective selection is %.*s/%.*s\n",
                     static_cast<int>(quality.graphics.profileName().size()),
                     quality.graphics.profileName().data(),
                     static_cast<int>(quality.graphics.detailName().size()),
                     quality.graphics.detailName().data());
    } else {
        std::printf("[mdojoxr] ambient probe preflight: requested=%s graphics=desktop/high; "
                    "renderer capability and process acknowledgement remain required\n",
                    ambientProbeName(options.ambientProbe));
    }
    if (!writeAmbientProbePreflightReceipt(options, quality, admitted, reason)) {
        std::fprintf(stderr, "[mdojoxr] ambient probe preflight could not write receipt: %s\n",
                     options.ambientProbePreflightReportPath.c_str());
        return 1;
    }
    return admitted ? 0 : 2;
}

}  // namespace mdojo
