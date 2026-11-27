// Real glTF loading regression for the one-stream texture transform policy.
// Pass the path to tests/fixtures/gltf_uv_transform as argv[1]. Compile the
// loader and this test with MGFX_BOUNDARY_LOGGING=1 to check the drop reports.
#include "mgfx/scene/BoundaryDropLogger.h"
#include "mgfx/scene/EmbeddedImageStore.h"
#include "mgfx/scene/gltf/GLTFLoader.h"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>

namespace {
bool close(float actual, float expected) {
    return std::abs(actual - expected) < 1e-5f;
}

bool check(const std::filesystem::path& path, bool transformed, std::size_t drops) {
    auto& logger = mgfx::scene::BoundaryDropLogger::instance();
    logger.reset();
    mgfx::scene::gltf::GLTFLoader loader;
    mgfx::scene::FormatLoadOutcome outcome;
    if (!loader.load(path.string(), outcome) || !outcome.success || outcome.scene.meshes.empty()) {
        std::cerr << "load failed: " << path << '\n';
        for (const auto& d : outcome.diagnostics) std::cerr << d.message << '\n';
        return false;
    }

    bool found[3] = {};
    bool ok = true;
    for (const auto& mesh : outcome.scene.meshes) {
        for (const auto& v : mesh.vertices) {
            int index = -1;
            if (close(v.position.x, 0) && close(v.position.y, 0)) index = 0;
            if (close(v.position.x, 1) && close(v.position.y, 0)) index = 1;
            if (close(v.position.x, 0) && close(v.position.y, 1)) index = 2;
            if (index < 0) continue;
            constexpr float identity[][2] = {{1, 0}, {0, 1}, {0, 0}};
            constexpr float rotated[][2] = {{.25f, 1.5f}, {-.75f, -.5f}, {.25f, -.5f}};
            const auto& expected = transformed ? rotated[index] : identity[index];
            found[index] = true;
            if (!close(v.uv.x, expected[0]) || !close(v.uv.y, expected[1])) {
                std::cerr << path << " vertex " << index << " UV (" << v.uv.x << ", "
                          << v.uv.y << ") expected (" << expected[0] << ", " << expected[1] << ")\n";
                ok = false;
            }
        }
    }
    for (bool f : found) ok &= f;
#if MGFX_BOUNDARY_LOGGING
    if (logger.distinctDropCount() != drops) {
        std::cerr << path << " expected " << drops << " distinct boundary drops, got "
                  << logger.distinctDropCount() << '\n';
        ok = false;
    }
#else
    (void)drops;
#endif
    for (const auto& texture : outcome.scene.textures)
        mgfx::scene::EmbeddedImageStore::instance().release(texture.uri);
    return ok;
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: test_gltf_uv_transform FIXTURE_DIRECTORY\n";
        return 2;
    }
    const std::filesystem::path dir(argv[1]);
    const bool transformed = check(dir / "transformed.gltf", true, 3);
    const bool identity = check(dir / "identity.gltf", false, 0);
    // The sole active transmission slot supplies the baked transform. Only its
    // unsupported TEXCOORD_1 selection is a boundary drop.
    const bool absentBase = check(dir / "absent_base.gltf", true, 1);
    if (!transformed || !identity || !absentBase) return 1;
    std::cout << "glTF UV transform and diagnostic controls passed\n";
    return 0;
}
