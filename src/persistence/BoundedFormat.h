#pragma once

// BoundedFormat — truncation-detecting text formatting for fixed-size buffers.
//
// Every sidecar writer and HUD POD label in the runtime formats into a
// fixed-capacity char buffer with std::snprintf, which truncates *silently*
// when the content would overflow: it writes cap-1 bytes + NUL and returns the
// length it *would* have written, discarding the overflow with no signal to
// the caller. That silent clip already shipped one real bug -- a 34-char
// wellness cue truncated into HudModel::levelLabel[32]; see
// docu/work-tmp/session-recheck-2026-07-11-wellness-cycle-audit.md. In the
// persistence writers it is worse: a truncated JSON body is a corrupt sidecar
// that still reports a successful write, breaking the review layer that reads
// it (charter §8 -- persistence truth must stay trustworthy).
//
// formatInto() is the same snprintf call with the truncation reported instead
// of dropped: it returns false when the formatted text did not fit, so a
// caller can refuse to persist a corrupt document and a test can prove a label
// fits its POD capacity. The buffer is always left NUL-terminated, exactly as
// snprintf leaves it. Header-only, dependency-free, no allocation, no logging
// (charter §6: nothing new in a hot path) -- the caller decides what a
// truncation means.

#include <cstdarg>
#include <cstddef>
#include <cstdio>

namespace mdojo {

// va_list core. Returns true iff the whole formatted string fit in `cap`
// (including the terminating NUL). On truncation returns false; `dst` still
// holds the snprintf-truncated, NUL-terminated prefix. `cap == 0` is a
// no-write failure (there is no room even for the NUL).
inline bool formatIntoV(char* dst, std::size_t cap, const char* fmt, std::va_list args) {
    if (cap == 0) return false;
    const int n = std::vsnprintf(dst, cap, fmt, args);
    // vsnprintf returns the length it *would* have written (excluding the NUL),
    // or a negative value on encoding error. It fit iff 0 <= n < cap.
    return n >= 0 && static_cast<std::size_t>(n) < cap;
}

// Variadic wrapper. [[nodiscard]] so a caller can never accidentally ignore a
// truncation the way the bare snprintf sites did.
[[nodiscard]] inline bool formatInto(char* dst, std::size_t cap, const char* fmt, ...) {
    std::va_list args;
    va_start(args, fmt);
    const bool ok = formatIntoV(dst, cap, fmt, args);
    va_end(args);
    return ok;
}

}  // namespace mdojo
