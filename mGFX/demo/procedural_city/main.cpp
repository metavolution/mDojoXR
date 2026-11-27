// demo/procedural_city/main.cpp — showcase for procedural generation, instancing, and emissive materials.
//
// Generates a cyberpunk-style procedural city grid using instanced draw calls.
// Shows off the engine's capabilities to render thousands of moving elements (flying cars)
// and glowing neon buildings with heavy bloom and PBR materials.

#include <cmath>
#include <cstdio>
#include <vector>
#include <random>
#include <chrono>
#include <glm/gtc/matrix_transform.hpp>
#include "mgfx/Engine.h"

using namespace mgfx;

struct Car {
    math::vec3 pos;
    math::vec3 velocity;
    int materialIndex;
};

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        .title = "mGFX — Procedural Cyberpunk City"
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine::Config cfg{};
    cfg.validateShaderContract = true;
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
#ifdef MGFX_DEMO_FONT_PATH
    cfg.text.fontPath = MGFX_DEMO_FONT_PATH;
    cfg.text.fontPixelHeight = 24.0f;
#endif
    // Enforce ultra quality for bloom and reflections
    cfg.quality = RenderQuality::ultra();
    
    Engine engine(ctx, swap, loop, cfg);

    vk::Mesh cube = vk::Mesh::makeCube(engine.context());
    
    // Create base materials
    pbr::Material mtlBuilding{};
    mtlBuilding.baseColorFactor = math::vec4(0.05f, 0.05f, 0.05f, 1.0f); // Dark concrete
    mtlBuilding.metallic = 0.2f;
    mtlBuilding.roughness = 0.8f;
    MaterialHandle hMtlBuilding = engine.materials()->createMaterial(mtlBuilding);

    // Create Neon materials
    std::vector<math::vec4> neonColors = {
        math::vec4(1.0f, 0.2f, 0.5f, 20.0f),  // Pink
        math::vec4(0.2f, 1.0f, 0.8f, 20.0f),  // Cyan
        math::vec4(0.9f, 0.8f, 0.1f, 20.0f),  // Yellow
        math::vec4(0.3f, 0.3f, 1.0f, 20.0f),  // Blue
        math::vec4(0.8f, 0.1f, 0.1f, 20.0f)   // Red
    };
    
    std::vector<MaterialHandle> hNeonMaterials;
    for (const auto& c : neonColors) {
        pbr::Material m{};
        m.baseColorFactor = math::vec4(c.x, c.y, c.z, 1.0f);
        m.metallic = 0.8f;
        m.roughness = 0.2f;
        m.emissiveFactor = math::vec3(c.x, c.y, c.z);
        m.emissiveStrength = c.w;
        hNeonMaterials.push_back(engine.materials()->createMaterial(m));
    }

    // Set dark night atmosphere
    pbr::Atmosphere atmo{};
    atmo.horizonTint = math::vec3(0.05f, 0.02f, 0.08f);
    atmo.zenithTint = math::vec3(0.01f, 0.01f, 0.02f);
    atmo.worldRadiance = 0.1f; // Dark world to let neon shine
    engine.setAtmosphere(atmo);

    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = math::vec3(0.5f, -1.0f, 0.5f);
    reg.slots[0].color = math::vec3(0.1f, 0.2f, 0.4f); // Moonlight
    reg.slots[0].radiance = 0.5f;
    engine.setLights(reg);

    // Procedural City Generation
    std::vector<vk::InstanceData> buildingInstances;
    std::vector<std::vector<vk::InstanceData>> neonInstances(neonColors.size());
    
    std::mt19937 rng(42);
    std::uniform_real_distribution<float> distHeight(2.0f, 20.0f);
    std::uniform_real_distribution<float> distWidth(0.5f, 2.0f);
    std::uniform_int_distribution<int> distNeon(0, neonColors.size() - 1);
    std::uniform_real_distribution<float> distChance(0.0f, 1.0f);

    const int gridSize = 30;
    const float spacing = 4.0f;
    for (int x = -gridSize; x < gridSize; ++x) {
        for (int z = -gridSize; z < gridSize; ++z) {
            // Leave gaps for "streets"
            if (std::abs(x) % 4 == 0 || std::abs(z) % 4 == 0) continue;
            
            float h = distHeight(rng);
            float w = distWidth(rng);
            float d = distWidth(rng);
            
            math::vec3 pos(x * spacing, h / 2.0f, z * spacing);
            math::mat4 M = glm::translate(math::mat4(1.0f), pos);
            M = glm::scale(M, math::vec3(w, h / 2.0f, d));
            
            vk::InstanceData inst{};
            inst.model = M;
            buildingInstances.push_back(inst);
            
            // Add neon strips to buildings randomly
            if (distChance(rng) > 0.5f) {
                int neonIdx = distNeon(rng);
                float neonHeight = distChance(rng) * h;
                math::vec3 neonPos(x * spacing, neonHeight, z * spacing);
                math::mat4 nM = glm::translate(math::mat4(1.0f), neonPos);
                // Make neon strip slightly wider than building
                nM = glm::scale(nM, math::vec3(w * 1.05f, 0.1f, d * 1.05f));
                
                vk::InstanceData nInst{};
                nInst.model = nM;
                neonInstances[neonIdx].push_back(nInst);
            }
        }
    }

    // Initialize Flying Cars
    const int numCars = 500;
    std::vector<Car> cars;
    std::uniform_real_distribution<float> distPos(-gridSize * spacing, gridSize * spacing);
    std::uniform_real_distribution<float> distVel(5.0f, 20.0f);
    
    for (int i = 0; i < numCars; ++i) {
        Car c;
        c.pos = math::vec3(distPos(rng), distHeight(rng) * 0.8f + 2.0f, distPos(rng));
        // Cars move along grid lines (X or Z axis)
        if (distChance(rng) > 0.5f) {
            c.velocity = math::vec3((distChance(rng) > 0.5f ? 1.0f : -1.0f) * distVel(rng), 0.0f, 0.0f);
            // Snap to X street
            c.pos.z = std::round(c.pos.z / (spacing * 4.0f)) * (spacing * 4.0f);
        } else {
            c.velocity = math::vec3(0.0f, 0.0f, (distChance(rng) > 0.5f ? 1.0f : -1.0f) * distVel(rng));
            // Snap to Z street
            c.pos.x = std::round(c.pos.x / (spacing * 4.0f)) * (spacing * 4.0f);
        }
        c.materialIndex = distNeon(rng);
        cars.push_back(c);
    }

    auto startTime = std::chrono::high_resolution_clock::now();
    double prevTime = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        auto now = std::chrono::high_resolution_clock::now();
        double currentTime = std::chrono::duration<double>(now - startTime).count();
        double dt = prevTime == 0.0 ? 0.016 : currentTime - prevTime;
        prevTime = currentTime;

        // Update cars
        std::vector<std::vector<vk::InstanceData>> carInstances(neonColors.size());
        for (auto& car : cars) {
            car.pos += car.velocity * static_cast<float>(dt);
            
            // Wrap around world
            float bound = gridSize * spacing;
            if (car.pos.x > bound) car.pos.x = -bound;
            if (car.pos.x < -bound) car.pos.x = bound;
            if (car.pos.z > bound) car.pos.z = -bound;
            if (car.pos.z < -bound) car.pos.z = bound;
            
            math::mat4 M = glm::translate(math::mat4(1.0f), car.pos);
            // Rotate car to face movement direction
            if (std::abs(car.velocity.x) > 0.0f) {
                M = glm::scale(M, math::vec3(0.6f, 0.1f, 0.2f));
            } else {
                M = glm::scale(M, math::vec3(0.2f, 0.1f, 0.6f));
            }
            
            vk::InstanceData inst{};
            inst.model = M;
            carInstances[car.materialIndex].push_back(inst);
        }

        // Orbit camera around the city
        float camX = std::sin(currentTime * 0.1f) * 80.0f;
        float camZ = std::cos(currentTime * 0.1f) * 80.0f;

        Camera cam{
            .eye = math::vec3(camX, 40.0f, camZ),
            .target = math::vec3(0.0f, 10.0f, 0.0f),
            .fovYRad = math::radians(60.0f),
        };

        engine.runFrame(cam, [&](Drawable& draw) {
            // Draw all buildings in one instanced call
            draw.drawInstanced(cube, hMtlBuilding, buildingInstances);
            
            // Draw static neon strips
            for (size_t i = 0; i < neonInstances.size(); ++i) {
                if (!neonInstances[i].empty()) {
                    draw.drawInstanced(cube, hNeonMaterials[i], neonInstances[i]);
                }
            }
            
            // Draw dynamic flying cars
            for (size_t i = 0; i < carInstances.size(); ++i) {
                if (!carInstances[i].empty()) {
                    draw.drawInstanced(cube, hNeonMaterials[i], carInstances[i]);
                }
            }

            draw.drawText("Procedural Cyberpunk City\nThousands of Instanced Buildings\nDynamic Flying Cars", math::vec2(20.0f, 20.0f), 24.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx procedural_city demo] fatal: %s\n", e.what());
    return 1;
}
