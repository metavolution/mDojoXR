// Device-free declarations for named, bounded consumers. Native construction
// remains the authority for what was committed; --compare checks that receipt.
#include "../../demo/post_duotone/ShaderProfile.h"
#include "mgfx/ShaderSourceRequirements.h"
#include "mgfx/core/Sha256.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/pbr/MaterialPack.h"

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>

namespace fs = std::filesystem;

namespace {

struct Options {
    mgfx::demo::PostDuotoneShaderProfile profile;
    fs::path output;
    fs::path sourceRoot;
    fs::path compare;
};

void usage() {
    std::cout << "Usage: mgfx_shader_profile --output PATH\n"
                 "       [--implementation off|smoothstep|linear] [--composed-fxaa]\n"
                 "       [--source-root MGFX_SOURCE_ROOT] [--compare NATIVE_MANIFEST]\n"
                 "Declares post-duotone-v1 using this build's module options; no device or display.\n"
                 "Use a fresh output path; existing requests/companions are never overwritten.\n"
                 "--source-root also validates sources and writes .sources/.probes/.identity.\n";
}

Options parse(int argc, char** argv) {
    Options options;
#if defined(MGFX_PROFILE_IMPLICIT_GBUFFER)
    options.profile.implicitGBuffer = MGFX_PROFILE_IMPLICIT_GBUFFER != 0;
#endif
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument(argv[i]);
        const auto value = [&]() -> std::string_view {
            if (++i >= argc) throw std::invalid_argument("missing value for " + std::string(argument));
            if (std::string_view(argv[i]).empty()) throw std::invalid_argument("empty option value");
            return argv[i];
        };
        if (argument == "--output") options.output = value();
        else if (argument == "--source-root") options.sourceRoot = value();
        else if (argument == "--compare") options.compare = value();
        else if (argument == "--implementation") options.profile.implementation = value();
        else if (argument == "--composed-fxaa") options.profile.composedFxaa = true;
        else throw std::invalid_argument("unknown option: " + std::string(argument));
    }
    if (options.output.empty()) throw std::invalid_argument("--output is required");
    return options;
}

// Parse only the existing binary receipt format, including its slot count.
// Paths are subsequently checked against the shared declaration, not accepted
// as an unbounded list of files to copy.
mgfx::CommittedShaderArtifacts readNativeReceipt(const fs::path& path,
                                                const Options& options) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot read native receipt: " + path.string());
    mgfx::CommittedShaderArtifacts actual;
    bool profileSeen = false, slotsSeen = false, implementationSeen = false, fxaaSeen = false, implicitSeen = false;
    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto metadata = [&](std::string_view prefix, std::string_view expected, bool& seen) {
            if (!line.starts_with(prefix)) return false;
            if (std::exchange(seen, true)) throw std::runtime_error("duplicate native receipt metadata: " + std::string(prefix));
            if (std::string_view(line).substr(prefix.size()) != expected)
                throw std::runtime_error("native receipt selection mismatch: " + std::string(prefix));
            return true;
        };
        if (metadata("# Profile: ", std::string(mgfx::demo::PostDuotoneShaderProfile::name) +
                     " (fixed consumer, current successful owners)", profileSeen) ||
            metadata("# Duotone implementation: ", options.profile.implementation, implementationSeen) ||
            metadata("# Composed FXAA: ", options.profile.composedFxaa ? "on" : "off", fxaaSeen) ||
            metadata("# Implicit G-buffer build: ", options.profile.implicitGBuffer ? "on" : "off", implicitSeen)) {
            continue;
        } else if (line.starts_with("# Native pipeline slots: ")) {
            if (slotsSeen) throw std::runtime_error("duplicate pipeline count in native receipt");
            std::istringstream number(line.substr(25));
            if (!(number >> actual.pipelineCount) || (number >> std::ws && !number.eof()))
                throw std::runtime_error("invalid native pipeline slot count");
            slotsSeen = true;
        } else if (!line.empty() && line.front() != '#') {
            actual.paths.push_back(line);
        }
    }
    if (input.bad() || !profileSeen || !slotsSeen || !implementationSeen || !fxaaSeen || !implicitSeen)
        throw std::runtime_error("native receipt lacks matching profile/selection/count metadata");
    std::sort(actual.paths.begin(), actual.paths.end());
    if (std::adjacent_find(actual.paths.begin(), actual.paths.end()) != actual.paths.end())
        throw std::runtime_error("duplicate artifact in native receipt");
    return actual;
}

std::string fileHash(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("cannot read identity input: " + path.string());
    std::array<std::uint8_t, 16384> bytes{};
    mgfx::core::Sha256 hash;
    while (input) {
        input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        hash.update(bytes.data(), static_cast<std::size_t>(input.gcount()));
    }
    if (input.bad()) throw std::runtime_error("cannot hash identity input: " + path.string());
    return mgfx::core::sha256DigestHex(hash.finish());
}

void writeFile(const fs::path& path, const std::string& text) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) throw std::runtime_error("cannot open receipt: " + path.string());
    output << text;
    output.close();
    if (!output) throw std::runtime_error("cannot write receipt: " + path.string());
}

