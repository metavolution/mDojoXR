// Regression contracts for the 2026-09 desktop-preview speckle incident.
// These source-level checks deliberately protect the cross-module ownership
// seam: quality chooses shadow resource ownership, FrameRenderPlan carries it,
// and MeshPass forwards it into the fragment feature flags.

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#include "mgfx/RenderQuality.h"
#include "mgfx/FramePassAdmissionPolicy.h"
#include "mgfx/ShadowOwnershipPolicy.h"
#include "mgfx/pbr/RenderSchema.h"

namespace {

std::string read(const std::filesystem::path& path) {
    std::ifstream stream(path);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

bool require(bool condition, const char* message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}

std::size_t countOccurrences(const std::string& text, const std::string& needle) {
    std::size_t count = 0;
    std::size_t offset = 0;
    while ((offset = text.find(needle, offset)) != std::string::npos) {
        ++count;
        offset += needle.size();
    }
    return count;
}

}  // namespace

int main() {
    bool ok = true;

    // Basic owns no shadow allocation; the sentinel must remain a distinct,
    // non-zero bit so it can never be confused with an ordinary material.
    ok &= require(!mgfx::resolveShadowOwnershipPlan(mgfx::RenderQuality::basic())
                       .cascadedShadows,
                  "basic quality must not own cascaded shadows");
    ok &= require(mgfx::pbr::kFeatureFlagNoShadows != 0U,
                  "no-shadow feature sentinel must be non-zero");

    const std::string engine = read("mGFX/src/Engine.cpp");
    const std::string meshPass = read("mGFX/src/MeshPass.cpp");
    const std::string meshFrag = read("mGFX/shaders/mesh.frag");
    ok &= require(meshFrag.find("gl_FragDepth = gl_FragCoord.z;") <
                      meshFrag.find("if (callerUnlit || unlitMaterial)"),
                  "ordinary and unlit meshes must initialize depth before early returns");
    const std::string clouds = read("mGFX/shaders/lib/clouds.glsl");
    ok &= require(!engine.empty() && !meshPass.empty() && !meshFrag.empty() && !clouds.empty(),
                  "render contract source files must be readable from repo root");
    const mgfx::FramePassAdmission noPipeline = mgfx::resolveFramePassAdmission({
        .cascadedShadowsOwned = true,
        .shadowPipelinesAvailable = false,
    });
    ok &= require(!noPipeline.shadowsEnabled &&
                      engine.find("resolveFramePassAdmission") != std::string::npos,
                  "FrameRenderPlan must use fail-closed shadow admission");
    ok &= require(meshPass.find("plan.shadowsEnabled ? 0u : pbr::kFeatureFlagNoShadows")
                      != std::string::npos,
                  "opaque mesh playback must forward the no-shadow sentinel");
    ok &= require(meshPass.find("| (plan.shadowsEnabled ? 0u : pbr::kFeatureFlagNoShadows)")
                      != std::string::npos,
                  "translucent mesh playback must forward the no-shadow sentinel");
    // NaN fails ordered comparisons.  The positive-only form fails closed,
    // preventing invalid weather/coverage data from entering cloud lighting.
    ok &= require(clouds.find("!(cloudCoverage > 0.01)") != std::string::npos,
                  "cloud coverage gate must fail closed for NaN");
    ok &= require(clouds.find("cloudCoverage <= 0.01") == std::string::npos,
                  "legacy NaN-permissive cloud coverage gate must not return");
    ok &= require(engine.find("mpCfg.ambientProbe = atmosphereIblEnabled(q)")
                      != std::string::npos,
                  "ambient diagnostic must fail closed outside the High/Ultra resource route");
    ok &= require(meshPass.find("MGFX_MESH_AMBIENT_PROBE") != std::string::npos &&
                      meshPass.find("MGFX_MESH_LIGHTING_STAGE\", \"1\"") != std::string::npos,
                  "mesh pass must retain stage-1 default and request an explicit diagnostic variant");
    ok &= require(meshFrag.find("MGFX_MESH_AMBIENT_PROBE=1") != std::string::npos &&
                      meshFrag.find("MGFX_MESH_AMBIENT_PROBE=2") != std::string::npos &&
                      meshFrag.find("MGFX_MESH_AMBIENT_PROBE=3") != std::string::npos,
                  "shader must build zero, analytical, and environment ambient probes");
    ok &= require(meshFrag.find("MGFX_MESH_AMBIENT_PROBE == 2 ||") != std::string::npos,
                  "environment probe must be the only diagnostic route to the irradiance cube");
    ok &= require(meshFrag.find("#if MGFX_MESH_AMBIENT_PROBE == 3") != std::string::npos &&
                      meshFrag.find("ambDiffuse  = vec3(0.0);") != std::string::npos,
                  "zero probe must bypass both ambient producers");
    // Every bounded recovery-stage return can execute in a future tier that
    // owns normal/velocity consumers.  HDR safety alone is insufficient: the
    // matching G-buffer must be written before Stage 0, 1, or 2 returns.
    ok &= require(countOccurrences(meshFrag, "writeNormalGBuffer(N, roughness);") >= 3,
                  "all bounded lighting-stage returns must preserve the G-buffer contract");

    if (!ok) return 1;
    std::cout << "render speckle safety contract: OK\n";
    return 0;
}
