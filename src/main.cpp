// mDojoXR — VR dojo serious-game runtime on mGFX.
//
// Entry point stays thin: parse CLI, hand off to DojoApp.

#include <cstdio>
#include <exception>
#include <filesystem>
#include <system_error>
#include <utility>

#include "app/AssetPreflightCommand.h"
#include "app/AmbientProbePreflightCommand.h"
#include "app/DojoApp.h"

namespace {

// mGFX loads shaders from cwd-relative `shaders/*.spv` (cooked into the
// build dir and symlinked next to the binary). When launched from another
// directory, rehome the process to the executable's directory so shaders,
// assets, and the default sessions/ dir resolve the same as `cd build`.
void rehomeToExecutableDir() {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::exists("shaders/mesh.vert.spv", ec)) return;

    const fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    if (ec) return;
    const fs::path exeDir = exe.parent_path();
    if (!fs::exists(exeDir / "shaders/mesh.vert.spv", ec)) return;

    fs::current_path(exeDir, ec);
    if (!ec) {
        std::printf("[mdojoxr] no shaders/ in cwd — running from %s\n",
                    exeDir.c_str());
    }
}

}  // namespace

int main(int argc, char** argv) try {
    namespace fs = std::filesystem;
    // Preserve the caller's explicit screenshot destination before rehoming
    // for build-local shaders and assets.  The default remains intentionally
    // build-local (preview.ppm), matching the documented `cd build` workflow.
    std::error_code launchPathError;
    const fs::path launchDirectory = fs::current_path(launchPathError);
    mdojo::AppOptions options = mdojo::parseOptions(argc, argv);
    if (!launchPathError && options.screenshotPathExplicit) {
        const fs::path requestedPath(options.screenshotPath);
        if (requestedPath.is_relative()) {
            options.screenshotPath = (launchDirectory / requestedPath).lexically_normal().string();
        }
    }
    if (!launchPathError && !options.gfxProfileReportPath.empty()) {
        const fs::path requestedPath(options.gfxProfileReportPath);
        if (requestedPath.is_relative()) {
            options.gfxProfileReportPath = (launchDirectory / requestedPath).lexically_normal().string();
        }
    }
    rehomeToExecutableDir();
    if (options.showHelp) {
        mdojo::printUsage(argv[0]);
        return 0;
    }
    switch (options.preflightCommand) {
        case mdojo::PreflightCommand::Assets:
            return mdojo::runAssetPreflightCommand(options);
        case mdojo::PreflightCommand::AmbientProbe:
            return mdojo::runAmbientProbePreflightCommand(options);
        case mdojo::PreflightCommand::None:
            break;
    }
    mdojo::DojoApp app(std::move(options));
    return app.run();
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mdojoxr] fatal: %s\n", e.what());
    return 1;
}
catch (...) {
    std::fprintf(stderr, "[mdojoxr] fatal: unknown non-standard exception\n");
    return 1;
}
