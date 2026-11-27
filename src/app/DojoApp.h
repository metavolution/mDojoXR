#pragma once

#include "app/AppOptions.h"

namespace mdojo {

// Process-level composition root. DojoApp resolves policy and constructs the
// durable tracking/session/presentation owners, delegates the active frame
// transaction to DesktopRunLoop, then finalizes recording/review artifacts.
// One instance per process; run() blocks until exit and returns the process code.
class DojoApp {
public:
    explicit DojoApp(AppOptions options);
    int run();

private:
    AppOptions m_options;
};

}  // namespace mdojo
