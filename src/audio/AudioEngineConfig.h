#pragma once

// Resolved, app-independent audio construction intent.
//
// The audio subsystem must not parse process options or depend on the app
// composition layer. Platform composition roots resolve operator syntax once
// and pass this tiny value to AudioEngineFactory. Backend/device fallback stays
// owned by the factory itself.

namespace mdojo::audio {

struct AudioEngineConfig {
    bool playbackEnabled = true;
};

}  // namespace mdojo::audio
