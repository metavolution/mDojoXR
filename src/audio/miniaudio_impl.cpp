// miniaudio_impl.cpp — the single TU that compiles the vendored miniaudio
// implementation, so the ~90k-line library is built exactly once (every other
// audio TU includes miniaudio.h for declarations only).
//
// We use only the low-level ma_device playback API, so the high-level engine,
// decoders/encoders, resource manager, node graph, and waveform generators are
// disabled — this keeps compile time and binary size down and leaves just the
// cross-platform device layer (PulseAudio/ALSA on Linux, AAudio on Android).
// Compiled only when the header is vendored (MDOJO_HAS_MINIAUDIO); otherwise
// this TU is empty and the app links the null sink.

#ifdef MDOJO_HAS_MINIAUDIO

#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH

#include "miniaudio.h"

#endif  // MDOJO_HAS_MINIAUDIO
