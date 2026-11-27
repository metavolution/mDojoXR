// Pure cold-start admission contract. No Android, Vulkan, asset loading or IO
// is needed for the behavioral cases; optional paths check real writer output.
#include "platform/android/QuestRuntimeManifest.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace {
using namespace mdojo::android;
std::size_t checks = 0;

void require(bool condition, const char* why) {
    ++checks;
    if (!condition) throw std::runtime_error(why);
}

std::string header(std::string id = std::string(64, 'a')) {
    return "mdojoxr-runtime-v1\nid " + id + "\n";
}

void rejects(const std::string& text) {
    // Model the caller's ordering: no downstream activation can run if the
    // pure parse fails. Checking specific malicious IDs protects root joins.
    bool downstreamReached = false;
    try {
        (void)parseQuestRuntimeManifest(text);
        downstreamReached = true;
    } catch (const std::runtime_error&) {}
    require(!downstreamReached, "malformed manifest reached downstream activation");
}

void validAndLineEndings() {
    const auto text = header() + "assets/gltf/room01-complete.glb\nshaders/mesh.vert.spv\n";
    const auto manifest = parseQuestRuntimeManifest(text);
    require(manifest.id == std::string(64, 'a') && manifest.paths.size() == 2,
            "valid v1 manifest must retain identity and inventory");
    require(manifest.paths[0] == "assets/gltf/room01-complete.glb" &&
            manifest.paths[1] == "shaders/mesh.vert.spv", "inventory must retain exact paths");
    auto withoutTerminator = text;
    withoutTerminator.pop_back();
    require(parseQuestRuntimeManifest(withoutTerminator).paths == manifest.paths,
            "final LF is optional");
    std::string crlf;
    for (char c : text) {
        if (c == '\n') crlf += '\r';
        crlf += c;
    }
    require(parseQuestRuntimeManifest(crlf).paths == manifest.paths, "CRLF must agree with LF");
    require(isQuestRuntimeFilePath("assets/room with spaces.glb"), "ordinary filename spaces are valid");
    require(isQuestRuntimeFilePath("assets/\xc3\xa9.glb"), "UTF-8 filenames remain supported");
}

void malformedIdentityAndPaths() {
    for (const auto& id : {std::string{}, std::string("../other"), std::string("/other"),
                          std::string(63, 'a'), std::string(65, 'a'),
                          std::string(64, 'A'), std::string(64, 'g')})
        rejects(header(id) + "a\n");
    rejects("");
    rejects("wrong-magic\nid " + std::string(64, 'a') + "\na\n");
    rejects(header());
    rejects(header() + "\n");
    rejects(header() + "a\n\n");
    rejects(header() + "a\na\n");
    rejects(header() + "b\na\n");
    for (const auto* path : {"/a", "\\a", "C:/a", "a\\b", "a//b", "a/", ".", "..",
                             "./a", "../a", "a/./b", "a/../b", "a\tb", "a\rb",
                             "a\vb", "a\fb", "a\x7f"})
        rejects(header() + path + "\n");
    rejects(header() + std::string("a\0b", 3) + "\n");
    rejects(header() + "a\r");
}

void boundedAdmission() {
    require(parseQuestRuntimeManifest(header() + std::string(kQuestRuntimePathMaxBytes, 'x')).paths.size() == 1,
            "path byte limit must be inclusive");
    rejects(header() + std::string(kQuestRuntimePathMaxBytes + 1, 'x'));
    std::string inventory = header();
    for (std::size_t i = 0; i < kQuestRuntimeManifestMaxFiles; ++i) {
        char name[32];
        std::snprintf(name, sizeof(name), "f%04zu\n", i);
        inventory += name;
    }
    require(parseQuestRuntimeManifest(inventory).paths.size() == kQuestRuntimeManifestMaxFiles,
            "file count limit must be inclusive");
    rejects(inventory + "f4096\n");

    // Fill a valid sorted inventory to exactly the aggregate byte limit.
    std::vector<std::string> paths;
    std::size_t bytes = header().size();
    for (std::size_t i = 0; i < 1024; ++i) {
        char prefix[32];
        std::snprintf(prefix, sizeof(prefix), "f%04zu", i);
        std::string path(prefix);
        path.append(1022 - path.size(), 'x');
        bytes += path.size() + 1;
        paths.push_back(std::move(path));
    }
    for (auto& path : paths) {
        if (bytes == kQuestRuntimeManifestMaxBytes) break;
        path += 'x';
        ++bytes;
    }
    std::string exact = header();
    for (const auto& path : paths) exact += path + '\n';
    require(exact.size() == kQuestRuntimeManifestMaxBytes, "fixture must hit exact byte limit");
    require(parseQuestRuntimeManifest(exact).paths.size() == 1024, "manifest byte limit must be inclusive");
    rejects(exact + "x");
    auto exactWithoutFinalLf = exact;
    exactWithoutFinalLf.pop_back();
    exactWithoutFinalLf += 'x';
    require(exactWithoutFinalLf.size() == kQuestRuntimeManifestMaxBytes &&
            isQuestRuntimeManifestValid(parseQuestRuntimeManifest(exactWithoutFinalLf)),
            "exact-limit parsed manifest without final LF must remain valid");
}
}  // namespace

int main(int argc, char** argv) {
    try {
        validAndLineEndings();
        malformedIdentityAndPaths();
        boundedAdmission();
        for (int i = 1; i < argc; ++i) {
            std::ifstream input(argv[i], std::ios::binary);
            require(static_cast<bool>(input), "cannot read external manifest fixture");
            const std::string text{std::istreambuf_iterator<char>(input), {}};
            const auto manifest = parseQuestRuntimeManifest(text);
            std::printf("admitted external manifest: %zu files\n", manifest.paths.size());
        }
        std::printf("Quest runtime manifest: %zu checks passed\n", checks);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Quest runtime manifest contract failed: %s\n", error.what());
        return 1;
    }
}
