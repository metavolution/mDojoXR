#include <array>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <tuple>

#include "assets/style/ImplicitSurfaceStyle.h"
#include "mgfx/scene/TexturePayload.h"

namespace {
using namespace mgfx::scene;
using namespace mdojo::style;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// Compare values, never padding: every authored texture binding and every
// response-independent material factor must survive implicit styling.
auto dependencies(const MaterialDef& m) {
    return std::tie(m.sourceFormat, m.baseColorFactor, m.emissiveFactor,
        m.emissiveStrength, m.normalScale, m.occlusionStrength, m.baseColor,
        m.metallicRoughness, m.normal, m.occlusion, m.emissive, m.transmissionTex,
        m.specularTex, m.specularColorTex, m.thicknessTex, m.iridescenceTex,
        m.iridescenceThicknessTex, m.sheenColorTex, m.sheenRoughnessTex,
        m.clearcoatTex, m.clearcoatRoughnessTex, m.clearcoatNormalTex,
        m.anisotropyTex, m.alphaMode, m.alphaCutoff, m.doubleSided, m.unlit,
        m.anisotropyStrength, m.anisotropyRotation, m.transmission, m.thickness,
        m.attenuationDistance, m.attenuationColor);
}

auto response(const MaterialDef& m) {
    return std::tie(m.metallicFactor, m.roughnessFactor, m.specularWeight,
        m.specularColorFactor, m.ior, m.clearcoat, m.clearcoatRoughness,
        m.sheenColorFactor, m.sheenRoughnessFactor, m.iridescenceFactor,
        m.iridescenceIor, m.iridescenceThicknessMin, m.iridescenceThicknessMax);
}

void requireAuthoredSceneEqual(const Scene& a, const Scene& b) {
    require(a.materials.size() == b.materials.size() &&
            a.objects.size() == b.objects.size() && a.textures.size() == b.textures.size() &&
            a.meshes.size() == b.meshes.size() && a.metadata == b.metadata,
            "source scene cardinality/provenance changed");
    for (std::size_t i = 0; i < a.materials.size(); ++i) {
        require(a.materials[i].name == b.materials[i].name &&
                dependencies(a.materials[i]) == dependencies(b.materials[i]) &&
                response(a.materials[i]) == response(b.materials[i]), "source material changed");
    }
    for (std::size_t i = 0; i < a.textures.size(); ++i) {
        const auto facts = [](const TextureSource& t) {
            return std::tie(t.uri, t.mimeType, t.preparedPayload, t.verifiedContentSha256,
                            t.sRGB, t.role, t.wrapU, t.wrapV, t.mag, t.min);
        };
        require(facts(a.textures[i]) == facts(b.textures[i]), "texture identity or sampler changed");
    }
    for (std::size_t i = 0; i < a.objects.size(); ++i) {
        const auto facts = [](const SceneObject& o) {
            return std::tie(o.name, o.transform, o.mesh, o.material, o.metadata,
                o.sourceNodeIndex, o.sourceMeshIndex, o.sourcePrimitiveIndex,
                o.sourceMaterialIndex, o.instanceTransforms, o.hasSkinning,
                o.jointOffset, o.numJoints, o.skinIndex);
        };
        require(facts(a.objects[i]) == facts(b.objects[i]), "source object changed");
    }
    for (std::size_t i = 0; i < a.meshes.size(); ++i) {
        const auto& x = a.meshes[i];
        const auto& y = b.meshes[i];
        require(x.name == y.name && x.indices == y.indices && x.chunks.size() == y.chunks.size() &&
                x.vertices.size() == y.vertices.size() &&
                std::tie(x.sourceHasNormals, x.sourceHasUv0, x.sourceHasTangents,
                         x.sourceHasColors, x.sourceTangentsRepaired,
                         x.preparedHasUv0, x.preparedHasMikkTangents) ==
                std::tie(y.sourceHasNormals, y.sourceHasUv0, y.sourceHasTangents,
                         y.sourceHasColors, y.sourceTangentsRepaired,
                         y.preparedHasUv0, y.preparedHasMikkTangents), "geometry/provenance changed");
        for (std::size_t j = 0; j < x.vertices.size(); ++j) {
            const auto facts = [](const Vertex& v) {
                return std::tie(v.position, v.normal, v.uv, v.color, v.tangent, v.joints, v.weights);
            };
            require(facts(x.vertices[j]) == facts(y.vertices[j]), "authored vertex attributes changed");
        }
    }
}

Scene sourceScene() {
    Scene scene;
    MaterialDef material;
    material.name = "authored";
    material.sourceFormat = "GLTF";
    material.baseColorFactor = {0.2f, 0.4f, 0.6f, 1.0f};
    material.metallicFactor = 0.8f;
    material.roughnessFactor = 0.46f;
    material.emissiveFactor = {0.3f, 0.1f, 0.2f};
    material.emissiveStrength = 2.3f;
    material.normalScale = 0.7f;
    material.occlusionStrength = 0.6f;
    material.alphaCutoff = 0.31f;
    material.doubleSided = true;
    material.anisotropyStrength = 0.23f;
    material.anisotropyRotation = 0.71f;
    material.ior = 1.72f;
    material.thickness = 0.28f;
    material.attenuationDistance = 2.1f;
    material.attenuationColor = {0.8f, 0.9f, 0.7f};
    constexpr std::array slots{&MaterialDef::baseColor, &MaterialDef::metallicRoughness,
        &MaterialDef::normal, &MaterialDef::occlusion, &MaterialDef::emissive,
        &MaterialDef::transmissionTex, &MaterialDef::specularTex, &MaterialDef::specularColorTex,
        &MaterialDef::thicknessTex, &MaterialDef::iridescenceTex,
        &MaterialDef::iridescenceThicknessTex, &MaterialDef::sheenColorTex,
        &MaterialDef::sheenRoughnessTex, &MaterialDef::clearcoatTex,
        &MaterialDef::clearcoatRoughnessTex, &MaterialDef::clearcoatNormalTex,
        &MaterialDef::anisotropyTex};
    for (std::size_t i = 0; i < slots.size(); ++i) {
        TextureSource texture;
        texture.uri = "authored:" + std::to_string(i);
        texture.sRGB = false;
        texture.role = TextureSource::Role::ScalarData;
        texture.wrapU = TextureSource::Wrap::MirrorRepeat;
        texture.wrapV = TextureSource::Wrap::ClampToEdge;
        texture.mag = TextureSource::Filter::Nearest;
        texture.preparedPayload = std::make_shared<TexturePayload>(TexturePayload::fromPreparedMipData(
            TexturePayloadFormat::Rgba8Unorm, texture.role, 1, 1,
            std::vector<std::uint8_t>{static_cast<std::uint8_t>(i), 64, 128, 255},
            {{0, 1, 1, 0, 4}}));
        material.*slots[i] = static_cast<TextureIndex>(i);
        scene.textures.push_back(std::move(texture));
    }
    scene.materials.push_back(material);
    material.name = "unlit";
    material.unlit = true;
    scene.materials.push_back(material);
    material.name = "glass";
    material.unlit = false;
    material.metallicFactor = 0.1f;
    material.transmission = 0.65f;
    material.alphaMode = AlphaMode::Blend;
    material.baseColorFactor.a = 0.63f;
    scene.materials.push_back(material);
    material.name = "dielectric";
    material.transmission = 0.0f;
    material.alphaMode = AlphaMode::Opaque;
    material.baseColorFactor.a = 1.0f;
    scene.materials.push_back(material);

    MeshData mesh;
    mesh.name = "authored triangle";
    mesh.sourceHasNormals = mesh.sourceHasUv0 = mesh.sourceHasTangents = mesh.sourceHasColors = true;
    mesh.vertices = {
        {{0, 0, 0}, {0, 0, 1}, {0.1f, 0.2f}},
        {{1, 0, 0}, {0, 0, 1}, {0.9f, 0.2f}},
        {{0, 1, 0}, {0, 0, 1}, {0.1f, 0.8f}}};
    mesh.vertices[1].color = {0.8f, 0.2f, 0.1f, 0.5f};
    mesh.indices = {0, 1, 2};
    scene.meshes.push_back(std::move(mesh));
    for (int i = 0; i < 8; ++i) {
        SceneObject object;
        object.name = "object " + std::to_string(i);
        object.mesh = 0;
        object.material = i < 5 ? 0 : i - 4;
        object.sourceNodeIndex = i;
        object.transform[3].x = static_cast<float>(i);
        scene.objects.push_back(std::move(object));
    }
    scene.objects[0].metadata["mdojo:surface"] = "dielectric.generic";
    scene.objects[1].metadata["mdojo:surface"] = "metal.generic";
    scene.objects[3].metadata["mdojo:surface"] = "metal.generic";
    scene.objects[4].metadata["mdojo:surface"] = "unknown.surface";
    scene.objects[5].metadata["mdojo:surface"] = "metal.generic";
    return scene;
}

SurfaceTheme themeFixture() {
    SurfaceTheme theme;
    for (const auto* label : {"metal.generic", "glass.generic", "dielectric.generic"}) {
        SurfaceFamily family;
        family.base.response.id = label;
        family.base.response.metallic = 0.91f;
        family.base.response.roughness = 0.17f;
        family.base.response.specularWeight = 0.62f;
        family.base.response.specularColor = {0.7f, 0.8f, 0.9f};
        family.base.response.ior = 1.42f;
        family.base.response.clearcoat = 0.21f;
        family.base.response.clearcoatRoughness = 0.19f;
        family.base.response.sheenColor = {0.3f, 0.2f, 0.1f};
        family.base.response.sheenRoughness = 0.41f;
        family.base.response.iridescence = 0.14f;
        family.base.response.iridescenceIor = 1.36f;
        family.base.response.iridescenceThicknessMin = 120;
        family.base.response.iridescenceThicknessMax = 330;
        // Deliberately incompatible dependencies must NOT propagate implicitly.
        family.base.response.normalScale = 0.01f;
        family.base.response.emissiveStrength = 10;
        family.base.response.anisotropyStrength = 0.9f;
        family.base.response.transmission = 0.8f;
        family.base.textures.normal = "unavailable-family-map";
        family.mobile = family.base;
        family.mobile->response.metallic = 0.78f;
        family.mobile->response.roughness = 0.63f;
        theme.labels[label] = label;
        theme.families[label] = std::move(family);
    }
    return theme;
}

SceneStyleDefinition definitionFixture() {
    SceneStyleDefinition definition;
    definition.id = "implicit-contract";
    return definition;
}

SceneStyleRule assignment() {
    SceneStyleRule rule;
    rule.id = "explicit";
    rule.select.sourceNode = 0;
    rule.colorPolicy = SurfaceColorPolicy::MultiplyAuthored;
    rule.colorMultiplier = {0.5f, 0.5f, 0.5f, 1.0f};
    return rule;
}

void checkDefaultAndPrecedence() {
    const auto source = sourceScene();
    const auto snapshot = source;
    const auto theme = themeFixture();
    auto plain = source;
    for (auto& object : plain.objects) object.metadata.clear();
    auto noOp = definitionFixture();
    appendImplicitSurfaceRules(plain, theme, SurfaceTarget::Desktop, noOp);
    require(noOp.rules.empty() && noOp.implicitResolution.preservedSurfaces == 8,
            "default policy styled unlabelled source");
    auto definition = definitionFixture();
    definition.rules.push_back(assignment());
    appendImplicitSurfaceRules(source, theme, SurfaceTarget::Desktop, definition);
    const auto& counts = definition.implicitResolution;
    require(counts.assignmentSurfaces == 1 && counts.metadataSurfaces == 2 &&
            counts.heuristicSurfaces == 0 && counts.preservedSurfaces == 5 &&
            counts.unknownMetadataSurfaces == 1 && counts.unlitSurfaces == 1,
            "assignment/metadata/default/unlit precedence changed");
    const auto result = compileSceneStyle(source, definition);
    require(result.derived && result.report.status == SceneStyleStatus::Applied,
            "default-policy metadata candidate rejected");
    const auto& derived = *result.derived;
    require(derived.objects[1].material == derived.objects[3].material &&
            derived.objects[1].material != source.objects[1].material,
            "metadata group did not share isolated clone");
    for (const auto index : {2, 4, 5, 6, 7}) {
        require(derived.objects[index].material == source.objects[index].material,
                "preserved object rebound");
    }
    const auto& explicitMaterial = derived.materials[derived.objects[0].material];
    require(explicitMaterial.baseColorFactor == source.materials[0].baseColorFactor * assignment().colorMultiplier &&
            explicitMaterial.roughnessFactor == source.materials[0].roughnessFactor,
            "metadata overrode explicit assignment");
    requireAuthoredSceneEqual(source, snapshot);

    // One label may cover multiple authored materials: scope grouping must
    // share repeated draws while retaining each material's authored content.
    auto mixed = source;
    auto object = mixed.objects[1];
    object.material = 3;
    mixed.objects.push_back(std::move(object));
    definition = definitionFixture();
    appendImplicitSurfaceRules(mixed, theme, SurfaceTarget::Desktop, definition);
    const auto mixedResult = compileSceneStyle(mixed, definition);
    require(mixedResult.derived.has_value(), "mixed source-material metadata group rejected");
    const auto& mixedDerived = *mixedResult.derived;
    require(mixedDerived.objects[1].material == mixedDerived.objects[3].material &&
            mixedDerived.objects[1].material != mixedDerived.objects.back().material &&
            dependencies(mixedDerived.materials[mixedDerived.objects.back().material]) == dependencies(mixed.materials[3]),
            "label grouping merged distinct authored materials");
}

void checkHeuristicsAndPreservation() {
    const auto source = sourceScene();
    const auto snapshot = source;
    auto theme = themeFixture();
    auto desktop = definitionFixture();
    desktop.unmatched = UnmatchedSurfacePolicy::DefaultByHeuristic;
    desktop.rules.push_back(assignment());
    appendImplicitSurfaceRules(source, theme, SurfaceTarget::Desktop, desktop);
    const auto& counts = desktop.implicitResolution;
    require(counts.assignmentSurfaces == 1 && counts.metadataSurfaces == 2 &&
            counts.heuristicSurfaces == 4 && counts.preservedSurfaces == 1 &&
            counts.unknownMetadataSurfaces == 1 && counts.unlitSurfaces == 1,
            "heuristic classification/coverage changed");
    const std::array expectedScopes{std::vector<std::size_t>{1, 3},
        std::vector<std::size_t>{2, 4}, std::vector<std::size_t>{6}, std::vector<std::size_t>{7}};
    const std::array expectedLabels{"metal.generic", "metal.generic", "glass.generic", "dielectric.generic"};
    require(desktop.rules.size() == 5, "implicit rules grew per object rather than per group");
    for (std::size_t i = 0; i < expectedScopes.size(); ++i) {
        require(desktop.rules[i + 1].select.preparedObjectIndices == expectedScopes[i] &&
                desktop.rules[i + 1].surfaceLabel == expectedLabels[i], "implicit scope/label changed");
    }
    auto mobile = definitionFixture();
    mobile.unmatched = desktop.unmatched;
    mobile.rules.push_back(assignment());
    appendImplicitSurfaceRules(source, theme, SurfaceTarget::Mobile, mobile);
    // The lowered definition owns values, not a reference into a theme cache.
    theme.families.clear();
    const auto desktopResult = compileSceneStyle(source, desktop);
    const auto mobileResult = compileSceneStyle(source, mobile);
    require(desktopResult.derived && mobileResult.derived, "response-only target candidates rejected");
    const auto& derived = *desktopResult.derived;
    require(derived.materials.size() == 9 && derived.objects[1].material == derived.objects[3].material &&
            derived.objects[2].material == derived.objects[4].material &&
            derived.objects[1].material != derived.objects[2].material && derived.objects[5].material == 1,
            "clone sharing escaped source-material/rule scope");
    require(desktopResult.report.selectedSurfaces == 7 && desktopResult.report.styleTextureBytes == 0 &&
            desktopResult.report.generatedTangentMeshes == 0 && desktopResult.report.mappedMeshes == 0 &&
            desktopResult.report.implicitResolution.heuristicSurfaces == 4,
            "response-only compilation added resources or lost origin report");
    for (const auto index : {1, 2, 3, 4, 6, 7}) {
        const auto& original = source.materials[source.objects[index].material];
        const auto& styled = derived.materials[derived.objects[index].material];
        const auto& mobileStyled = mobileResult.derived->materials[mobileResult.derived->objects[index].material];
        require(dependencies(styled) == dependencies(original) && dependencies(mobileStyled) == dependencies(original),
                "implicit response destroyed authored dependency");
        require(styled.metallicFactor == 0.91f && styled.roughnessFactor == 0.17f &&
                mobileStyled.metallicFactor == 0.78f && mobileStyled.roughnessFactor == 0.63f &&
                styled.specularWeight == 0.62f && styled.specularColorFactor == mgfx::math::vec3(0.7f, 0.8f, 0.9f) &&
                styled.clearcoat == 0.21f && styled.clearcoatRoughness == 0.19f &&
                styled.sheenColorFactor == mgfx::math::vec3(0.3f, 0.2f, 0.1f) && styled.sheenRoughnessFactor == 0.41f &&
                styled.iridescenceFactor == 0.14f && styled.iridescenceIor == 1.36f &&
                styled.iridescenceThicknessMin == 120 && styled.iridescenceThicknessMax == 330,
                "resolved target response not applied");
        require(styled.ior == (index == 6 ? original.ior : 1.42f), "authored glass optics overwritten");
    }
    // Restore only the intentionally rebound objects/added materials, then
    // compare all source geometry, bindings, textures and provenance by value.
    auto unchanged = derived;
    unchanged.objects = source.objects;
    unchanged.materials.resize(source.materials.size());
    requireAuthoredSceneEqual(unchanged, source);
    requireAuthoredSceneEqual(source, snapshot);
}

void expectRejected(const Scene& source, const SceneStyleDefinition& definition,
                    const SceneStyleCompilePolicy& policy = {}) {
    const auto snapshot = source;
    const auto result = compileSceneStyle(source, definition, {}, policy);
    require(result.report.status == SceneStyleStatus::Rejected && !result.derived &&
            !result.report.diagnostic.empty(), "invalid candidate published a derived scene");
    requireAuthoredSceneEqual(source, snapshot);
}

void checkCompilerRejection() {
    const auto source = sourceScene();
    auto definition = definitionFixture();
    definition.unmatched = UnmatchedSurfacePolicy::DefaultByHeuristic;
    appendImplicitSurfaceRules(source, themeFixture(), SurfaceTarget::Desktop, definition);
    SceneStyleCompilePolicy policy;
    policy.maxResolvedMaterials = 9; // Four source materials plus five exact clones.
    require(compileSceneStyle(source, definition, {}, policy).derived.has_value(), "exact material budget rejected");
    policy.maxResolvedMaterials = 8;
    expectRejected(source, definition, policy);
    for (const auto& scope : {std::vector<std::size_t>{3, 1}, std::vector<std::size_t>{1, 1},
                            std::vector<std::size_t>{source.objects.size()}}) {
        auto invalid = definition;
        invalid.rules[0].select.preparedObjectIndices = scope;
        expectRejected(source, invalid);
    }
    auto invalid = definition;
    invalid.rules[0].select.metadataKey = "mdojo:surface";
    expectRejected(source, invalid);
    invalid = definition;
    ++invalid.rules[0].expectMatches;
    expectRejected(source, invalid);
    invalid = definition;
    invalid.rules.push_back(invalid.rules[0]);
    invalid.rules.back().id = "equal-priority-conflict";
    expectRejected(source, invalid);
    auto badSource = source;
    badSource.objects[0].material = kInvalidIndex;
    expectRejected(badSource, definition);
    badSource = source;
    badSource.materials[0].unlit = true;
    expectRejected(badSource, definition);
    for (int forbidden = 0; forbidden < 3; ++forbidden) {
        invalid = definition;
        if (forbidden == 0) invalid.rules[0].textures.normal = "forbidden";
        if (forbidden == 1) invalid.rules[0].mapping.kind = SurfaceMappingKind::Box;
        if (forbidden == 2) invalid.rules[0].colorPolicy = SurfaceColorPolicy::ReplaceMaterialBase;
        expectRejected(source, invalid);
    }
}

template<class Operation>
void expectInvalidLowering(const Scene& source, Operation operation) {
    const auto snapshot = source;
    bool rejected = false;
    try { operation(); } catch (const std::invalid_argument&) { rejected = true; }
    require(rejected, "invalid implicit resolution accepted");
    requireAuthoredSceneEqual(source, snapshot);
}

void checkLoweringRejectionAndClassification() {
    auto source = sourceScene();
    const auto theme = themeFixture();
    expectInvalidLowering(source, [&] {
        auto definition = definitionFixture();
        appendImplicitSurfaceRules(source, theme, SurfaceTarget::Desktop, definition, 1);
    });
    auto brokenTheme = theme;
    brokenTheme.families.erase("metal.generic");
    expectInvalidLowering(source, [&] {
        auto definition = definitionFixture();
        appendImplicitSurfaceRules(source, brokenTheme, SurfaceTarget::Desktop, definition);
    });
    source.objects[1].material = kInvalidIndex;
    expectInvalidLowering(source, [&] {
        auto definition = definitionFixture();
        appendImplicitSurfaceRules(source, theme, SurfaceTarget::Desktop, definition);
    });
    source = sourceScene();
    for (const auto factor : {-0.1f, 1.1f, std::numeric_limits<float>::infinity()}) {
        source.materials[0].metallicFactor = factor;
        expectInvalidLowering(source, [&] {
            auto definition = definitionFixture();
            definition.unmatched = UnmatchedSurfacePolicy::DefaultByHeuristic;
            appendImplicitSurfaceRules(source, theme, SurfaceTarget::Desktop, definition);
        });
    }
    // Boundaries distinguish metallic priority, alpha-mask glass, and dielectric.
    MaterialDef material;
    material.metallicFactor = 0.5f;
    material.transmission = 0.5f;
    require(heuristicSurfaceLabel(material) == "metal.generic", "metal boundary lost priority");
    material.metallicFactor = 0.49f;
    material.transmission = 0;
    material.alphaMode = AlphaMode::Mask;
    require(heuristicSurfaceLabel(material) == "glass.generic", "alpha-mask not classified as glass");
    material.alphaMode = AlphaMode::Opaque;
    require(heuristicSurfaceLabel(material) == "dielectric.generic", "opaque dielectric misclassified");
}
} // namespace

int main() {
    try {
        checkDefaultAndPrecedence();
        checkHeuristicsAndPreservation();
        checkCompilerRejection();
        checkLoweringRejectionAndClassification();
        std::puts("implicit_surface_style_contract: PASS");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "implicit_surface_style_contract: FAIL: %s\n", error.what());
        return 1;
    }
}
