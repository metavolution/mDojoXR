// mgfx/src/scene/BoundaryDropLogger.cpp — see header for design.

#include "mgfx/scene/BoundaryDropLogger.h"
#include "mgfx/core/Log.h"

namespace mgfx::scene {

BoundaryDropLogger& BoundaryDropLogger::instance() noexcept {
    static BoundaryDropLogger s;
    return s;
}

void BoundaryDropLogger::report(const FieldDrop& drop) {
    // Dedup key: tab-separated triple. Tab is a fine separator because none
    // of the inputs (boundary tag, field name, asset path) ever contain a
    // tab in practice, and we can spot-check the dedup set by eye.
    std::string key;
    key.reserve(drop.boundary.size() + 1 + drop.fieldName.size() + 1 + drop.assetPath.size());
    key.append(drop.boundary.data(), drop.boundary.size());
    key.push_back('\t');
    key.append(drop.fieldName.data(), drop.fieldName.size());
    key.push_back('\t');
    key.append(drop.assetPath);

    {
        std::scoped_lock lock(m_mutex);
        auto [_, fresh] = m_seen.insert(key);
        if (!fresh) return;            // already reported this triple
        ++m_distinctTotal;
        m_thisAsset.insert(drop.assetPath);
    }

    log::info("BOUNDARY",
              "drop in %.*s.%.*s for %s : %s — %.*s",
              static_cast<int>(drop.boundary.size()),  drop.boundary.data(),
              static_cast<int>(drop.fieldName.size()), drop.fieldName.data(),
              drop.assetPath.c_str(),
              drop.valueAuthored.c_str(),
              static_cast<int>(drop.reason.size()),    drop.reason.data());
}

void BoundaryDropLogger::summarizeAsset(std::string_view assetPath) {
    // Count how many DISTINCT (boundary, field) pairs were reported for
    // this specific asset. We do this by scanning the dedup set rather
    // than maintaining a per-asset list — the set is bounded and the
    // summary is one-shot per load.
    std::size_t n = 0;
    std::string asset(assetPath);
    {
        std::scoped_lock lock(m_mutex);
        for (const auto& key : m_seen) {
            // key format: "boundary\tfield\tasset". The asset substring
            // starts after the second tab.
            const auto firstTab  = key.find('\t');
            if (firstTab == std::string::npos) continue;
            const auto secondTab = key.find('\t', firstTab + 1);
            if (secondTab == std::string::npos) continue;
            if (key.compare(secondTab + 1, std::string::npos, asset) == 0) ++n;
        }
    }

    if (n == 0) {
        log::info("BOUNDARY", "no boundary drops for %s", asset.c_str());
    } else {
        log::info("BOUNDARY", "%zu distinct boundary drop(s) for %s",
                  n, asset.c_str());
    }
}

void BoundaryDropLogger::reset() {
    std::scoped_lock lock(m_mutex);
    m_seen.clear();
    m_thisAsset.clear();
    m_distinctTotal = 0;
}

std::size_t BoundaryDropLogger::distinctDropCount() const noexcept {
    std::scoped_lock lock(m_mutex);
    return m_distinctTotal;
}

}  // namespace mgfx::scene
