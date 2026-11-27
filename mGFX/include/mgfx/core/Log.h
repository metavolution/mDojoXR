#pragma once
//
// mgfx/core/Log.h — tiny header-only structured logger.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// The asset pipeline (Scene/IAssetFormatLoader/CapabilityGate/BoundaryDrop)
// needs a *categorised* line-emitter — not a printf — because the legacy
// pattern dedups, summarises, and gates on (boundary, field, asset) triples
// that cannot exist if every site just calls fprintf.
//
// We keep the logger small on purpose:
//
//   * Three levels (info / warn / error). No DEBUG channel — a debug build
//     gates with `#if !defined(NDEBUG)` at the call site, not at the logger.
//   * stderr only. The logger never opens files; routing to a sink is the
//     embedder's problem and goes through `setSink(...)`.
//   * One std::mutex around the line write so interleaved threads produce
//     readable output. Cost: irrelevant — log calls are not on the hot path.
//   * No dependence on libfmt / std::format / iostreams. We accept the
//     printf format penalty for zero compile-time cost on every TU.
//
// Sink override:
//
//   mgfx::log::setSink([](Level l, std::string_view tag, std::string_view m){
//       my_telemetry.push({l, tag, m});
//   });
//
// Tags are short ALL-CAPS strings: "ASSET", "GLTF", "USD", "CAPABILITY",
// "BOUNDARY". Keep them under 12 chars so the prefix column stays aligned.
// ───────────────────────────────────────────────────────────────────────────

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>

namespace mgfx::log {

enum class Level : int { Info = 0, Warn = 1, Error = 2 };

using Sink = std::function<void(Level, std::string_view tag, std::string_view msg)>;

namespace detail {

inline std::mutex& mutex() {
    static std::mutex m;
    return m;
}

inline Sink& sinkRef() {
    static Sink s;
    return s;
}

inline const char* prefix(Level l) {
    switch (l) {
        case Level::Info:  return "[mgfx INFO ]";
        case Level::Warn:  return "[mgfx WARN ]";
        case Level::Error: return "[mgfx ERROR]";
    }
    return "[mgfx     ]";
}

inline void emit(Level l, std::string_view tag, const char* fmt, std::va_list ap) {
    char buf[1024];
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    std::scoped_lock lock(mutex());
    if (sinkRef()) {
        sinkRef()(l, tag, std::string_view(buf));
    } else {
        std::fprintf(stderr, "%s %.*s | %s\n",
                     prefix(l),
                     static_cast<int>(tag.size()), tag.data(),
                     buf);
    }
}

}  // namespace detail

inline void setSink(Sink s) {
    std::scoped_lock lock(detail::mutex());
    detail::sinkRef() = std::move(s);
}

inline void info(std::string_view tag, const char* fmt, ...) {
    std::va_list ap; va_start(ap, fmt);
    detail::emit(Level::Info, tag, fmt, ap);
    va_end(ap);
}

inline void warn(std::string_view tag, const char* fmt, ...) {
    std::va_list ap; va_start(ap, fmt);
    detail::emit(Level::Warn, tag, fmt, ap);
    va_end(ap);
}

inline void error(std::string_view tag, const char* fmt, ...) {
    std::va_list ap; va_start(ap, fmt);
    detail::emit(Level::Error, tag, fmt, ap);
    va_end(ap);
}

}  // namespace mgfx::log
