// Exercise the public CPU admission boundary with malformed scenes. No native
// Mesh construction, GPU resources, asset decoding or prebuilt mGFX archives.
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "mgfx/MeshDataLimits.h"
#include "mgfx/core/Log.h"
#include "mgfx/scene/AssetValidation.h"
#include "mgfx/scene/Scene.h"
#include "render/Room01sLeanFloor.h"

namespace {
using namespace mgfx::scene;

void require(bool good, const char* message) {
    if (!good) throw std::runtime_error(message);
}

Scene triangleScene(std::size_t vertexCount = 3) {
    Scene scene;
    MeshData mesh;
    mesh.vertices.resize(vertexCount);
    for (std::size_t i = 0; i < vertexCount; ++i) {
        auto& v = mesh.vertices[i];
        v.position = {static_cast<float>(i), static_cast<float>(i % 2), 0};
        v.normal = {0, 0, 1};
        v.uv = {0, 0};
        v.color = {1, 1, 1, 1};
        v.tangent = {1, 0, 0, 1};
        v.joints = {0, 0, 0, 0};
        v.weights = {1, 0, 0, 0};
    }
    mesh.indices = {0, 1, 2};
    scene.meshes.push_back(std::move(mesh));
    return scene;
}

bool hasErrorAt(const ValidationReport& report, std::string_view where) {
    return std::any_of(report.issues.begin(), report.issues.end(), [&](const auto& issue) {
        return issue.severity == IssueSeverity::Error && issue.where == where;
    });
}

bool hasWarningAt(const ValidationReport& report, std::string_view where) {
    return std::any_of(report.issues.begin(), report.issues.end(), [&](const auto& issue) {
        return issue.severity == IssueSeverity::Warning && issue.where == where;
    });
}

void texturedUvAdmission() {
    using Role = TextureSource::Role;
    struct Slot { TextureIndex MaterialDef::*member; Role role; bool srgb; };
    constexpr Slot slots[] = {
        {&MaterialDef::baseColor, Role::Color, true},
        {&MaterialDef::metallicRoughness, Role::ScalarData, false},
        {&MaterialDef::normal, Role::Normal, false},
        {&MaterialDef::occlusion, Role::ScalarData, false},
        {&MaterialDef::emissive, Role::Color, true},
        {&MaterialDef::transmissionTex, Role::ScalarData, false},
        {&MaterialDef::specularTex, Role::ScalarData, false},
        {&MaterialDef::specularColorTex, Role::Color, true},
        {&MaterialDef::thicknessTex, Role::ScalarData, false},
        {&MaterialDef::iridescenceTex, Role::ScalarData, false},
        {&MaterialDef::iridescenceThicknessTex, Role::ScalarData, false},
        {&MaterialDef::sheenColorTex, Role::Color, true},
        {&MaterialDef::sheenRoughnessTex, Role::ScalarData, false},
        {&MaterialDef::clearcoatTex, Role::ScalarData, false},
        {&MaterialDef::clearcoatRoughnessTex, Role::ScalarData, false},
        {&MaterialDef::clearcoatNormalTex, Role::Normal, false},
        {&MaterialDef::anisotropyTex, Role::Anisotropy, false},
    };
    constexpr std::array badValues{
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity()};
    const auto texturedScene = [](const Slot& slot, std::size_t vertices = 3) {
        auto scene = triangleScene(vertices);
        TextureSource texture;
        texture.uri = "fixture.png";
        texture.role = slot.role;
        texture.sRGB = slot.srgb;
        scene.textures.push_back(texture);
        scene.materials.emplace_back();
        scene.materials[0].*(slot.member) = 0;
        SceneObject object;
        object.mesh = 0;
        object.material = 0;
        scene.objects.push_back(object);
        return scene;
    };
    constexpr auto uvLocation = "meshes[0].vertices[0].uv";
    for (const auto& slot : slots) {
        auto scene = texturedScene(slot);
        require(!validateScene(scene).hasErrors(), "finite textured UV must pass");
        for (int component = 0; component < 2; ++component) {
            for (float bad : badValues) {
                scene = texturedScene(slot);
                scene.meshes[0].vertices[0].uv[component] = bad;
                const auto report = validateScene(scene);
                require(report.errorCount() == 1 && hasErrorAt(report, uvLocation),
                        "non-finite UV used by a textured material must reject at UV");
            }
        }
    }

    auto scene = texturedScene(slots[0]);
    scene.meshes[0].vertices[0].uv.x = badValues[0];
    scene.materials.emplace_back();
    SceneObject plain;
    plain.mesh = 0;
    plain.material = 1;
    scene.objects.push_back(plain);
    for (int order = 0; order < 2; ++order) {
        require(hasErrorAt(validateScene(scene), uvLocation),
                "any textured consumer must reject shared mesh UV in either order");
        std::swap(scene.objects[0], scene.objects[1]);
    }
    scene.objects.clear();
    auto report = validateScene(scene);
    require(!report.hasErrors() && hasWarningAt(report, uvLocation),
            "unused mesh UV must remain warning-only");
    scene.objects.push_back(plain);
    report = validateScene(scene);
    require(!report.hasErrors() && hasWarningAt(report, uvLocation),
            "untextured consumer UV must remain warning-only");

    scene.objects[0].material = 99;
    report = validateScene(scene);
    require(hasErrorAt(report, "objects[0].material") && hasWarningAt(report, uvLocation),
            "invalid material reference must retain its own error and not imply texture use");
    scene.objects[0].mesh = 99;
    scene.objects[0].material = 0;
    report = validateScene(scene);
    require(hasErrorAt(report, "objects[0].mesh") && hasWarningAt(report, uvLocation),
            "invalid mesh reference must not mark a different mesh as textured");

    scene = texturedScene(slots[0], 8);
    for (std::size_t i = 0; i < 4; ++i)
        scene.meshes[0].vertices[i].tangent.x = badValues[0];
    scene.meshes[0].vertices[7].uv.y = badValues[1];
    report = validateScene(scene);
    require(report.warningCount() == 4 && report.errorCount() == 1 &&
                hasErrorAt(report, "meshes[0].vertices[7].uv"),
            "saturated attribute warnings must not hide a later textured UV error");
}

Scene guideScene() {
    auto scene = triangleScene();
    for (auto& vertex : scene.meshes[0].vertices)
        vertex.color = {2.0f, 3.0f, 0.25f, 1.0f};
    MaterialDef material;
    material.unlit = true;
    material.analyticUnlitGuides = true;
    scene.materials.push_back(material);
    SceneObject object;
    object.mesh = 0;
    object.material = 0;
    scene.objects.push_back(object);
    return scene;
}

void room01s3FloorAdmission() {
    // Exercise the real producer at the same CPU scene boundary used before
    // adoption, not a separately constructed approximation of its material.
    for (bool guides : {false, true}) {
        for (const auto& params : {mdojo::HexFloorParams{},
                                   mdojo::HexFloorParams{.areaHalfX = 1.0f,
                                                          .areaHalfZ = 1.5f}}) {
            auto scene = mdojo::buildRoom01s3AnalyticFloorScene(params, guides);
            require(scene.objects.size() == 1 && scene.meshes.size() == 1 &&
                        scene.materials.size() == 1,
                    "Room01s3 floor must produce one object, mesh and material");
            const auto& object = scene.objects[0];
            require(object.mesh == 0 && object.material == 0,
                    "Room01s3 floor object must reference its generated mesh and material");
            const auto& material = scene.materials[0];
            require(material.unlit && material.analyticUnlitGuides &&
                        material.alphaMode == AlphaMode::Opaque,
                    "Room01s3 floor must request the opaque unlit guide material");
            auto& vertices = scene.meshes[0].vertices;
            require(vertices.size() == 4 && scene.meshes[0].indices.size() == 6,
                    "Room01s3 floor must remain one indexed quad");
            const auto block = vertices.front().color;
            require(std::isfinite(block.x) && std::isfinite(block.y) &&
                        std::isfinite(block.z) && std::isfinite(block.w) &&
                        block.x > 0.0f && block.y > 0.0f &&
                        block.w == (guides ? 1.0f : 0.0f) &&
                        (!guides || (block.z > 0.0f && block.z < block.x && block.z < block.y)),
                    "Room01s3 floor guide parameters must be finite and valid");
            for (const auto& vertex : vertices) {
                require(vertex.color.x == block.x && vertex.color.y == block.y &&
                            vertex.color.z == block.z && vertex.color.w == block.w,
                        "Room01s3 floor vertices must share one flat parameter block");
            }
            require(!validateScene(scene).hasErrors(),
                    "generated Room01s3 floor must pass scene validation");

            vertices.back().color.w = guides ? 0.0f : 1.0f;
            require(hasErrorAt(validateScene(scene), "objects[0].mesh"),
                    "a mismatched generated floor parameter block must be rejected");
        }
    }
}

void analyticGuideAdmission() {
    auto scene = guideScene();
    require(!validateScene(scene).hasErrors(), "valid enabled guide rejected");
    for (auto& vertex : scene.meshes[0].vertices) vertex.color = {2, 3, 0, 0};
    require(!validateScene(scene).hasErrors(), "valid disabled guide rejected");

    // Every vertex supplies the same flat shader block. Test both the first
    // parameter block and a later provoking vertex independently.
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    constexpr float inf = std::numeric_limits<float>::infinity();
    const std::array badBlocks{
        mgfx::math::vec4{nan, 3, .25f, 1}, mgfx::math::vec4{2, inf, .25f, 1},
        mgfx::math::vec4{0, 3, .25f, 1}, mgfx::math::vec4{2, -1, .25f, 1},
        mgfx::math::vec4{2, 3, -1, 0}, mgfx::math::vec4{2, 3, .25f, .5f},
        mgfx::math::vec4{2, 3, 0, 1}, mgfx::math::vec4{2, 3, 2, 1},
        mgfx::math::vec4{2, 3, 3, 1}};
    for (const auto& block : badBlocks) {
        scene = guideScene();
        for (auto& vertex : scene.meshes[0].vertices) vertex.color = block;
        require(hasErrorAt(validateScene(scene), "objects[0].mesh"),
                "invalid guide parameter block must reject at object admission");
    }
    scene = guideScene();
    scene.meshes[0].vertices.back().color.z = .5f;
    require(hasErrorAt(validateScene(scene), "objects[0].mesh"),
            "mismatched guide vertex parameters must reject");
    scene = guideScene();
    scene.objects[0].hasSkinning = true;
    require(hasErrorAt(validateScene(scene), "objects[0].hasSkinning"),
            "skinned guide surface must reject");

    // Finite colors retain their generic interpretation when not tagged.
    scene = guideScene();
    scene.materials[0].analyticUnlitGuides = false;
    scene.materials[0].unlit = false;
    scene.meshes[0].vertices.back().color = {0, -1, 3, .5f};
    require(!validateScene(scene).hasErrors(), "untagged material gained guide restrictions");
}

void analyticGuideMaterialAdmission() {
    const auto rejects = [](const Scene& scene) {
        return hasErrorAt(validateScene(scene), "materials[0]");
    };
    auto scene = guideScene();
    scene.materials[0].unlit = false;
    require(rejects(scene), "lit guide material must reject");
    for (auto alpha : {AlphaMode::Mask, AlphaMode::Blend}) {
        scene = guideScene();
        scene.materials[0].alphaMode = alpha;
        require(rejects(scene), "non-opaque guide material must reject");
    }
    scene = guideScene();
    scene.materials[0].emissiveStrength = .5f;
    require(rejects(scene), "non-unit guide strength must reject");
    for (float bad : {std::numeric_limits<float>::quiet_NaN(),
                      std::numeric_limits<float>::infinity(),
                      -std::numeric_limits<float>::infinity()}) {
        scene = guideScene();
        scene.materials[0].baseColorFactor.x = bad;
        require(rejects(scene), "non-finite guide base color must reject");
        scene = guideScene();
        scene.materials[0].emissiveFactor.y = bad;
        require(rejects(scene), "non-finite guide emission must reject");
    }
    for (auto slot : {&MaterialDef::baseColor, &MaterialDef::clearcoatNormalTex}) {
        scene = guideScene();
        TextureSource texture;
        texture.uri = "fixture.png";
        scene.textures.push_back(texture);
        scene.materials[0].*slot = 0;
        require(rejects(scene), "textured guide material must reject");
    }
}

void sceneMaterialFiniteAdmission() {
    constexpr std::array badValues{
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity()};
    struct ScalarField { const char* name; float MaterialDef::*member; };
    constexpr ScalarField scalars[] = {
        {"metallicFactor", &MaterialDef::metallicFactor},
        {"roughnessFactor", &MaterialDef::roughnessFactor},
        {"emissiveStrength", &MaterialDef::emissiveStrength},
        {"normalScale", &MaterialDef::normalScale},
        {"occlusionStrength", &MaterialDef::occlusionStrength},
        {"ior", &MaterialDef::ior},
        {"clearcoat", &MaterialDef::clearcoat},
        {"clearcoatRoughness", &MaterialDef::clearcoatRoughness},
        {"iridescenceFactor", &MaterialDef::iridescenceFactor},
        {"iridescenceIor", &MaterialDef::iridescenceIor},
        {"iridescenceThicknessMin", &MaterialDef::iridescenceThicknessMin},
        {"iridescenceThicknessMax", &MaterialDef::iridescenceThicknessMax},
        {"specularWeight", &MaterialDef::specularWeight},
        {"sheenRoughnessFactor", &MaterialDef::sheenRoughnessFactor},
        {"anisotropyStrength", &MaterialDef::anisotropyStrength},
        {"anisotropyRotation", &MaterialDef::anisotropyRotation},
    };
    struct ColorField { const char* name; mgfx::math::vec3 MaterialDef::*member; };
    constexpr ColorField colors[] = {
        {"emissiveFactor", &MaterialDef::emissiveFactor},
        {"specularColorFactor", &MaterialDef::specularColorFactor},
        {"sheenColorFactor", &MaterialDef::sheenColorFactor},
    };
    const auto sceneWithMaterial = [] {
        auto scene = triangleScene();
        scene.materials.emplace_back();
        return scene;
    };
    const auto expectFieldError = [](const Scene& scene, const char* name) {
        const auto report = validateScene(scene);
        const std::string where = std::string("materials[0].") + name;
        if (!report.hasErrors() || !hasErrorAt(report, where))
            throw std::runtime_error("missing material rejection at " + where);
    };

    require(!validateScene(sceneWithMaterial()).hasErrors(), "default material must pass");
    for (const auto& field : scalars) {
        for (float bad : badValues) {
            auto scene = sceneWithMaterial();
            scene.materials[0].*(field.member) = bad;
            expectFieldError(scene, field.name);
        }
    }
    for (const auto& field : colors) {
        for (int component = 0; component < 3; ++component) {
            for (float bad : badValues) {
                auto scene = sceneWithMaterial();
                (scene.materials[0].*(field.member))[component] = bad;
                expectFieldError(scene, field.name);
            }
        }
    }
    for (int component = 0; component < 4; ++component) {
        for (float bad : badValues) {
            auto scene = sceneWithMaterial();
            scene.materials[0].baseColorFactor[component] = bad;
            expectFieldError(scene, "baseColorFactor");
        }
    }
    for (float bad : badValues) {
        auto scene = sceneWithMaterial();
        scene.materials[0].alphaCutoff = bad;
        for (auto mode : {AlphaMode::Opaque, AlphaMode::Blend}) {
            scene.materials[0].alphaMode = mode;
            require(!validateScene(scene).hasErrors(), "unused alpha cutoff must remain admissible");
        }
        scene.materials[0].alphaMode = AlphaMode::Mask;
        expectFieldError(scene, "alphaCutoff");
    }
    constexpr ScalarField volumeScalars[] = {
        {"transmission", &MaterialDef::transmission},
        {"thickness", &MaterialDef::thickness},
        {"attenuationDistance", &MaterialDef::attenuationDistance},
    };
    for (const auto& field : volumeScalars) {
        for (float bad : badValues) {
            auto scene = sceneWithMaterial();
            scene.materials[0].*(field.member) = bad;
            expectFieldError(scene, field.name);
        }
    }
    for (int component = 0; component < 3; ++component) {
        for (float bad : badValues) {
            auto scene = sceneWithMaterial();
            scene.materials[0].attenuationColor[component] = bad;
            expectFieldError(scene, "attenuationColor");
        }
    }

    auto scene = sceneWithMaterial();
    auto& material = scene.materials[0];
    material.baseColorFactor = {-2.0f, 0.5f, 8.0f, 1.0f};
    material.emissiveFactor = {4.0f, -1.0f, 2.0f};
    material.roughnessFactor = -0.5f;
    material.attenuationDistance = 1e20f; // Existing finite infinity proxy.
    require(!validateScene(scene).hasErrors(), "finite HDR, negative factors and volume sentinel must pass");
    material.transmission = 1.01f;
    expectFieldError(scene, "transmission");
    material.transmission = 0.0f;
    material.thickness = -1.0f;
    expectFieldError(scene, "thickness");
    material.thickness = 0.0f;
    material.attenuationDistance = 0.0f;
    expectFieldError(scene, "attenuationDistance");
    material.attenuationDistance = 1e20f;
    material.attenuationColor.x = 0.0f;
    expectFieldError(scene, "attenuationColor");
}

Scene instanceVisualScene() {
    auto scene = triangleScene();
    SceneObject object;
    object.mesh = 0;
    object.instanceTransforms.assign(2, mgfx::math::mat4(1.0f));
    scene.objects.push_back(std::move(object));
    return scene;
}

void instanceTintAdmission() {
    constexpr std::array badValues{
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity()};
    auto scene = instanceVisualScene();
    require(!validateScene(scene).hasErrors(), "empty instance tints must pass");

    for (int component = 0; component < 4; ++component) {
        for (float bad : badValues) {
            scene = instanceVisualScene();
            scene.objects[0].baseColorTint[component] = bad;
            require(hasErrorAt(validateScene(scene), "objects[0].baseColorTint"),
                    "non-finite object tint must reject at its field");

            scene = instanceVisualScene();
            scene.objects[0].instanceTints.assign(2, mgfx::math::vec4(1.0f));
            scene.objects[0].instanceTints[1][component] = bad;
            require(hasErrorAt(validateScene(scene), "objects[0].instanceTints[1]"),
                    "non-finite instance tint must reject at its index");
        }
        scene = instanceVisualScene();
        scene.objects[0].baseColorTint[component] = std::numeric_limits<float>::max();
        scene.objects[0].instanceTints.assign(2, mgfx::math::vec4(1.0f));
        scene.objects[0].instanceTints[1][component] = 2.0f;
        require(hasErrorAt(validateScene(scene), "objects[0].instanceTints[1]"),
                "finite tint operands with an overflowing product must reject");
    }

    scene = instanceVisualScene();
    scene.objects[0].baseColorTint = {-2.0f, 0.5f, 8.0f, 0.25f};
    scene.objects[0].instanceTints = {{2.0f, -1.0f, 4.0f, 0.5f},
                                      {0.0f, 1.0f, 0.25f, 1.0f}};
    require(!validateScene(scene).hasErrors(),
            "finite negative, HDR and alpha tint values must remain admissible");
}

void instancePbrAdmission() {
    constexpr std::array badValues{
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity()};
    auto scene = instanceVisualScene();
    require(!validateScene(scene).hasErrors(), "empty PBR overrides must pass");
    for (int component : {0, 1, 3}) {
        for (float bad : badValues) {
            scene = instanceVisualScene();
            scene.objects[0].instancePbrOverrides.assign(2, mgfx::math::vec4(-1.0f));
            scene.objects[0].instancePbrOverrides[1][component] = bad;
            require(hasErrorAt(validateScene(scene), "objects[0].instancePbrOverrides[1]"),
                    "non-finite visual PBR override must reject at its index");
        }
    }

    // The reserved lane carries a bit-cast palette offset, even when its
    // float interpretation is NaN. Validation must neither reject nor alter it.
    for (std::uint32_t bits : {0u, 0x7f800000u, 0x7fc12345u, 0xffffffffu}) {
        scene = instanceVisualScene();
        scene.objects[0].instancePbrOverrides = {
            {-1.0f, -1.0f, std::bit_cast<float>(bits), 16.0f},
            {0.5f, 0.25f, 0.0f, -1.0f}};
        require(!validateScene(scene).hasErrors(),
                "finite PBR values or reserved payload must remain admissible");
        require(std::bit_cast<std::uint32_t>(scene.objects[0].instancePbrOverrides[0].z) == bits,
                "validation changed the reserved payload bits");
    }
}

void validAndEmptyMeshes() {
    auto scene = triangleScene();
    const auto valid = validateScene(scene);
    require(!valid.hasErrors() && valid.warningCount() == 0,
            "valid triangle must remain clean");
    scene.meshes[0].indices.clear();
    require(validateScene(scene).hasErrors(), "empty indices must reject");
    scene = triangleScene();
    scene.meshes[0].vertices.clear();
    require(validateScene(scene).hasErrors(), "empty vertices must reject");
    scene = triangleScene();
    scene.meshes[0].indices.push_back(0);
    require(validateScene(scene).hasErrors(), "partial triangle must reject");
}

void lateInvalidIndex() {
    auto scene = triangleScene();
    auto& indices = scene.meshes[0].indices;
    indices.clear();
    for (int i = 0; i < 4; ++i) indices.insert(indices.end(), {0, 0, 1});
    indices.insert(indices.end(), {0, 1, 2});
    const auto warningsOnly = validateScene(scene);
    require(!warningsOnly.hasErrors() && warningsOnly.warningCount() == 4,
            "degenerate-triangle warning volume must not become fatal");

    // The former warning-budget early exit never reached this final triangle.
    indices.insert(indices.end(), {0, 1, 3});
    const auto saved = indices;
    const auto* storage = indices.data();
    const auto report = validateScene(scene);
    require(report.errorCount() == 1 && report.warningCount() == 4 &&
                hasErrorAt(report, "meshes[0].indices[15]"),
            "triangle warnings concealed a late out-of-range index");
    require(indices == saved && indices.data() == storage,
            "validation repaired or replaced rejected index storage");
}

void lateFatalAttributes() {
    constexpr std::array badValues{
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity()};
    constexpr std::array names{"position", "normal", "weights"};
    for (std::size_t field = 0; field < names.size(); ++field) {
        for (float bad : badValues) {
            auto scene = triangleScene(8);
            auto& vertices = scene.meshes[0].vertices;
            for (std::size_t i = 0; i < 4; ++i) vertices[i].uv.x = bad;
            const auto warningsOnly = validateScene(scene);
            require(!warningsOnly.hasErrors() && warningsOnly.warningCount() == 4,
                    "attribute warning volume must not become fatal");
            switch (field) {
                case 0: vertices.back().position.x = bad; break;
                case 1: vertices.back().normal.y = bad; break;
                case 2: vertices.back().weights.z = bad; break;
            }

            // Byte snapshots preserve NaN payloads; ordinary float equality
            // would report a difference even when validation left NaN intact.
            std::vector<std::byte> saved(vertices.size() * sizeof(Vertex));
            std::memcpy(saved.data(), vertices.data(), saved.size());
            const auto* storage = vertices.data();
            const auto report = validateScene(scene);
            const std::string where = std::string("meshes[0].vertices[7].") + names[field];
            require(report.errorCount() == 1 && report.warningCount() == 4 &&
                        hasErrorAt(report, where),
                    "attribute warnings concealed late non-finite position/normal/weights");
            require(vertices.data() == storage &&
                        vertices.size() * sizeof(Vertex) == saved.size() &&
                        std::memcmp(saved.data(), vertices.data(), saved.size()) == 0,
                    "validation repaired or replaced rejected vertex storage");
        }
    }
}

void nonFiniteVertexColors() {
    constexpr std::array badValues{
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity()};
    for (int component = 0; component < 4; ++component) {
        for (float bad : badValues) {
            auto scene = triangleScene(8);
            auto& vertices = scene.meshes[0].vertices;
            vertices.back().color = {-0.25f, 0.5f, 1.25f, 0.75f};
            for (std::size_t i = 0; i < 4; ++i)
                vertices[i].uv.x = std::numeric_limits<float>::quiet_NaN();
            const auto control = validateScene(scene);
            require(!control.hasErrors() && control.warningCount() == 4,
                    "finite color and saturated warnings must remain admissible");

            vertices.back().color[component] = bad;
            std::vector<std::byte> saved(vertices.size() * sizeof(Vertex));
            std::memcpy(saved.data(), vertices.data(), saved.size());
            const auto* storage = vertices.data();
            const auto report = validateScene(scene);
            require(report.errorCount() == 1 && report.warningCount() == 4 &&
                        hasErrorAt(report, "meshes[0].vertices[7].color"),
                    "non-finite color must remain fatal after warning saturation");
            require(vertices.data() == storage &&
                        vertices.size() * sizeof(Vertex) == saved.size() &&
                        std::memcmp(saved.data(), vertices.data(), saved.size()) == 0,
                    "color validation must not mutate or replace vertex storage");
        }
    }
}

void chunkRangesAndDiagnosticBounds() {
    auto scene = triangleScene();
    auto& chunks = scene.meshes[0].chunks;
    chunks = {{0, 3, {}}, {3, 0, {}}};
    require(!validateScene(scene).hasErrors(), "full/empty-at-end chunks must pass");
    chunks.push_back({3, 1, {}});
    require(hasErrorAt(validateScene(scene), "meshes[0].chunks[2]"),
            "chunk past the index buffer must reject");
    chunks = {{std::numeric_limits<std::uint32_t>::max(), 2, {}}};
    require(hasErrorAt(validateScene(scene), "meshes[0].chunks[0]"),
            "overflow-shaped chunk must reject");

    scene = triangleScene(64);
    auto& mesh = scene.meshes[0];
    mesh.indices.clear();
    for (int i = 0; i < 64; ++i) mesh.indices.insert(mesh.indices.end(), {0, 0, 1});
    for (int i = 0; i < 64; ++i) mesh.indices.insert(mesh.indices.end(), {0, 1, 64});
    for (auto& vertex : mesh.vertices) {
        vertex.uv.x = std::numeric_limits<float>::quiet_NaN();
        vertex.position.x = std::numeric_limits<float>::infinity();
    }
    mesh.chunks.assign(64, MeshChunk{0, 385, {}});
    const auto report = validateScene(scene);
    // Four diagnostics per category/severity; malformed volume cannot grow
    // reports without bound or let warnings displace the fatal categories.
    require(report.errorCount() == 12 && report.warningCount() == 8 &&
                report.issues.size() == 20 &&
                hasErrorAt(report, "meshes[0].vertices[0].position") &&
                hasErrorAt(report, "meshes[0].indices[192]") &&
                hasErrorAt(report, "meshes[0].chunks[0]"),
            "diagnostic budgets must bound output without hiding fatal categories");
}

void scalarBoundaries() {
    using mgfx::meshElementCountFits;
    using mgfx::meshIndexRangeFits;
    constexpr auto hostMax = std::numeric_limits<std::size_t>::max();
    constexpr std::size_t drawMax = std::numeric_limits<std::uint32_t>::max();
    require(!meshElementCountFits(0, sizeof(Vertex)) && !meshElementCountFits(3, 0),
            "zero count/stride must reject");
    require(meshElementCountFits(3, sizeof(Vertex)) && meshElementCountFits(drawMax, 1),
            "valid mesh and draw-count boundary must pass");
    if constexpr (hostMax > drawMax) {
        require(!meshElementCountFits(drawMax + 1, 1),
                "host-sized count above uint32 must reject before narrowing");
    }
    require(meshElementCountFits(1, hostMax) && meshElementCountFits(2, hostMax / 2) &&
                !meshElementCountFits(2, hostMax / 2 + 1),
            "host byte-product boundary must reject overflow without allocation");
    require(meshIndexRangeFits(3, 0, 3) && meshIndexRangeFits(3, 3, 0) &&
                meshIndexRangeFits(0, 0, 0) && !meshIndexRangeFits(3, 4, 0) &&
                !meshIndexRangeFits(3, 3, 1),
            "ordinary and empty chunk boundaries are incorrect");
    require(meshIndexRangeFits(hostMax, hostMax, 0) &&
                meshIndexRangeFits(hostMax, hostMax - 1, 1) &&
                !meshIndexRangeFits(hostMax, hostMax - 1, 2),
            "overflow-shaped chunk range must reject without wrapping");
}
} // namespace

int main() {
    mgfx::log::setSink([](auto, auto, auto) {}); // Rejections are asserted below.
    try {
        validAndEmptyMeshes();
        lateInvalidIndex();
        lateFatalAttributes();
        nonFiniteVertexColors();
        texturedUvAdmission();
        room01s3FloorAdmission();
        analyticGuideAdmission();
        analyticGuideMaterialAdmission();
        sceneMaterialFiniteAdmission();
        instanceTintAdmission();
        instancePbrAdmission();
        chunkRangesAndDiagnosticBounds();
        scalarBoundaries();
        std::puts("mesh_admission_contract: PASS (13 behavioral groups)");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "mesh_admission_contract: FAIL: %s\n", error.what());
        return 1;
    }
}
