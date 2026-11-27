#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#include "persistence/SidecarFile.h"

namespace {

bool fail(const char* message) {
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

std::string slurp(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

}  // namespace

int main() {
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / "mdojo_sidecar_file_contract";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    if (ec) {
        fail("could not create temporary test directory");
        return 1;
    }

    const std::filesystem::path output = root / "combat-summary.json";
    const std::string first = "{\"schema\":1,\"score\":10}\n";
    if (!mdojo::writeSidecarText(output.string(), first) || slurp(output) != first) {
        fail("initial sidecar write did not publish the complete document");
        return 1;
    }

    // A stale temporary file must never be mistaken for the new document.
    {
        std::ofstream stale(output.string() + ".tmp", std::ios::binary);
        stale << "partial";
    }
    const std::string replacement = "{\"schema\":1,\"score\":20}\n";
    if (!mdojo::writeSidecarText(output.string(), replacement) || slurp(output) != replacement) {
        fail("replacement sidecar did not atomically publish the new document");
        return 1;
    }
    if (std::filesystem::exists(output.string() + ".tmp")) {
        fail("successful sidecar publication left a temporary artifact");
        return 1;
    }

    const std::filesystem::path missing = root / "missing" / "combat-summary.json";
    if (mdojo::writeSidecarText(missing.string(), replacement)) {
        fail("unwritable sidecar path unexpectedly succeeded");
        return 1;
    }
    if (std::filesystem::exists(missing.string() + ".tmp")) {
        fail("failed sidecar write left a temporary artifact");
        return 1;
    }

    std::filesystem::remove_all(root, ec);
    std::cout << "sidecar file contract ok\n";
    return 0;
}
