#pragma once

// Standalone-XR composition root.
//
// Android owns lifecycle and storage preparation; this object owns product
// policy and composes the same durable tracking/session/finalization pipeline
// used by desktop around QuestPresentationRuntime. Platform headers stay out of
// this boundary: JavaVM/activity are borrowed as opaque pointers and native
// event pumping arrives through QuestHostLifecycle.

#include <utility>
#include <string>

#include "app/AppOptions.h"
#include "app/GraphicsQualityPolicy.h"
#include "app/QuestRunReport.h"

namespace mdojo {

class QuestHostLifecycle;

struct QuestAppConfig {
    AppOptions options;
    ResolvedGraphicsQuality graphics = resolveGraphicsQuality(
        GraphicsProfile::Mobile, GraphicsDetail::High);
    std::string hudFontPath;
};

class QuestApp {
public:
    explicit QuestApp(QuestAppConfig config) : m_config(std::move(config)) {}

    [[nodiscard]] QuestRunReport run(QuestHostLifecycle& host,
                                     void* androidVm,
                                     void* androidActivity);

private:
    QuestAppConfig m_config;
};

}  // namespace mdojo
