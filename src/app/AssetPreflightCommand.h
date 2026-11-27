#pragma once

#include "app/AppOptions.h"

namespace mdojo {

// Validate configured preview assets and exit before any renderer startup.
int runAssetPreflightCommand(const AppOptions& options);

}  // namespace mdojo
