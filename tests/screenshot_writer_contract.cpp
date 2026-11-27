#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <iostream>
#include <string>

#include "render/ScreenshotWriter.h"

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
        std::filesystem::temp_directory_path() / "mdojo_screenshot_writer_contract";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    if (ec) {
        fail("could not create temporary test directory");
        return 1;
    }

    const std::filesystem::path output = root / "capture.ppm";
    const std::array<uint8_t, 16> bright = {
        10, 20, 30, 255, 40, 50, 60, 255,
        70, 80, 90, 255, 100, 110, 120, 255,
    };
    mdojo::ScreenshotPublicationReceipt receipt;
    if (!mdojo::writeScreenshotPpm(output.string(), 2, 2, bright.data(), false, &receipt)) {
        fail("initial screenshot write failed");
        return 1;
    }
    const std::string first = slurp(output);
    if (first.rfind("P6\n2 2\n255\n", 0) != 0 || first.size() != 23) {
        fail("initial screenshot has an invalid PPM body");
        return 1;
    }
    // Independently calculated from the literal header + RGB fixture bytes.
    if (!receipt.valid() || receipt.imageBytes != 23 ||
        receipt.imageFnv1a64 != 0x25b3e043fa8c3dbbull) {
        fail("RGBA publication receipt does not identify encoded PPM bytes");
        return 1;
    }

    const std::array<uint8_t, 16> replacement = {
        120, 110, 100, 255, 90, 80, 70, 255,
        60, 50, 40, 255, 30, 20, 10, 255,
    };
    if (!mdojo::writeScreenshotPpm(output.string(), 2, 2, replacement.data(), true, &receipt)) {
        fail("replacement screenshot write failed");
        return 1;
    }
    const std::string second = slurp(output);
    if (second == first || std::filesystem::exists(output.string() + ".tmp")) {
        fail("replacement did not publish a clean new capture");
        return 1;
    }
    if (!receipt.valid() || receipt.imageBytes != 23 ||
        receipt.imageFnv1a64 != 0x10a3bfb87ab4736bull) {
        fail("BGRA receipt did not hash the encoded RGB channel order");
        return 1;
    }

    if (mdojo::writeScreenshotPpm(output.string(), 0, 2, replacement.data(), false, &receipt) ||
        receipt.valid()) {
        fail("invalid dimensions unexpectedly wrote a screenshot");
        return 1;
    }
    if (slurp(output) != second) {
        fail("invalid write replaced the prior complete screenshot");
        return 1;
    }

    const std::filesystem::path missing = root / "missing" / "capture.ppm";
    receipt = {23, 123}; // A failed retry must not preserve an older receipt.
    if (mdojo::writeScreenshotPpm(missing.string(), 2, 2, replacement.data(), false, &receipt) ||
        receipt.valid()) {
        fail("unwritable screenshot path unexpectedly succeeded");
        return 1;
    }
    if (std::filesystem::exists(missing.string() + ".tmp")) {
        fail("failed screenshot write left a temporary artifact");
        return 1;
    }

    const auto blocked = root / "destination-is-a-directory";
    std::filesystem::create_directory(blocked);
    receipt = {23, 123};
    if (mdojo::writeScreenshotPpm(blocked.string(), 2, 2, bright.data(), false, &receipt) ||
        receipt.valid() || !std::filesystem::is_directory(blocked) ||
        std::filesystem::exists(blocked.string() + ".tmp")) {
        fail("failed native publication exposed a receipt or left a temporary file");
        return 1;
    }

    std::filesystem::remove_all(root, ec);
    std::cout << "screenshot writer contract ok\n";
    return 0;
}
