#pragma once

// Minimal JSON string escaping shared by persistence and review artifacts.
// Callers own the surrounding quotes; this function escapes only payload
// bytes. UTF-8 bytes above the JSON control range are preserved verbatim.

#include <string>
#include <string_view>

namespace mdojo {

// byteValues maps non-ASCII bytes to U+00xx, retaining arbitrary diagnostic
// bytes (including truncated UTF-8) as valid JSON. Readers can recover the
// original bytes with Latin-1 encoding; ordinary UTF-8 callers keep the default.
[[nodiscard]] inline std::string jsonEscapeString(std::string_view value,
                                                 bool byteValues = false) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(value.size());
    for (const unsigned char c : value) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20 || (byteValues && c >= 0x80)) {
                    out += "\\u00";
                    out += kHex[(c >> 4) & 0x0f];
                    out += kHex[c & 0x0f];
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    return out;
}

}  // namespace mdojo
