#pragma once

#include <cstdint>

namespace mdojo {

// Copied identity of the encoded PPM published by the writer, not borrowed
// native pixels or renderer state. Matches the existing review digest format;
// FNV-1a64 is descriptive provenance, not a cryptographic authenticity claim.
struct ScreenshotPublicationReceipt {
    std::uint64_t imageBytes = 0;
    std::uint64_t imageFnv1a64 = 0;

    [[nodiscard]] bool valid() const noexcept { return imageBytes != 0; }
    bool operator==(const ScreenshotPublicationReceipt&) const = default;
};

} // namespace mdojo
