#include "platform/android/QuestRuntimeAssets.h"
#include "platform/android/QuestRuntimeManifest.h"
#include "platform/android/QuestRuntimeContent.h"

#ifdef __ANDROID__

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

#include <android/asset_manager.h>
#include <android_native_app_glue.h>

namespace mdojo::android {
namespace {

constexpr std::string_view kManifestAsset = "runtime/manifest.txt";
std::string readAssetText(AAssetManager& manager, std::string_view path) {
    const std::unique_ptr<AAsset, decltype(&AAsset_close)> asset(
        AAssetManager_open(&manager, std::string(path).c_str(), AASSET_MODE_BUFFER),
        &AAsset_close);
    if (asset == nullptr) {
        throw std::runtime_error("Quest runtime asset manifest is missing from APK");
    }
    const auto assetLength = AAsset_getLength64(asset.get());
    if (assetLength <= 0 || assetLength > static_cast<std::int64_t>(kQuestRuntimeManifestMaxBytes)) {
        throw std::runtime_error("Quest runtime manifest exceeds text bounds");
    }
    const auto length = static_cast<std::size_t>(assetLength);
    std::string text(length, '\0');
    const int read = AAsset_read(asset.get(), text.data(), static_cast<int>(length));
    if (read < 0 || static_cast<std::size_t>(read) != length) {
        throw std::runtime_error("Quest runtime asset manifest could not be read completely");
    }
    return text;
}

std::uint64_t copyAssetAtomic(AAssetManager& manager,
                             std::string_view relative,
                             const std::filesystem::path& root,
                             std::uint64_t maxBytes) {
    const std::string apkPath = "runtime/" + std::string(relative);
    const std::unique_ptr<AAsset, decltype(&AAsset_close)> asset(
        AAssetManager_open(&manager, apkPath.c_str(), AASSET_MODE_STREAMING), &AAsset_close);
    if (asset == nullptr) {
        throw std::runtime_error("Quest runtime asset listed in manifest is missing: " +
                                 std::string(relative));
    }
    const auto length = AAsset_getLength64(asset.get());
    if (length < 0 || static_cast<std::uint64_t>(length) > maxBytes)
        throw std::runtime_error("Quest runtime APK asset exceeds extraction budget");

    const std::filesystem::path destination = root / std::filesystem::path(relative);
    const std::filesystem::path temporary = destination.string() + ".tmp";
    std::error_code ec;
    std::filesystem::create_directories(destination.parent_path(), ec);
    if (ec) {
        throw std::runtime_error("cannot create Quest runtime asset directory");
    }

    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    if (!out) {
        throw std::runtime_error("cannot create Quest runtime asset file");
    }

    std::array<char, 64 * 1024> buffer{};
    std::uint64_t bytesCopied = 0;
    for (;;) {
        const int count = AAsset_read(asset.get(), buffer.data(),
                                      static_cast<int>(buffer.size()));
        if (count < 0 || static_cast<std::uint64_t>(count) > maxBytes - bytesCopied) {
            out.close();
            std::filesystem::remove(temporary, ec);
            throw std::runtime_error("cannot read Quest runtime APK asset within budget");
        }
        if (count == 0) break;
        bytesCopied += static_cast<std::uint64_t>(count);
        out.write(buffer.data(), count);
        if (!out) {
            out.close();
            std::filesystem::remove(temporary, ec);
            throw std::runtime_error("cannot write Quest runtime asset file");
        }
    }
    out.close();
    if (!out || bytesCopied != static_cast<std::uint64_t>(length)) {
        std::filesystem::remove(temporary, ec);
        throw std::runtime_error("Quest runtime asset copy did not complete");
    }

    std::filesystem::remove(destination, ec);
    ec.clear();
    std::filesystem::rename(temporary, destination, ec);
    if (ec) {
        std::filesystem::remove(temporary, ec);
        throw std::runtime_error("cannot publish Quest runtime asset file");
    }
    return bytesCopied;
}

}  // namespace

QuestRuntimePaths prepareQuestRuntimeAssets(android_app& app) {
    if (app.activity == nullptr || app.activity->assetManager == nullptr ||
        app.activity->internalDataPath == nullptr) {
        throw std::runtime_error("Android activity has no asset manager/private storage path");
    }

    AAssetManager& manager = *app.activity->assetManager;
    const QuestRuntimeManifest manifest =
        parseQuestRuntimeManifest(readAssetText(manager, kManifestAsset));

    // Content-address each installed runtime generation. A changed APK never
    // overlays the directory the current process might still be reading, and a
    // process killed during extraction leaves only an incomplete generation
    // that will be rebuilt on the next launch. This is simpler and stronger
    // than treating a marker beside mutable files as atomic publication.
    const std::filesystem::path runtimeBase =
        std::filesystem::path(app.activity->internalDataPath) / "mdojoxr-runtime";
    const std::filesystem::path root = runtimeBase / manifest.id;
    std::error_code ec;
    std::filesystem::create_directories(runtimeBase, ec);
    if (ec) throw std::runtime_error("cannot create mDojoXR private runtime directory");

    ensureQuestRuntimeContent(root, manifest,
        [&manager](const std::string& relative, const std::filesystem::path& destination,
                   std::uint64_t maxBytes) {
            return copyAssetAtomic(manager, relative, destination, maxBytes);
        });

    const std::filesystem::path sessions =
        std::filesystem::path(app.activity->internalDataPath) / "sessions";
    std::filesystem::create_directories(sessions, ec);
    if (ec) throw std::runtime_error("cannot create Quest session directory");

    std::filesystem::current_path(root, ec);
    if (ec) throw std::runtime_error("cannot activate Quest runtime working directory");

    // Bound private-storage growth. The active generation is immutable for this
    // process, so obsolete sibling generations can be removed only after the
    // new generation has been fully published and activated.
    for (const auto& entry : std::filesystem::directory_iterator(runtimeBase, ec)) {
        if (ec) break;
        if (!entry.is_directory(ec) || ec) {
            ec.clear();
            continue;
        }
        if (entry.path().filename() == manifest.id) continue;
        std::filesystem::remove_all(entry.path(), ec);
        ec.clear();
    }

    QuestRuntimePaths paths;
    paths.root = root.string();
    paths.assetDir = (root / "assets").string();
    paths.sessionDir = sessions.string();
    paths.roomAsset = (root / "assets/gltf/room01-complete.glb").string();
    paths.room01sAsset = (root / "assets/gltf/room01s-complete.glb").string();
    paths.saberAsset = (root / "assets/gltf/obi_wans_light_saber.glb").string();
    paths.hudFont = (root / "assets/fonts/default.ttf").string();
    return paths;
}

}  // namespace mdojo::android

#endif  // __ANDROID__
