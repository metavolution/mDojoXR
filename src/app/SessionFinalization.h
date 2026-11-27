#pragma once

// Terminal boundary for one executed session.
//
// The active host returns copied execution/presentation facts. The durable
// tracking and domain owners are then frozen exactly once here and projected
// into recording receipts, review sidecars, career state, operator diagnostics,
// and the final process status. Keeping this policy out of DojoApp makes the
// composition root read as prepare -> execute -> finalize and prevents future
// hosts from duplicating subtly different shutdown/persistence sequences.

#include "app/SessionEvidencePlan.h"
#include "app/GraphicsQualityPolicy.h"
#include "app/SessionRunPlan.h"
#include "app/SessionRunResult.h"
#include "app/SessionRuntime.h"
#include "tracking/TrackingPipeline.h"

namespace mdojo {

struct SessionFinalizationInput {
    const SessionEvidencePlan& evidence;
    // The same immutable semantic plan that constructed the active runtime.
    // SessionEvidencePlan separately carries publication destinations; tracking
    // launch provenance comes from TrackingPipeline itself. Finalization never
    // re-resolves raw operator syntax.
    const SessionRunPlan& plan;
    const GraphicsQualityResolution& quality;
    TrackingPipeline& tracking;
    // Read only the runtime's committed values after host execution ends.
    const SessionRuntime& session;
    SessionRunResult& runResult;
};

// Finalize all durable evidence and return the process exit status. The
// function attempts independent sidecars even when one write fails; a failure
// is therefore reported without discarding already-valid raw/session evidence.
// Recorder-retirement and completed-path-copy exceptions are contained as failed
// recording facts. Existing required/optional policy still owns termination and
// progression; unrelated later allocation/publication exceptions may escape.
[[nodiscard]] int finalizeSessionRun(SessionFinalizationInput in);

}  // namespace mdojo
