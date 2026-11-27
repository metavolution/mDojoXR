#pragma once

// Copied transient presentation facts. The app owns their timing/edge history;
// render/audio consumers cannot acknowledge them or change interaction policy.

namespace mdojo {

struct TrackingResumeView {
    bool visible = false;
    bool justResumed = false;
};

}  // namespace mdojo
