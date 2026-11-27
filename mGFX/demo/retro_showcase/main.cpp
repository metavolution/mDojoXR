// demo/retro_showcase/main.cpp — Retro Stylized Effects Showcase
//
// Demonstrates Phase 24.0 - Phase 28.0 features:
// - Digital Glitch
// - VHS Distortion
// - Comic Book Halftone
// - 8-bit Pixelation / Posterization
// - ASCII Art

#include <cmath>
#include <cstdio>
#include <glm/gtc/matrix_transform.hpp>
#include "mgfx/Engine.h"

using namespace mgfx;

int main(int argc, char** argv) try {
    vk::Context ctx(vk::Context::CreateInfo{
        .title = "mGFX — Retro Showcase (Glitch, VHS, Halftone, Pixelation, ASCII)"
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine::Config cfg{};
    cfg.validateShaderContract = true;
    cfg.quality = RenderQuality::ultra();
    cfg.quality.parseFromArgv(argc, argv);
    
    // Enable all retro effects so their pipelines/features are ready
    cfg.quality.digitalGlitchEnabled = true;
    cfg.quality.vhsDistortionEnabled = true;
    cfg.quality.halftoneEnabled = true;
    cfg.quality.pixelationEnabled = true;
    cfg.quality.asciiArtEnabled = true;
    cfg.quality.synthwaveEnabled = true;
    cfg.quality.embossEnabled = true;
    cfg.quality.duotoneEnabled = true;
    cfg.quality.sobelEnabled = true;
    cfg.quality.ortonEnabled = true;

    // Start with them off (strength = 0)
    cfg.postProcess.digitalGlitchStrength = 0.0f;
    cfg.postProcess.vhsDistortionStrength = 0.0f;
    cfg.postProcess.halftoneStrength = 0.0f;
    cfg.postProcess.pixelationStrength = 0.0f;
    cfg.postProcess.asciiArtStrength = 0.0f;
    cfg.postProcess.synthwaveStrength = 0.0f;
    cfg.postProcess.celShadingStrength = 0.0f;
    cfg.postProcess.celShadingLevels = 4.0f;
    cfg.postProcess.pencilSketchStrength = 0.0f;
    cfg.postProcess.embossStrength = 0.0f;
    cfg.postProcess.duotoneStrength = 0.0f;
    cfg.postProcess.sobelStrength = 0.0f;
    cfg.postProcess.ortonStrength = 0.0f;
    
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
#ifdef MGFX_DEMO_FONT_PATH
    cfg.text.fontPath = MGFX_DEMO_FONT_PATH;
    cfg.text.fontPixelHeight = 24.0f;
#endif

    Engine engine(ctx, swap, loop, cfg);

    vk::Mesh cube = vk::Mesh::makeCube(engine.context());
    vk::Mesh sphere = vk::Mesh::makeSphere(engine.context(), 64, 64);

    pbr::Material mtlGround{};
    mtlGround.baseColorFactor = math::vec4(0.15f, 0.1f, 0.1f, 1.0f);
    mtlGround.roughness = 0.9f;
    mtlGround.metallic = 0.0f;
    MaterialHandle hGround = engine.materials()->createMaterial(mtlGround);

    pbr::Material mtlMetal{};
    mtlMetal.baseColorFactor = math::vec4(0.9f, 0.1f, 0.5f, 1.0f); // Pink neon
    mtlMetal.roughness = 0.1f;
    mtlMetal.metallic = 1.0f;
    mtlMetal.emissiveStrength = 2.0f;
    mtlMetal.emissiveFactor = math::vec3(0.9f, 0.1f, 0.5f);
    MaterialHandle hMetal = engine.materials()->createMaterial(mtlMetal);

    pbr::Atmosphere atmo{};
    atmo.horizonTint = math::vec3(0.1f, 0.0f, 0.2f);
    atmo.zenithTint = math::vec3(0.01f, 0.0f, 0.05f);
    atmo.worldRadiance = 0.05f;
    engine.setAtmosphere(atmo);
    
    pbr::LightSourceRegistry reg{};
    pbr::LightDescriptor sun{};
    sun.kind = pbr::LightKind::Directional;
    sun.positionOrDirection = glm::normalize(math::vec3(1.0f, -0.5f, 1.0f));
    sun.color = math::vec3(0.5f, 0.8f, 1.0f);
    sun.radiance = 1.0f;
    sun.castsShadow = true;
    reg.slots[0] = sun;
    reg.activeCount = 1;
    engine.setLights(reg);

    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        t += 1.0 / 60.0;

        int cycle = ((int)(t / 3.0)) % 12;
        
        // Runtime scalar tuning is explicit; quality/resource ownership
        // remains fixed by the Engine generation.
        auto post = engine.postProcessSettings();

        // Reset all
        post.digitalGlitchStrength = 0.0f;
        post.vhsDistortionStrength = 0.0f;
        post.halftoneStrength = 0.0f;
        post.pixelationStrength = 0.0f;
        post.asciiArtStrength = 0.0f;
        post.synthwaveStrength = 0.0f;
        post.celShadingStrength = 0.0f;
        post.pencilSketchStrength = 0.0f;
        post.embossStrength = 0.0f;
        post.duotoneStrength = 0.0f;
        post.sobelStrength = 0.0f;
        post.ortonStrength = 0.0f;

        const char* modeText = "";

        if (cycle == 0) {
            post.vhsDistortionStrength = 1.0f;
            post.digitalGlitchStrength = 0.3f;
            modeText = "Mode: VHS + Glitch";
        } else if (cycle == 1) {
            post.halftoneStrength = 1.0f;
            post.halftoneScale = 0.8f;
            modeText = "Mode: Comic Halftone";
        } else if (cycle == 2) {
            post.pixelationStrength = 1.0f;
            post.pixelationDownscale = 8.0f;
            post.posterizationSteps = 4.0f; // blocky + limited colors
            modeText = "Mode: 8-bit Pixelation / Posterization";
        } else if (cycle == 3) {
            post.asciiArtStrength = 1.0f;
            post.asciiArtCharSize = 8.0f;
            modeText = "Mode: ASCII Art";
        } else if (cycle == 4) {
            post.vhsDistortionStrength = 0.8f;
            post.digitalGlitchStrength = 0.5f;
            post.pixelationStrength = 0.5f;
            post.pixelationDownscale = 4.0f;
            post.posterizationSteps = 16.0f;
            modeText = "Mode: SYSTEM MELTDOWN";
        } else if (cycle == 5) {
            post.synthwaveStrength = 1.0f;
            modeText = "Mode: Synthwave / Outrun";
        } else if (cycle == 6) {
            post.celShadingStrength = 1.0f;
            post.celShadingLevels = 4.0f;
            modeText = "Mode: Cel Shading";
        } else if (cycle == 7) {
            post.pencilSketchStrength = 1.0f;
            post.pencilSketchResolution = 800.0f;
            modeText = "Mode: Pencil Sketch";
        } else if (cycle == 8) {
            post.embossStrength = 1.0f;
            modeText = "Mode: Emboss";
        } else if (cycle == 9) {
            post.duotoneStrength = 1.0f;
            post.duotoneColorHigh = math::vec4(1.0f, 0.5f, 0.0f, 1.0f);
            post.duotoneColorLow = math::vec4(0.0f, 0.0f, 0.5f, 1.0f);
            modeText = "Mode: Duotone (Orange / Navy)";
        } else if (cycle == 10) {
            post.sobelStrength = 1.0f;
            modeText = "Mode: Sobel Edge Detection";
        } else if (cycle == 11) {
            post.ortonStrength = 1.0f;
            modeText = "Mode: Orton Effect (Dreamy Soft Focus)";
        }

        engine.setPostProcessSettings(post);

        Camera cam{
            .eye = math::vec3(15.0f * std::cos(t * 0.5), 6.0f, 15.0f * std::sin(t * 0.5)),
            .target = math::vec3(0.0f, 2.0f, 0.0f),
            .fovYRad = math::radians(60.0f),
        };

        engine.runFrame(cam, [&](Drawable& draw) {
            math::mat4 floor = glm::scale(glm::translate(math::mat4(1.0f), math::vec3(0.0f, 0.0f, 0.0f)), math::vec3(20.0f, 0.1f, 20.0f));
            draw.draw(cube, hGround, floor);

            math::vec3 centerPos(0.0f, 3.0f + std::sin(t * 2.0f), 0.0f);
            math::mat4 centerCore = glm::scale(glm::translate(math::mat4(1.0f), centerPos), math::vec3(2.5f));
            centerCore = glm::rotate(centerCore, (float)t, math::vec3(1.0f, 1.0f, 0.0f));
            draw.draw(cube, hMetal, centerCore);

            for (int i = 0; i < 5; ++i) {
                float angle = (float)i * 1.25f + (float)t;
                math::vec3 pos(8.0f * std::cos(angle), 1.0f + 2.0f * std::sin(angle * 2.0f), 8.0f * std::sin(angle));
                math::mat4 orbit = glm::scale(glm::translate(math::mat4(1.0f), pos), math::vec3(1.0f));
                draw.draw(sphere, hMetal, orbit);
            }

            draw.drawText("Retro Stylized Showcase", math::vec2(20.0f, 20.0f), 28.0f);
            draw.drawText(modeText, math::vec2(20.0f, 50.0f), 20.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx retro showcase demo] fatal: %s\n", e.what());
    return 1;
}
