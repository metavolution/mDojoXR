#include "SculptureGeometryExporter.h"
#include "SculptureIsosurface.h"
#include "SculpturePresets.h"
#include "SculptureProgram.h"

#include <cstdio>
#include <cmath>
#include <fstream>
#include <string>
#include <vector>
#include <filesystem>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[GeometryExport] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;

    const std::filesystem::path tempDir = "/mnt/cstore/store/code/epiC/docu/work-tmp";
    std::filesystem::create_directories(tempDir);

    const auto objPath = (tempDir / "test_export_torus.obj").string();
    const auto stlPath = (tempDir / "test_export_torus.stl").string();
    const auto plyPath = (tempDir / "test_export_particles.ply").string();
    const auto tubeObjPath = (tempDir / "test_export_tubes.obj").string();

    // -------------------------------------------------------------------------
    // Test 1: Wavefront OBJ Isosurface Export & Validation
    // -------------------------------------------------------------------------
    {
        SculptureProgram prog(sculpturePresets()[0].params);
        IsosurfaceConfig cfg{};
        cfg.resolution = 18;
        cfg.isoLevel = 0.35f;
        auto mesh = SculptureIsosurface::extractMesh(prog, 0.2f, 0.4f, {}, cfg);

        if (mesh.empty()) {
            return fail("Extracted mesh for OBJ export is empty");
        }

        if (!SculptureGeometryExporter::exportWavefrontObj(mesh, objPath, "TorusChamber")) {
            return fail("exportWavefrontObj returned false");
        }

        // Verify exported OBJ file exists and has content
        std::ifstream in(objPath);
        if (!in.is_open()) {
            return fail("Failed to open exported OBJ file for reading");
        }

        std::string line;
        std::size_t vertexLines = 0;
        std::size_t faceLines = 0;
        while (std::getline(in, line)) {
            if (line.rfind("v ", 0) == 0) vertexLines++;
            if (line.rfind("f ", 0) == 0) faceLines++;
        }

        if (vertexLines != mesh.vertices.size()) {
            return fail("OBJ vertex count mismatch");
        }
        if (faceLines != mesh.triangleCount()) {
            return fail("OBJ face count mismatch");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Binary STL (3D Printing Standard) Watertight Export
    // -------------------------------------------------------------------------
    {
        SculptureProgram prog(sculpturePresets()[0].params);
        IsosurfaceConfig cfg{};
        cfg.resolution = 18;
        cfg.isoLevel = 0.35f;
        auto mesh = SculptureIsosurface::extractMesh(prog, 0.2f, 0.4f, {}, cfg);

        if (!SculptureGeometryExporter::exportBinaryStl(mesh, stlPath)) {
            return fail("exportBinaryStl returned false");
        }

        std::ifstream in(stlPath, std::ios::binary | std::ios::ate);
        if (!in.is_open()) {
            return fail("Failed to open exported STL file for reading");
        }

        const auto fileSize = static_cast<std::size_t>(in.tellg());
        const std::size_t expectedSize = 84 + 50 * mesh.triangleCount();
        if (fileSize != expectedSize) {
            return fail("Binary STL file size != 84 + 50 * triangleCount");
        }

        // Read triangle count from binary header
        in.seekg(80, std::ios::beg);
        std::uint32_t readTriCount = 0;
        in.read(reinterpret_cast<char*>(&readTriCount), sizeof(readTriCount));
        if (readTriCount != mesh.triangleCount()) {
            return fail("Binary STL header triangle count mismatch");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Stanford PLY Point Cloud Particle Export
    // -------------------------------------------------------------------------
    {
        SculptureProgram prog(sculpturePresets()[15].params); // Preset 16 Chaos Nexus
        const auto snap = prog.evaluate(0.5f, 0.5f);

        if (!SculptureGeometryExporter::exportPointCloudPly(snap, plyPath)) {
            return fail("exportPointCloudPly returned false");
        }

        std::ifstream in(plyPath);
        if (!in.is_open()) {
            return fail("Failed to open exported PLY file");
        }

        std::string line;
        bool foundHeader = false;
        bool foundVertexElement = false;
        while (std::getline(in, line)) {
            if (line == "ply") foundHeader = true;
            if (line.rfind("element vertex", 0) == 0) foundVertexElement = true;
        }

        if (!foundHeader || !foundVertexElement) {
            return fail("PLY file missing required format headers");
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: 3D Streamline Tube Polygonizer & Manifold Generation
    // -------------------------------------------------------------------------
    {
        SculptureProgram prog(sculpturePresets()[15].params); // Chaos Nexus
        auto streamlines = SculptureGeometryExporter::traceAttractorStreamlines(prog, 0.5f, 0.5f, 8, 50, 0.03f);

        if (streamlines.size() != 8) {
            return fail("traceAttractorStreamlines did not produce 8 streamlines");
        }

        for (const auto& curve : streamlines) {
            if (curve.size() != 51) { // initial + 50 steps
                return fail("Streamline curve step count mismatch");
            }
        }

        StreamlineTubeConfig tubeCfg{};
        tubeCfg.radius = 0.04f;
        tubeCfg.radialSegments = 8;
        tubeCfg.generateCaps = true;

        auto tubeMesh = SculptureGeometryExporter::generateStreamlineTubesMesh(streamlines, tubeCfg);
        if (tubeMesh.empty() || tubeMesh.triangleCount() == 0) {
            return fail("generateStreamlineTubesMesh generated empty tube mesh");
        }

        // Validate normals and AABB
        for (const auto& v : tubeMesh.vertices) {
            if (!std::isfinite(v.position.x) || !std::isfinite(v.position.y) || !std::isfinite(v.position.z)) {
                return fail("Tube mesh vertex position is non-finite");
            }
            if (!std::isfinite(v.normal.x) || !std::isfinite(v.normal.y) || !std::isfinite(v.normal.z)) {
                return fail("Tube mesh normal is non-finite");
            }
        }

        if (tubeMesh.aabbMin.x >= tubeMesh.aabbMax.x ||
            tubeMesh.aabbMin.y >= tubeMesh.aabbMax.y ||
            tubeMesh.aabbMin.z >= tubeMesh.aabbMax.z) {
            return fail("Tube mesh AABB is invalid");
        }

        if (!SculptureGeometryExporter::exportWavefrontObj(tubeMesh, tubeObjPath, "StreamlineChaosTubes")) {
            return fail("Failed to export tube mesh to OBJ");
        }
    }

    // Clean up temporary test files
    std::filesystem::remove(objPath);
    std::filesystem::remove(stlPath);
    std::filesystem::remove(plyPath);
    std::filesystem::remove(tubeObjPath);

    std::printf("[GeometryExport] All checks PASSED.\n");
    return 0;
}
