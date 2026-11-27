#pragma once

// Career profile sidecar -- read/write side for persistence/CareerProfile.h.
// Unlike the three per-run sidecars, this one is *read* as well as written:
// each run's exit path loads the prior career.json (if any), merges this
// run's summaries in, and writes it back. The reader is a small fixed-field
// scanner, not a general JSON parser -- safe because the input is always
// either our own writer's fixed-shape output or absent/foreign/corrupt, and
// every one of those non-matching cases is handled as "start a fresh
// profile", matching the persistence layer's existing safe-fallback
// conventions (e.g. BinarySessionReader's truncated-tail handling).

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>

#include "persistence/BoundedFormat.h"
#include "persistence/CareerProfile.h"
#include "persistence/SidecarFile.h"

namespace mdojo {

// The movement-pillar fields are appended to the same v1 document: the reader
// below is absent-tolerant (each field defaults when its key is missing), so an
// old career.json still loads and a new one still round-trips -- the identical
// additive-growth discipline the movement/combat summaries follow. `ok`
// (optional) reports whether the whole document fit, so writeCareerProfile can
// refuse to persist a truncated (corrupt) profile rather than silently clip it.
inline std::string careerProfileJson(const CareerProfile& p, bool* ok = nullptr) {
    char buf[1024];  // bounded document with headroom for additive focus-policy fields
    const bool fit = formatInto(buf, sizeof(buf),
        "{\n"
        "  \"schema\": \"mdojoxr.career.v1\",\n"
        "  \"sessionsPlayed\": %u,\n"
        "  \"totalPlaySeconds\": %.3f,\n"
        "  \"totalDeflectionsEver\": %u,\n"
        "  \"totalDronesDestroyedEver\": %u,\n"
        "  \"totalOffHandBlocksEver\": %u,\n"
        "  \"bestComboEver\": %u,\n"
        "  \"totalPromptsEver\": %u,\n"
        "  \"movementDerivationRevision\": %u,\n"
        "  \"bestReachCoverage01\": %.3f,\n"
        "  \"bestHandSymmetry01\": %.3f,\n"
        "  \"bestFlowSmoothness01\": %.3f,\n"
        "  \"bestSessionStars\": %u,\n"
        "  \"totalHoldsCompleted\": %u,\n"
        "  \"lastFocus\": %u,\n"
        "  \"focusEstablished\": %u,\n"
        "  \"focusIntensity01\": %.3f,\n"
        "  \"focusCandidate\": %u,\n"
        "  \"focusCandidateStreak\": %u,\n"
        "  \"achievementsEverMask\": %u\n"
        "}\n",
        p.sessionsPlayed, p.totalPlaySeconds, p.totalDeflectionsEver,
        p.totalDronesDestroyed, p.totalOffHandBlocks, p.bestComboEver,
        p.totalPromptsEver,
        p.movementDerivationRevision,
        static_cast<double>(p.bestReachCoverage01),
        static_cast<double>(p.bestHandSymmetry01),
        static_cast<double>(p.bestFlowSmoothness01),
        static_cast<unsigned>(p.bestSessionStars),
        p.totalHoldsCompleted,
        static_cast<unsigned>(p.lastFocus),
        p.focusEstablished ? 1u : 0u,
        static_cast<double>(std::clamp(p.focusIntensity01, 0.0f, 1.0f)),
        static_cast<unsigned>(p.focusCandidate),
        static_cast<unsigned>(p.focusCandidateStreak),
        p.achievementsEverMask);
    if (ok) *ok = fit;
    return std::string(buf);
}

inline bool writeCareerProfile(const std::string& path, const CareerProfile& p) {
    bool fit = true;
    const std::string json = careerProfileJson(p, &fit);
    if (!fit) return false;  // never persist a truncated (corrupt) career profile
    return writeSidecarText(path, json);
}

namespace detail {

// Finds `"key": <number>` and rejects anything other than a complete JSON
// number followed by a field/object delimiter. The profile is runtime input at
// startup, so accepting a numeric prefix such as `4oops`, NaN, or infinity
// would let malformed persistence influence the next session's focus.
inline bool readNumberField(const std::string& text, const char* key, double& value) {
    const std::string needle = std::string("\"") + key + "\":";
    const auto pos = text.find(needle);
    if (pos == std::string::npos) return false;
    std::istringstream iss(text.substr(pos + needle.size()));
    double parsed = 0.0;
    char delimiter = '\0';
    if (!(iss >> parsed) || !std::isfinite(parsed) || !(iss >> delimiter)) return false;
    if (delimiter != ',' && delimiter != '}') return false;
    value = parsed;
    return true;
}

inline uint32_t readUint32Field(const std::string& text, const char* key,
                                uint32_t fallback = 0) {
    double value = 0.0;
    if (!readNumberField(text, key, value) || value < 0.0 ||
        value > static_cast<double>(std::numeric_limits<uint32_t>::max()) ||
        std::trunc(value) != value) {
        return fallback;
    }
    return static_cast<uint32_t>(value);
}

inline uint8_t readUint8Field(const std::string& text, const char* key,
                              uint8_t fallback = 0, uint8_t maximum = 255) {
    const uint32_t value = readUint32Field(text, key, fallback);
    return value <= maximum ? static_cast<uint8_t>(value) : fallback;
}

inline double readNonnegativeFiniteField(const std::string& text, const char* key,
                                         double fallback = 0.0) {
    double value = 0.0;
    if (!readNumberField(text, key, value) || value < 0.0) return fallback;
    return value;
}

inline float readUnitIntervalField(const std::string& text, const char* key,
                                   float fallback = 0.0f) {
    double value = 0.0;
    if (!readNumberField(text, key, value) || value < 0.0 || value > 1.0) {
        return fallback;
    }
    return static_cast<float>(value);
}

}  // namespace detail

// Loads a career profile from `path`. A missing file, an unreadable file, or
// a file with the wrong/foreign schema all safely yield a fresh
// (default-constructed) profile -- a first-ever run and a corrupted file
// look identical to the caller, both simply "start counting from zero".
inline CareerProfile loadCareerProfile(const std::string& path) {
    CareerProfile out;

    std::ifstream file(path, std::ios::binary);
    if (!file) return out;
    std::ostringstream ss;
    ss << file.rdbuf();
    const std::string text = ss.str();
    if (text.find("\"schema\": \"mdojoxr.career.v1\"") == std::string::npos) return out;

    out.sessionsPlayed       = detail::readUint32Field(text, "sessionsPlayed");
    out.totalPlaySeconds     = detail::readNonnegativeFiniteField(text, "totalPlaySeconds");
    out.totalDeflectionsEver = detail::readUint32Field(text, "totalDeflectionsEver");
    out.totalDronesDestroyed = detail::readUint32Field(text, "totalDronesDestroyedEver");
    out.totalOffHandBlocks   = detail::readUint32Field(text, "totalOffHandBlocksEver");
    out.bestComboEver        = detail::readUint32Field(text, "bestComboEver");
    out.totalPromptsEver     = detail::readUint32Field(text, "totalPromptsEver");
    out.movementDerivationRevision =
        detail::readUint32Field(text, "movementDerivationRevision");
    // Movement-pillar progression (absent in a v1 file written before these
    // were added -> each safely defaults to 0, i.e. "no best yet").
    out.bestReachCoverage01  = detail::readUnitIntervalField(text, "bestReachCoverage01");
    out.bestHandSymmetry01   = detail::readUnitIntervalField(text, "bestHandSymmetry01");
    out.bestFlowSmoothness01 = detail::readUnitIntervalField(text, "bestFlowSmoothness01");
    out.bestSessionStars     = detail::readUint8Field(text, "bestSessionStars", 0, 5);
    out.totalHoldsCompleted  = detail::readUint32Field(text, "totalHoldsCompleted");
    out.lastFocus            = detail::readUint8Field(text, "lastFocus");
    // Additive migration: profiles written before focus establishment became
    // explicit already used `lastFocus` as an active cross-session directive.
    // Preserve that behavior when the field is absent, while newly written
    // profiles can truthfully carry completed-but-unassessed sessions with
    // focusEstablished=0.
    double focusEstablished = 0.0;
    if (detail::readNumberField(text, "focusEstablished", focusEstablished) &&
        (focusEstablished == 0.0 || focusEstablished == 1.0)) {
        out.focusEstablished = focusEstablished == 1.0;
    } else {
        out.focusEstablished = out.sessionsPlayed > 0 &&
            text.find("\"lastFocus\":") != std::string::npos;
    }
    double focusIntensity = 0.0;
    const bool hasFocusIntensityField =
        text.find("\"focusIntensity01\":") != std::string::npos;
    if (detail::readNumberField(text, "focusIntensity01", focusIntensity) &&
        focusIntensity >= 0.0 && focusIntensity <= 1.0) {
        out.focusIntensity01 = static_cast<float>(focusIntensity);
    } else if (!hasFocusIntensityField) {
        // Migration preserves the pre-intensity planner's behavior for an
        // established focused career: those builds always applied full bias.
        // Balanced/unknown focus stays neutral, matching the old planner.
        const uint8_t normalized = normalizedSessionFocusByte(out.lastFocus);
        out.focusIntensity01 = out.focusEstablished &&
            isKnownSessionFocusByte(out.lastFocus) &&
            normalized != static_cast<uint8_t>(SessionGrade::Focus::Balanced)
            ? 1.0f
            : 0.0f;
    } else {
        // Present-but-malformed adaptive policy is runtime input. Fail closed
        // to neutral rather than silently upgrading corrupt persistence to
        // maximum training pressure.
        out.focusIntensity01 = 0.0f;
    }
    out.focusCandidate       = detail::readUint8Field(text, "focusCandidate");
    out.focusCandidateStreak = detail::readUint8Field(text, "focusCandidateStreak");
    out.achievementsEverMask = detail::readUint32Field(text, "achievementsEverMask");

    return out;
}

}  // namespace mdojo
