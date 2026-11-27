#pragma once

// One universal primitive for the JSON sidecar layer: write a small text
// document to disk, all-or-report-false. Every sidecar writer (combat,
// movement, achievements, career, run context) funnels through here instead
// of each hand-rolling the same fopen/fwrite/fclose/publish sequence.
//
// Educational notes on the deliberate choices:
//  * C stdio, not fstream — the error path is explicit and deterministic
//    (charter: no exceptions in runtime paths); a failed open or short
//    write returns false and the caller decides what that means.
//  * "wb" so the bytes on disk are exactly the bytes in `text` on every
//    platform (no newline translation) — the Python review tools parse
//    these files and byte-stability keeps their checks honest.
//  * The completed text is written to a sibling temporary file and then
//    atomically published. A crash may lose the newest derived document or
//    leave its temporary file behind, but it cannot turn a previously
//    published sidecar into a partial JSON document.
//  * No fsync, unlike BinarySessionWriter: the .mdojoxr recording is the
//    session's irreplaceable truth and pays for durability. Sidecars remain
//    rebuildable derived documents, so readers still degrade gracefully when
//    a missing or corrupt legacy file is encountered.

#include <cstdio>
#include <string>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace mdojo {

inline bool writeSidecarText(const std::string& path, const std::string& text) {
    const std::string temporaryPath = path + ".tmp";
    std::remove(temporaryPath.c_str());

    std::FILE* file = std::fopen(temporaryPath.c_str(), "wb");
    if (!file) return false;

    const bool wroteAll = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    const bool closed = std::fclose(file) == 0;
    if (!wroteAll || !closed) {
        std::remove(temporaryPath.c_str());
        return false;
    }

#if defined(_WIN32)
    const bool published = MoveFileExA(
        temporaryPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    const bool published = std::rename(temporaryPath.c_str(), path.c_str()) == 0;
#endif
    if (!published) {
        std::remove(temporaryPath.c_str());
    }
    return published;
}

}  // namespace mdojo
