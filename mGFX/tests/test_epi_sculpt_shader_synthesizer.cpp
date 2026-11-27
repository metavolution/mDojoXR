#include "../3dEpiSculpTMorph/SculptureShaderSynthesizer.h"
#include "../3dEpiSculpTMorph/SculpturePipelineCoordinator.h"
#include "../3dEpiSculpTMorph/SculpturePresets.h"

#include <cassert>
#include <iostream>
#include <filesystem>

using namespace epi_sculpt;

int main() {
    std::cout << "[TestSculptureShaderSynthesizer] Starting Standalone Shader Synthesizer verification...\n";

    // Test 1: Shadertoy GLSL Generation
    {
        SculptureProgramParams params{};
        params.inner = InnerMap::Exp;
        params.reduction = ReductionMode::AmmannBeenker;
        params.colorEffect = ColorEffectType::GoldenRatio;
        params.worldScale = 1.35f;
        params.feedbackIterations = 7;

        ShaderSynthesisConfig config{};
        config.title = "Golden Quasicrystal Cathedral";
        config.raymarchMaxSteps = 128;

        std::string glsl = SculptureShaderSynthesizer::synthesizeShadertoyGLSL(params, config);
        assert(!glsl.empty());
        assert(glsl.find("void mainImage") != std::string::npos);
        assert(glsl.find("evaluateEpimorphismSDF") != std::string::npos);
        assert(glsl.find("calcNormal") != std::string::npos);
        assert(glsl.find("c_exp") != std::string::npos);
        assert(glsl.find("reduceDomain") != std::string::npos);
        assert(glsl.find("evaluatePalette") != std::string::npos);
        assert(glsl.find("Golden Quasicrystal Cathedral") != std::string::npos);
        std::cout << "  [PASS] Shadertoy GLSL synthesis & symbol verification.\n";
    }

    // Test 2: Vulkan Compute GLSL Generation
    {
        SculptureProgramParams params{};
        params.inner = InnerMap::Sinh;
        params.reduction = ReductionMode::Torus;

        std::string computeGlsl = SculptureShaderSynthesizer::synthesizeVulkanComputeGLSL(params);
        assert(!computeGlsl.empty());
        assert(computeGlsl.find("#version 450") != std::string::npos);
        assert(computeGlsl.find("layout(local_size_x = 16, local_size_y = 16) in;") != std::string::npos);
        assert(computeGlsl.find("imageStore") != std::string::npos);
        std::cout << "  [PASS] Vulkan Compute GLSL synthesis verification.\n";
    }

    // Test 3: Standalone OpenCL Kernel Generation
    {
        SculptureProgramParams params{};
        std::string clSource = SculptureShaderSynthesizer::synthesizeStandaloneOpenCL(params);
        assert(!clSource.empty());
        assert(clSource.find("__kernel void evaluateSculptureStandalone") != std::string::npos);
        std::cout << "  [PASS] Standalone OpenCL kernel synthesis verification.\n";
    }

    // Test 4: File Export Integration
    {
        SculptureProgramParams params{};
        params.inner = InnerMap::RosslerAttractor;
        params.colorEffect = ColorEffectType::Bioluminescence;

        const std::string tmpExportPath = "test_synthesized_shader.glsl";
        bool exportOk = SculptureShaderSynthesizer::exportToFile(tmpExportPath, params);
        assert(exportOk);
        assert(std::filesystem::exists(tmpExportPath));
        std::filesystem::remove(tmpExportPath);
        std::cout << "  [PASS] File export integration verified.\n";
    }

    // Test 5: SculpturePipelineCoordinator Synthesis Method Integration
    {
        SculpturePipelineCoordinator coordinator;
        std::string shader = coordinator.synthesizeShadertoyShader();
        assert(!shader.empty());
        assert(shader.find("mainImage") != std::string::npos);
        std::cout << "  [PASS] SculpturePipelineCoordinator live shader synthesis verified.\n";
    }

    std::cout << "[TestSculptureShaderSynthesizer] ALL 5 SYNTHESIZER SUITES PASSED (100%).\n";
    return 0;
}