void exportProfile(const Options& options) {
    for (const auto* suffix : {"", ".sources", ".probes", ".identity"}) {
        const fs::path path(options.output.string() + suffix);
        if (fs::exists(path) || fs::is_symlink(path))
            throw std::runtime_error("output request already exists; use a fresh path: " + path.string());
    }
    const auto artifacts = options.profile.artifacts();
    if (!options.compare.empty()) options.profile.requireMatches(readNativeReceipt(options.compare, options));

    std::ostringstream sources, probes, identities;
    if (!options.sourceRoot.empty()) {
        const auto inspection = mgfx::pbr::inspectShaderContractOrThrow(options.sourceRoot / "shaders");
        const auto requirements = mgfx::shaderSourceRequirements(inspection);
        sources << "# Present validator inputs/probes, not compiler dependencies\n";
        probes << "# Validator presence observations; preserve conditional lookup\n";
        identities << "# SHA-256 of validator inputs and selected recipe provenance; not complete C++ dependencies, loaded modules or tool-build identity\n";
        auto identityPaths = requirements.present;
        for (const auto& path : requirements.present) {
            sources << path << '\n';
            probes << "present " << path << '\n';
        }
        for (const auto& path : requirements.absent) probes << "absent " << path << '\n';
        // Recipe/schema provenance is separate from runtime source validation.
        for (const char* path : {"include/mgfx/MeshShaderRecipe.h",
                "include/mgfx/PostProcessShaderRecipe.h", "include/mgfx/PostEffectCatalog.h",
                "include/mgfx/RenderQuality.h", "include/mgfx/MeshAmbientProbe.h",
                "include/mgfx/pbr/RenderSchema.h", "include/mgfx/pbr/MaterialPack.h",
                "include/mgfx/vk/ShaderVariant.h", "src/RenderQuality.cpp",
                "demo/post_duotone/ShaderProfile.h", "tools/shader_profile/main.cpp"})
            identityPaths.emplace_back(path);
        std::sort(identityPaths.begin(), identityPaths.end());
        identityPaths.erase(std::unique(identityPaths.begin(), identityPaths.end()), identityPaths.end());
        const auto root = fs::canonical(options.sourceRoot);
        for (const auto& path : identityPaths) {
            const auto resolved = fs::canonical(root / path);
            const auto relative = resolved.lexically_relative(root);
            if (relative.empty() || *relative.begin() == "..")
                throw std::runtime_error("identity input escapes source root: " + path);
            identities << fileHash(resolved) << ' ' << path << '\n';
        }
    }
    std::ostringstream manifest;
    manifest << "# Profile: " << mgfx::demo::PostDuotoneShaderProfile::name << " (offline shared recipe)\n"
             << "# Receipt schema: mgfx-shader-profile-v1\n"
             << "# Duotone implementation: " << options.profile.implementation << '\n'
             << "# Composed FXAA: " << (options.profile.composedFxaa ? "on" : "off") << '\n'
             << "# Implicit G-buffer build: " << (options.profile.implicitGBuffer ? "on" : "off") << '\n'
             << "# Duotone module build: " << (MGFX_ENABLE_DUOTONE_POST ? "on" : "off") << '\n'
             << "# Mesh/post recipe versions: " << mgfx::kMeshShaderRecipeVersion << '/'
             << mgfx::kPostProcessShaderRecipeVersion << '\n'
             << "# Native pipeline slots: " << artifacts.pipelineCount << '\n'
             << "# ABI material/mesh-push/view/post-settings/post-push bytes: "
             << sizeof(mgfx::pbr::PackedMaterialUBO) << '/' << sizeof(mgfx::pbr::MeshPushConstantBlock) << '/'
             << sizeof(mgfx::pbr::ViewBlock) << '/' << sizeof(mgfx::pbr::PostProcessSettingsUBO) << '/'
             << sizeof(mgfx::pbr::PostProcessPushConstantBlock) << '\n'
             << "# Post encoding/stage IDs: " << mgfx::kPostSoftwareSrgbSpecializationId << '/'
             << mgfx::kPostStageSpecializationId << '\n'
             << "# Target: desktop Vulkan1.3; compiler recipe glslc -O --target-env=vulkan1.3\n"
             << "# Presentation format/output encoding: runtime-resolved; Compose is RGBA16F without encoding\n"
             << "# Policy: fixed swatches; same-recipe resize/format rebuild; new lazy demand excluded\n"
             << "# Source inspection: " << (options.sourceRoot.empty() ? "not requested" : "source-only lexical; companion receipts") << '\n';
    for (const auto& path : artifacts.paths) manifest << path << '\n';
    if (!options.sourceRoot.empty()) {
        writeFile(options.output.string() + ".sources", sources.str());
        writeFile(options.output.string() + ".probes", probes.str());
        writeFile(options.output.string() + ".identity", identities.str());
    }
    // The main request is written last, after all selected validation succeeded.
    writeFile(options.output, manifest.str());
    std::cout << "Declared " << artifacts.pipelineCount << " pipeline slots, " << artifacts.paths.size()
              << " modules" << (options.compare.empty() ? "" : "; native receipt agrees") << '\n';
}

} // namespace

int main(int argc, char** argv) try {
    for (int i = 1; i < argc; ++i) if (std::string_view(argv[i]) == "--help") { usage(); return 0; }
    exportProfile(parse(argc, argv));
    return 0;
} catch (const std::exception& error) {
    std::cerr << "[shader profile] " << error.what() << '\n';
    return 1;
}
