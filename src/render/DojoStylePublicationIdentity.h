#pragma once

// Deterministic value identity for the style inputs that actually reached a
// live DojoScene generation. This is presentation provenance only: it neither
// changes renderer behavior nor enters canonical tracking/session evidence.
//
// A source/assignment/theme/cooked-package tuple is recorded only after the
// corresponding Scene was successfully adopted. Failed cosmetic candidates do
// not become part of the effective visual-generation identity.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "assets/style/SceneStyle.h"

namespace mdojo {

struct DojoStylePublicationIdentity {
    std::string sha256;
    std::uint32_t appliedStyleCount = 0;
    // Diagnostic size of the generation-local verified CPU payload cache. It
    // is intentionally excluded from sha256 because a prepared candidate may
    // fail GPU adoption while its immutable payload remains reusable in cache.
    std::uint64_t verifiedTextureCacheBytes = 0;

    [[nodiscard]] bool valid() const noexcept {
        return sha256.size() == 64u;
    }
};

[[nodiscard]] DojoStylePublicationIdentity makeDojoStylePublicationIdentity(
    std::span<const style::SceneStyleReport> publishedStyles,
    std::size_t verifiedTextureCacheBytes);

}  // namespace mdojo
