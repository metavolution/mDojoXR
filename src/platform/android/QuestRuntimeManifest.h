#pragma once

// Cold, Android-independent admission for the existing APK manifest format.
// Only an admitted ID/path list may reach generation creation or retirement.
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace mdojo::android {

inline constexpr std::size_t kQuestRuntimeManifestMaxBytes = 1024 * 1024;
inline constexpr std::size_t kQuestRuntimeManifestMaxFiles = 4096;
inline constexpr std::size_t kQuestRuntimePathMaxBytes = 1024;
struct QuestRuntimeManifest {
    std::string id;
    std::vector<std::string> paths;
};
[[nodiscard]] inline bool isQuestRuntimeFilePath(std::string_view path) noexcept {
    if (path.empty() || path.size() > kQuestRuntimePathMaxBytes) return false;
    for (const unsigned char c : path) {
        if (c < 0x20 || c == 0x7f || c == '\\' || c == ':') return false;
    }
    // Check lexical components rather than normalizing away forbidden input.
    std::size_t cursor = 0;
    for (;;) {
        const auto end = path.find('/', cursor);
        const auto part = path.substr(cursor, end == std::string_view::npos
            ? path.size() - cursor : end - cursor);
        if (part.empty() || part == "." || part == "..") return false;
        if (end == std::string_view::npos) return true;
        cursor = end + 1;
    }
}

// Public value objects may also be supplied directly, without the text parser.
// Check the same bounds before they can authorize filesystem IO or retirement.
[[nodiscard]] inline bool isQuestRuntimeManifestValid(const QuestRuntimeManifest& manifest) noexcept {
    if (manifest.id.size() != 64 || manifest.paths.empty() ||
        manifest.paths.size() > kQuestRuntimeManifestMaxFiles) return false;
    for (const char c : manifest.id) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    std::size_t bytes = sizeof("mdojoxr-runtime-v1\nid ") - 1 + 64 + 1;
    for (std::size_t i = 0; i < manifest.paths.size(); ++i) {
        const auto& path = manifest.paths[i];
        // The final line may omit its LF, just as in the parser.
        const std::size_t lineBytes = path.size() + (i + 1 < manifest.paths.size() ? 1 : 0);
        if (!isQuestRuntimeFilePath(path) || (i && path <= manifest.paths[i - 1]) ||
            lineBytes > kQuestRuntimeManifestMaxBytes - bytes) return false;
        bytes += lineBytes;
    }
    return true;
}

[[nodiscard]] inline QuestRuntimeManifest parseQuestRuntimeManifest(std::string_view text) {
    if (text.empty() || text.size() > kQuestRuntimeManifestMaxBytes)
        throw std::runtime_error("Quest runtime manifest exceeds text bounds");

    std::size_t cursor = 0;
    const auto nextLine = [&]() -> std::string_view {
        const auto end = text.find('\n', cursor);
        auto line = text.substr(cursor, end == std::string_view::npos
            ? text.size() - cursor : end - cursor);
        cursor = end == std::string_view::npos ? text.size() : end + 1;
        // LF and CRLF are allowed; a bare final CR is not a line terminator.
        if (end != std::string_view::npos && !line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        return line;
    };

    if (nextLine() != "mdojoxr-runtime-v1")
        throw std::runtime_error("Quest runtime manifest has unsupported format");
    const auto idLine = nextLine();
    if (!idLine.starts_with("id ") || idLine.size() != 3 + 64)
        throw std::runtime_error("Quest runtime manifest has invalid content id");
    const auto id = idLine.substr(3);
    for (const char c : id) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            throw std::runtime_error("Quest runtime manifest has invalid content id");
    }

    QuestRuntimeManifest out{std::string(id), {}};
    while (cursor < text.size()) {
        const auto path = nextLine();
        if (!isQuestRuntimeFilePath(path))
            throw std::runtime_error("Quest runtime manifest contains invalid path");
        if (!out.paths.empty() && path <= std::string_view(out.paths.back()))
            throw std::runtime_error("Quest runtime manifest paths must be sorted and unique");
        if (out.paths.size() == kQuestRuntimeManifestMaxFiles)
            throw std::runtime_error("Quest runtime manifest exceeds file count");
        out.paths.emplace_back(path);
    }
    if (out.paths.empty())
        throw std::runtime_error("Quest runtime manifest contains no runtime files");
    
    return out;
}

}  // namespace mdojo::android
