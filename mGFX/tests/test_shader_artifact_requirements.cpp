#include "mgfx/pbr/RenderSchemaValidator.h"
#include <array>
#include <fcntl.h>
#include <sys/stat.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;
using namespace mgfx::pbr;

static void check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
static const std::array<std::string, 4> names = {
    "mobile/post_quest.frag", "mobile/bloom_quest.frag",
    "implicit_gbuffer.frag", "bloom.frag"};

static void artifact(const fs::path& src, const fs::path& spv,
                     const std::string& name, int state) {
    const auto path = spv / (name + ".spv");
    if (state == 0) { fs::remove(path); return; }
    fs::create_directories(path.parent_path());
    std::ofstream(path) << "timestamp fixture; not SPIR-V";
    const timespec sourceTimes[2] = {{1700000000, 0}, {1700000000, 0}};
    const time_t stamp = state == 1 ? 1699999960 : 1700000040;
    const timespec artifactTimes[2] = {{stamp, 0}, {stamp, 0}};
    check(utimensat(AT_FDCWD, (src / name).c_str(), sourceTimes, 0) == 0, "source mtime setup");
    check(utimensat(AT_FDCWD, path.c_str(), artifactTimes, 0) == 0, "artifact mtime setup");
}

static std::set<std::string> failures(const std::vector<ShaderValidationFailure>& items) {
    std::set<std::string> result;
    for (const auto& item : items) {
        check(result.insert(item.shaderRelPath + ":" + item.rule).second, "duplicate failure");
    }
    return result;
}

static void verify(const fs::path& src, const fs::path& spv,
                   ShaderArtifactRequirements req, const std::set<std::string>& expected) {
    const auto actual = failures(validateShaderContract(src, spv, req));
    if (actual != expected) {
        std::cerr << "Unexpected failures:\n";
        for (const auto& item : actual) std::cerr << "  " << item << '\n';
        std::cerr << "Expected failures:\n";
        for (const auto& item : expected) std::cerr << "  " << item << '\n';
        throw std::runtime_error("failure set mismatch");
    }
    bool threw = false;
    try { validateShaderContractOrThrow(src, spv, req); }
    catch (const std::runtime_error& e) {
        threw = true;
        for (const auto& item : expected) {
            const auto sep = item.find(':');
            check(std::string(e.what()).find(item.substr(0, sep)) != std::string::npos &&
                  std::string(e.what()).find("[" + item.substr(sep + 1) + "]") != std::string::npos,
                  "throw diagnostic omitted failure");
        }
    }
    check(threw == !expected.empty(), "throwing API mismatch");
}

static std::string read(const fs::path& path) {
    std::ifstream input(path);
    check(bool(input), "cannot read " + path.string());
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
static void write(const fs::path& path, const std::string& content) {
    std::ofstream output(path);
    output << content;
    check(bool(output), "cannot write " + path.string());
}

int main(int argc, char** argv) try {
    check(argc == 3, "expected source and artifact directories");
    const fs::path src = argv[1], spv = argv[2];
    for (const auto& name : names) artifact(src, spv, name, 2);
    for (bool android : {false, true}) for (bool implicit : {false, true}) {
        const ShaderArtifactRequirements req{android, implicit};
        verify(src, spv, req, {}); // real sources, all synthetic artifacts fresh
        for (int state : {0, 1}) {
            for (int i = 0; i != 3; ++i) artifact(src, spv, names[i], state);
            const std::string rule = state == 0 ? ":missing-spv" : ":stale-spv";
            std::set<std::string> expected;
            if (android) { expected.insert(names[0] + rule); expected.insert(names[1] + rule); }
            if (implicit) expected.insert(names[2] + rule);
            verify(src, spv, req, expected);
            artifact(src, spv, names[3], state);
            if (state == 1 && !(fs::last_write_time(spv / (names[3] + ".spv")) < fs::last_write_time(src / names[3]))) {
                std::cerr << "source " << fs::last_write_time(src / names[3]).time_since_epoch().count()
                          << " artifact " << fs::last_write_time(spv / (names[3] + ".spv")).time_since_epoch().count() << '\n';
                throw std::runtime_error("stale fixture timestamp");
            }
            expected.insert(names[3] + rule);
            verify(src, spv, req, expected);
            artifact(src, spv, names[3], 2);
        }
        for (int i = 0; i != 3; ++i) artifact(src, spv, names[i], 2);
    }

    // Legacy APIs remain strict after lenient calls, with no persistent profile.
    for (int i = 0; i != 3; ++i) artifact(src, spv, names[i], 0);
    verify(src, spv, {false, false}, {});
    const std::set<std::string> strict = {names[0] + ":missing-spv", names[1] + ":missing-spv", names[2] + ":missing-spv"};
    check(failures(validateShaderContract(src, spv)) == strict, "legacy vector overload is not strict");
    bool threw = false;
    try { validateShaderContractOrThrow(src, spv); } catch (const std::runtime_error&) { threw = true; }
    check(threw, "legacy throwing overload is not strict");
    verify(src, spv, {false, false}, {});

    // Omission only changes artifact freshness; each source is still validated.
    const std::array<std::string, 3> old = {
        "layout(set = 0, binding = 0) uniform sampler2D hdrColor;",
        "layout(set = 0, binding = 0) uniform sampler2D srcTex;",
        "layout(set = 1, binding = 1) uniform sampler2D albedoSampler;"};
    for (int i = 0; i != 3; ++i) {
        const auto path = src / names[i];
        const std::string original = read(path);
        std::string changed = original;
        const auto at = changed.find(old[i]);
        check(at != std::string::npos && changed.find(old[i], at + 1) == std::string::npos, "mutation anchor drift");
        std::string replacement = old[i];
        replacement.replace(replacement.find("binding = ") + 10, 1, "9");
        changed.replace(at, old[i].size(), replacement);
        write(path, changed);
        verify(src, spv, {false, false}, {names[i] + (i == 2 ? ":missing-gbuffer-samplers" : ":quest-missing-binding")});
        write(path, original);
    }
    verify(src, spv, {false, false}, {});
    std::cout << "artifact requirement contracts passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
