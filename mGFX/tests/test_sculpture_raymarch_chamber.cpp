#include "SculptureRaymarcher.h"
#include "SculptureProgram.h"
#include "SculpturePresets.h"

#include <iostream>
#include <cassert>
#include <cmath>
#include <vector>
#include <fstream>
#include <string>

using namespace epi_sculpt;

namespace {

void testChamberConfigAndDistance() {
    std::cout << "[Test 1] Chamber Config & Distance Bounds... ";
    
    SculptureRaymarchConfig config{};
    assert(config.chamberMode == SdfChamberMode::EpimorphicChamber);
    assert(config.maxSteps == 128);
    assert(config.hitEpsilon > 0.0f);

    SculptureRaymarcher raymarcher(config);
    SculptureProgram program{};

    // Evaluate distance at origin (center of chamber)
    float dOrigin = raymarcher.estimateChamberDistance(SculptureVec3{0.0f, 0.0f, 0.0f}, program, 0.0f, 0.0f);
    assert(!std::isnan(dOrigin));
    assert(!std::isinf(dOrigin));

    // Evaluate distance across a 3D grid
    for (float x = -3.0f; x <= 3.0f; x += 1.5f) {
        for (float y = -3.0f; y <= 3.0f; y += 1.5f) {
            for (float z = -3.0f; z <= 3.0f; z += 1.5f) {
                float d = raymarcher.estimateChamberDistance(SculptureVec3{x, y, z}, program, 0.5f, 0.0f);
                assert(!std::isnan(d));
                assert(!std::isinf(d));
            }
        }
    }
    std::cout << "PASSED\n";
}

void testTetrahedralNormals() {
    std::cout << "[Test 2] Tetrahedral Normal Gradient... ";
    
    SculptureRaymarcher raymarcher{};
    SculptureProgram program{};

    const std::vector<SculptureVec3> testPoints = {
        {1.0f, 0.0f, 0.0f},
        {0.0f, 1.2f, 0.0f},
        {0.5f, 0.5f, 0.5f},
        {-1.1f, 0.2f, -0.8f}
    };

    for (const auto& pt : testPoints) {
        SculptureVec3 normal = raymarcher.computeTetrahedralNormal(pt, program, 0.0f, 0.0f, 0.002f);
        float lenSq = normal.x * normal.x + normal.y * normal.y + normal.z * normal.z;
        float len = std::sqrt(lenSq);
        assert(!std::isnan(len));
        assert(len >= 0.90f && len <= 1.10f);
    }
    std::cout << "PASSED\n";
}

void testSphereTracingRayHit() {
    std::cout << "[Test 3] Sphere Tracing Ray Hit & Shading... ";
    
    SculptureRaymarcher raymarcher{};
    SculptureProgram program{};

    // Camera at (0, 0, 5) looking at origin (0, 0, 0)
    SculptureRay ray{
        .origin = SculptureVec3{0.0f, 0.0f, 4.0f},
        .direction = SculptureVec3{0.0f, 0.0f, -1.0f}
    };

    SculptureRayHit hit = raymarcher.marchRay(ray, program, 0.0f, 0.0f, {});
    assert(hit.hit);
    assert(hit.distance > 0.0f && hit.distance < 4.0f);
    assert(hit.stepCount < 128);
    assert(hit.ambientOcclusion >= 0.0f && hit.ambientOcclusion <= 1.0f);
    assert(hit.r >= 0.0f && hit.r <= 1.0f);
    assert(hit.g >= 0.0f && hit.g <= 1.0f);
    assert(hit.b >= 0.0f && hit.b <= 1.0f);

    std::cout << "PASSED (Hit at dist: " << hit.distance << ", steps: " << hit.stepCount << ")\n";
}

void testVolumetricInScattering() {
    std::cout << "[Test 4] Volumetric Participating Media In-Scattering... ";
    
    SculptureRaymarchConfig cfg{};
    cfg.enableVolumetricFog = true;
    cfg.fogDensityScale = 0.50f;
    SculptureRaymarcher raymarcher(cfg);
    SculptureProgram program{};

    SculptureRay ray{
        .origin = SculptureVec3{0.0f, 0.0f, 4.0f},
        .direction = SculptureVec3{0.0f, 0.0f, -1.0f}
    };

    SculptureRayHit hit = raymarcher.marchVolumetricRay(ray, program, 0.0f, 0.0f, {});
    assert(hit.transmittance >= 0.0f && hit.transmittance <= 1.0f);
    assert(!std::isnan(hit.volumetricR));
    assert(!std::isnan(hit.volumetricG));
    assert(!std::isnan(hit.volumetricB));
    assert(hit.volumetricR >= 0.0f);
    assert(hit.volumetricG >= 0.0f);
    assert(hit.volumetricB >= 0.0f);

    std::cout << "PASSED (Transmittance: " << hit.transmittance << ")\n";
}

void testOpenClKernelFilesIntegrity() {
    std::cout << "[Test 5] OpenCL Kernel Files Integrity... ";

    const std::vector<std::string> sdfCandidates = {
        "3dEpiSculpTMorph/kernels/EpiSdf.clh",
        "../3dEpiSculpTMorph/kernels/EpiSdf.clh",
        "../../3dEpiSculpTMorph/kernels/EpiSdf.clh",
        "/mnt/cstore/store/code/epiC/3dEpiSculpTMorph/kernels/EpiSdf.clh"
    };

    std::ifstream sdfH;
    for (const auto& path : sdfCandidates) {
        sdfH.open(path);
        if (sdfH.is_open()) break;
    }
    assert(sdfH.is_open() && "EpiSdf.clh must exist");
    std::string line;
    bool foundChamberFunc = false;
    while (std::getline(sdfH, line)) {
        if (line.find("epi_sdf_epimorphic_chamber") != std::string::npos) {
            foundChamberFunc = true;
            break;
        }
    }
    assert(foundChamberFunc && "epi_sdf_epimorphic_chamber must be declared in EpiSdf.clh");

    const std::vector<std::string> raymarchCandidates = {
        "3dEpiSculpTMorph/kernels/SculptureRaymarch.cl",
        "../3dEpiSculpTMorph/kernels/SculptureRaymarch.cl",
        "../../3dEpiSculpTMorph/kernels/SculptureRaymarch.cl",
        "/mnt/cstore/store/code/epiC/3dEpiSculpTMorph/kernels/SculptureRaymarch.cl"
    };

    std::ifstream raymarchCl;
    for (const auto& path : raymarchCandidates) {
        raymarchCl.open(path);
        if (raymarchCl.is_open()) break;
    }
    assert(raymarchCl.is_open() && "SculptureRaymarch.cl must exist");
    bool foundKernel = false;
    bool foundGeodesicInclude = false;
    while (std::getline(raymarchCl, line)) {
        if (line.find("raymarch_sculpture_chamber") != std::string::npos) {
            foundKernel = true;
        }
        if (line.find("EpiGeodesic.clh") != std::string::npos) {
            foundGeodesicInclude = true;
        }
    }
    assert(foundKernel && "raymarch_sculpture_chamber kernel must be declared in SculptureRaymarch.cl");
    assert(foundGeodesicInclude && "implicit raymarcher must include the null-geodesic integrator");

    const std::vector<std::string> geodesicCandidates = {
        "3dEpiSculpTMorph/kernels/EpiGeodesic.clh",
        "../3dEpiSculpTMorph/kernels/EpiGeodesic.clh",
        "../../3dEpiSculpTMorph/kernels/EpiGeodesic.clh",
        "/mnt/cstore/store/code/epiC/3dEpiSculpTMorph/kernels/EpiGeodesic.clh"
    };
    std::ifstream geodesicClh;
    for (const auto& path : geodesicCandidates) {
        geodesicClh.open(path);
        if (geodesicClh.is_open()) break;
    }
    assert(geodesicClh.is_open() && "EpiGeodesic.clh must exist");
    bool foundMidpointIntegrator = false;
    bool foundHorizonContract = false;
    while (std::getline(geodesicClh, line)) {
        foundMidpointIntegrator = foundMidpointIntegrator
            || line.find("epi_integrate_null_geodesic_midpoint") != std::string::npos;
        foundHorizonContract = foundHorizonContract
            || line.find("epi_schwarzschild_radius") != std::string::npos;
    }
    assert(foundMidpointIntegrator && foundHorizonContract);

    std::cout << "PASSED\n";
}

} // namespace

int main() {
    std::cout << "=== Running Sculpture Raymarch Chamber Test Suite ===\n";
    testChamberConfigAndDistance();
    testTetrahedralNormals();
    testSphereTracingRayHit();
    testVolumetricInScattering();
    testOpenClKernelFilesIntegrity();
    std::cout << "=== ALL RAYMARCH CHAMBER TESTS PASSED (100%) ===\n";
    return 0;
}
