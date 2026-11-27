#pragma once

// Cold-start content admission, independent of Android transport. The caller
// supplies a manifest admitted by parseQuestRuntimeManifest and an app-private
// generation root; Android still owns copying, activation and retirement.
#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>

#include "assets/AssetContentDigest.h"
#include "platform/android/QuestRuntimeManifest.h"

namespace mdojo::android {

inline constexpr std::uint64_t kQuestRuntimeContentMaxBytes = 512ull * 1024 * 1024;

[[nodiscard]] inline bool questRuntimeContentVerified(
    const std::filesystem::path& root, const QuestRuntimeManifest& manifest) {
    namespace fs = std::filesystem;
    if (!isQuestRuntimeManifestValid(manifest) || root.filename() != manifest.id) return false;
    std::error_code ec;
    // Do not follow a substituted generation or its app-private base directory.
    if (!fs::is_directory(fs::symlink_status(root.parent_path(), ec)) || ec) return false;
    if (!fs::is_directory(fs::symlink_status(root, ec)) || ec) return false;

    std::array<std::uint64_t, kQuestRuntimeManifestMaxFiles> sizes{};
    std::uint64_t totalBytes = 0;
    std::size_t aggregateBytes = 0;
    for (std::size_t i = 0; i < manifest.paths.size(); ++i) {
        const auto& relative = manifest.paths[i];
        const auto target = root / relative;
        auto componentPath = root;
        for (const auto& part : fs::path(relative)) {
            componentPath /= part;
            const auto status = fs::symlink_status(componentPath, ec);
            if (ec || (componentPath == target ? !fs::is_regular_file(status)
                                              : !fs::is_directory(status))) return false;
        }
        const auto size = fs::file_size(target, ec);
        if (ec || size > kQuestRuntimeContentMaxBytes - totalBytes) return false;
        sizes[i] = static_cast<std::uint64_t>(size);
        totalBytes += sizes[i];
        aggregateBytes += relative.size() + 66; // path + LF + 64-hex digest + LF
    }
    if (aggregateBytes > kQuestRuntimeManifestMaxBytes + 66 * kQuestRuntimeManifestMaxFiles)
        return false;

    // Admit every file/size before hashing any bytes. This rejects an oversized
    // tree without first spending its hash budget on otherwise-valid files.
    std::string aggregate;
    aggregate.reserve(aggregateBytes);
    try {
        for (std::size_t i = 0; i < manifest.paths.size(); ++i) {
            const auto& relative = manifest.paths[i];
            const auto target = root / relative;
            aggregate += relative;
            aggregate += '\n';
            aggregate += assetSha256Hex(target, sizes[i]);
            aggregate += '\n';
            if (fs::file_size(target, ec) != sizes[i] || ec) return false;
        }
        const auto bytes = std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(aggregate.data()), aggregate.size());
        return contentSha256Hex(bytes) == manifest.id;
    } catch (const std::runtime_error&) {
        return false; // Unreadable/over-budget content is not an accepted cache.
    }
}

// Exactly one cold repair attempt. The extractor owns its transport and must
// honor maxBytes before writing; its returned count consumes the shared budget.
// Returning normally authorizes the caller's existing activation/pruning path.
template <typename ExtractFile>
inline void ensureQuestRuntimeContent(
    const std::filesystem::path& root, const QuestRuntimeManifest& manifest,
    ExtractFile&& extractFile) {
    namespace fs = std::filesystem;
    std::error_code ec;
    // A failed verification must not authorize deleting an unclaimed path or
    // traversing a substituted private base on the repair path.
    if (!isQuestRuntimeManifestValid(manifest) || root.filename() != manifest.id ||
        !fs::is_directory(fs::symlink_status(root.parent_path(), ec)) || ec)
        throw std::runtime_error("invalid Quest runtime generation root or manifest");

    if (questRuntimeContentVerified(root, manifest)) return;

    // remove_all removes symlinks themselves, never their destination trees.
    fs::remove_all(root, ec);
    if (ec) throw std::runtime_error("cannot retire invalid Quest runtime generation");
    fs::create_directory(root, ec);
    if (ec) throw std::runtime_error("cannot create Quest runtime generation directory");
    std::uint64_t remaining = kQuestRuntimeContentMaxBytes;
    for (const auto& relative : manifest.paths) {
        const auto copied = extractFile(relative, root, remaining);
        if (copied > remaining)
            throw std::runtime_error("Quest runtime extraction exceeds byte budget");
        remaining -= copied;
    }
    if (!questRuntimeContentVerified(root, manifest))
        throw std::runtime_error("Quest runtime content verification failed after extraction");
}

}  // namespace mdojo::android
