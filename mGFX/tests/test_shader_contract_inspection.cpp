#include "mgfx/pbr/RenderSchemaValidator.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using mgfx::pbr::ShaderContractReport;

namespace {

void require(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

void checkPaths(const std::vector<std::string>& paths) {
    require(std::is_sorted(paths.begin(), paths.end()), "paths not sorted");
    require(std::adjacent_find(paths.begin(), paths.end()) == paths.end(), "duplicate path");
    for (const auto& text : paths) {
        const fs::path path(text);
        require(!path.empty() && !path.is_absolute() && path == path.lexically_normal(),
                "path is not normalized and relative: " + text);
        for (const auto& part : path)
            require(part != "..", "path escapes its root: " + text);
    }
}

void checkPaths(const ShaderContractReport& report) {
    checkPaths(report.shaderSourcePaths);
    checkPaths(report.includeSourcePaths);
    checkPaths(report.absentShaderSourcePaths);
    checkPaths(report.absentIncludeSourcePaths);
}

bool contains(const std::vector<std::string>& paths, const char* value) {
    return std::binary_search(paths.begin(), paths.end(), value);
}

bool hasRule(const ShaderContractReport& report, const char* rule) {
    return std::any_of(report.failures.begin(), report.failures.end(),
                       [rule](const auto& failure) { return failure.rule == rule; });
}

void write(const fs::path& path, const std::string& contents) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path);
    out << contents;
    if (!out) throw std::runtime_error("cannot write " + path.string());
}

struct Scratch {
    fs::path path;
    bool owned = false;
    ~Scratch() {
        if (owned) { std::error_code ignored; fs::remove_all(path, ignored); }
    }
};

} // namespace

int main(int argc, char** argv) try {
    require(argc == 3, "usage: test_shader_contract_inspection <mgfx-root> <scratch-root>");
    const fs::path project = fs::absolute(argv[1]);
    const fs::path realShaders = project / "shaders";
    const auto actual = mgfx::pbr::inspectShaderContractOrThrow(realShaders);
    require(actual.failures.empty(), "real shader contract failed");
    checkPaths(actual);
    for (const char* name : {"mgfx/TemporalMotionContract.h", "mgfx/MaterialFlagsContract.h",
                             "mgfx/MeshLightingContract.h"}) {
        require(contains(actual.includeSourcePaths, name), std::string("missing include: ") + name);
    }
    require(mgfx::pbr::validateShaderContract(realShaders).empty(), "legacy validation differs");
    mgfx::pbr::validateShaderContractOrThrow(realShaders);

    fs::create_directories(argv[2]);
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    Scratch scratch{fs::absolute(argv[2]) / ("shader-contract-" + std::to_string(nonce))};
    require(fs::create_directory(scratch.path), "scratch directory already exists");
    scratch.owned = true;
    const auto shaders = scratch.path / "shaders";
    fs::create_directories(shaders / "lib");
    fs::copy_file(realShaders / "lib/atmosphere.glsl", shaders / "lib/atmosphere.glsl");
    write(shaders / "mesh.vert",
          "#include \"lib/local.glsl\"\n"
          "#include \"lib/missing.glsl\"\n"
          "#include \"lib/cycle_a.glsl\"\n"
          "#include \"escape.glsl\"\n"
          "#include \"/absolute-include.glsl\"\n");
    write(shaders / "lib/local.glsl",
          "#include \"sibling.glsl\"\n"
          "#include \"lib/root.glsl\"\n"
          "#include \"mgfx/Test.h\"\n");
    write(shaders / "lib/sibling.glsl", "// sibling\n");
    write(shaders / "lib/root.glsl", "// shader-root fallback\n");
    write(scratch.path / "include/mgfx/Test.h", "// include-root fallback\n");
    write(shaders / "lib/cycle_a.glsl", "#include \"cycle_b.glsl\"\n");
    write(shaders / "lib/cycle_b.glsl", "#include \"cycle_a.glsl\"\n");
    write(scratch.path / "outside.glsl", "// outside both allowed roots\n");
    fs::create_symlink(scratch.path / "outside.glsl", shaders / "escape.glsl");

    const auto synthetic = mgfx::pbr::inspectShaderContract(shaders);
    checkPaths(synthetic);
    for (const char* name : {"mesh.vert", "lib/local.glsl", "lib/sibling.glsl", "lib/root.glsl",
                             "lib/cycle_a.glsl", "lib/cycle_b.glsl"}) {
        require(contains(synthetic.shaderSourcePaths, name), std::string("missing probe: ") + name);
    }
    require(contains(synthetic.includeSourcePaths, "mgfx/Test.h"), "missing include-root fallback");
    require(contains(synthetic.absentShaderSourcePaths, "lib/missing.glsl"), "missing absent probe");
    require(contains(synthetic.absentShaderSourcePaths, "lib/lib/root.glsl"), "missing fallback probe");
    require(contains(synthetic.absentShaderSourcePaths, "shadow.vert"), "missing conditional probe");
    require(contains(synthetic.absentIncludeSourcePaths, "lib/missing.glsl"), "missing include-root probe");
    require(hasRule(synthetic, "missing-shader-include"), "missing include was accepted");
    require(hasRule(synthetic, "cyclic-shader-include"), "include cycle was accepted");
    require(hasRule(synthetic, "unsafe-shader-include"), "absolute include was accepted");
    require(hasRule(synthetic, "unsafe-source-path"), "out-of-root symlink was accepted");
    const auto legacy = mgfx::pbr::validateShaderContract(shaders);
    require(legacy.size() == synthetic.failures.size(), "legacy failure count differs");
    for (std::size_t i = 0; i < legacy.size(); ++i) {
        require(legacy[i].shaderRelPath == synthetic.failures[i].shaderRelPath &&
                legacy[i].rule == synthetic.failures[i].rule &&
                legacy[i].detail == synthetic.failures[i].detail,
                "legacy failure differs");
    }
    bool threw = false;
    try { (void)mgfx::pbr::inspectShaderContractOrThrow(shaders); }
    catch (const std::runtime_error&) { threw = true; }
    require(threw, "throwing inspector accepted failures");
    std::cout << "shader contract inspection passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
