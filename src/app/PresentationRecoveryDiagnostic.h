#pragma once

#include <array>
#include <cstddef>

namespace mdojo {

// Recovery can follow allocation failure. Keep diagnostic ownership independent
// of the heap and copy exception text while its catch handler still owns it.
// Progress/native result fields drive recovery policy; this text is for logs.
class PresentationRecoveryDiagnostic {
public:
    PresentationRecoveryDiagnostic() noexcept = default;

    // Intentionally implicit: existing aggregate recovery receipts accept both
    // literal text and error.what(), owning the bytes before returning.
    PresentationRecoveryDiagnostic(const char* text) noexcept {
        std::size_t count = 0;
        while (text != nullptr && count + 1 < m_text.size() && text[count] != '\0') {
            m_text[count] = text[count];
            ++count;
        }
        // The zero-initialized tail always supplies a terminator. Truncation is
        // byte-based; the retained prefix may end inside a UTF-8 code point.
        m_truncated = text != nullptr && text[count] != '\0';
    }

    [[nodiscard]] bool empty() const noexcept { return m_text[0] == '\0'; }
    [[nodiscard]] const char* c_str() const noexcept { return m_text.data(); }
    [[nodiscard]] bool truncated() const noexcept { return m_truncated; }

private:
    std::array<char, 256> m_text{};
    bool m_truncated = false;
};

}  // namespace mdojo
