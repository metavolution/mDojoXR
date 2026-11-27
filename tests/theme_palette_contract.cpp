#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>

#include <nlohmann/json.hpp>

#include "assets/style/SceneStyleAssets.h"

namespace {
using Json = nlohmann::json;
using namespace mdojo::style;
using namespace mgfx::scene;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void writeJson(const std::filesystem::path& path, const Json& json) {
    std::ofstream output(path);
    output << json.dump(2) << '\n';
    output.close();
    require(!output.fail(), "failed to write fixture JSON");
}

Json readJson(const std::filesystem::path& path) {
    std::ifstream input(path);
    require(input.good(), "missing fixture/bundled JSON");
    return Json::parse(input);
}

Json themeFixture() {
    Json theme = {
        {"schema", "mdojoxr.sceneTheme.v2"}, {"id", "palette-test"}, {"version", 1},
        {"textureManifest", "unopened-manifest.json"},
        {"labels", {{"test.surface", "plain"}}},
        {"palette", {{"accent", {2.0, 0.5, 0.25, 1.0}}, {"wood", {0.2, 0.1, 0.05, 1.0}}}}
    };
    theme["families"]["plain"]["response"] = {{"metallic", 0.1}, {"roughness", 0.6}};
    theme["families"]["plain"]["mobile"]["response"] = {{"roughness", 0.8}};
    return theme;
}

Json assignmentFixture() {
    return {
        {"schema", "mdojoxr.sceneStyle.v2"}, {"id", "palette-assignment"}, {"version", 1},
        {"asset", {{"path", "procedural://palette-test"}}}, {"unmatched", "preserve"},
        {"rules", Json::array({
            {{"id", "accent"}, {"priority", 1}, {"select", {{"node", 0}}}, {"expectMatches", 1},
             {"colorPolicy", "multiply"}, {"paletteColor", "accent"}},
            {{"id", "wood"}, {"priority", 1}, {"select", {{"node", 1}}}, {"expectMatches", 1},
             {"colorPolicy", "replace"}, {"paletteColor", "wood"}}
        })}
    };
}

Scene sourceScene() {
    Scene scene;
    MaterialDef material;
    material.name = "authored";
    material.baseColorFactor = {0.8f, 0.6f, 0.4f, 0.5f};
    material.metallicFactor = 0.7f;
    material.roughnessFactor = 0.3f;
    material.emissiveFactor = {0.2f, 0.1f, 0.3f};
    material.emissiveStrength = 2;
    material.baseColor = 0;
    material.normal = 1;
    scene.materials.push_back(material);
    scene.textures.resize(2);
    scene.textures[0].uri = "unopened-authored-color";
    scene.textures[1].uri = "unopened-authored-normal";
    MeshData mesh;
    mesh.name = "triangle";
    mesh.vertices = {{{0, 0, 0}, {0, 0, 1}, {0, 0}},
                     {{1, 0, 0}, {0, 0, 1}, {1, 0}},
                     {{0, 1, 0}, {0, 0, 1}, {0, 1}}};
    mesh.indices = {0, 1, 2};
    mesh.sourceHasUv0 = mesh.sourceHasNormals = true;
    scene.meshes.push_back(std::move(mesh));
    for (int index = 0; index < 3; ++index) {
        SceneObject object;
        object.mesh = 0;
        object.material = 0;
        object.sourceNodeIndex = index;
        scene.objects.push_back(std::move(object));
    }
    return scene;
}

const MaterialDef& selectedMaterial(const SceneStyleCompileResult& result, std::size_t object) {
    require(result.report.status == SceneStyleStatus::Applied && result.derived.has_value(),
            "palette candidate failed CPU compilation");
    return result.derived->materials[result.derived->objects[object].material];
}

void checkResolvedColorsAndCompatibility(const SceneStyleAssetPaths& paths) {
    const auto theme = themeFixture();
    auto assignment = assignmentFixture();
    writeJson(paths.theme, theme);
    writeJson(paths.assignment, assignment);
    const auto source = sourceScene();
    const auto package = loadSceneStyleAssetPackage(paths);
    const auto styled = compileSceneStyle(source, package.definition, package.textures);
    const auto& accent = selectedMaterial(styled, 0);
    const auto& wood = selectedMaterial(styled, 1);
    require(accent.baseColorFactor == mgfx::math::vec4(1.6f, 0.3f, 0.1f, 0.5f) &&
            accent.baseColor == 0 && wood.baseColorFactor == mgfx::math::vec4(0.2f, 0.1f, 0.05f, 1.0f) &&
            wood.baseColor == kNoTexture, "palette multiply/replace semantics differ from inline colors");
    for (const auto* material : {&accent, &wood}) {
        require(material->metallicFactor == 0.7f && material->roughnessFactor == 0.3f &&
                material->emissiveFactor == source.materials[0].emissiveFactor &&
                material->emissiveStrength == 2 && material->normal == 1,
                "color-only palette changed authored response/dependencies");
    }
    require(source.materials.size() == 1 && source.materials[0].baseColorFactor == mgfx::math::vec4(0.8f, 0.6f, 0.4f, 0.5f) &&
            source.materials[0].baseColor == 0 && source.objects[0].material == 0 && source.objects[1].material == 0 &&
            styled.derived->objects[2].material == 0 && styled.derived->textures.size() == source.textures.size() &&
            styled.report.generatedTangentMeshes == 0 && styled.report.styleTextureBytes == 0,
            "palette compilation mutated source/unselected bindings or added resources");
    require(styled.report.themeSha256 == package.definition.themeSha256 &&
            styled.report.surfaceResolutionSha256 == package.definition.surfaceResolutionSha256,
            "palette preparation provenance lost on compilation");

    // Inline-only v2 remains valid even when the theme has no palette.
    auto inlineTheme = theme;
    inlineTheme.erase("palette");
    assignment["rules"][0].erase("paletteColor");
    assignment["rules"][0]["colorMultiplier"] = theme["palette"]["accent"];
    assignment["rules"][1].erase("paletteColor");
    assignment["rules"][1]["replacementBaseColor"] = theme["palette"]["wood"];
    writeJson(paths.theme, inlineTheme);
    writeJson(paths.assignment, assignment);
    const auto inlinePackage = loadSceneStyleAssetPackage(paths);
    const auto inlineStyled = compileSceneStyle(source, inlinePackage.definition, inlinePackage.textures);
    require(selectedMaterial(inlineStyled, 0).baseColorFactor == accent.baseColorFactor &&
            selectedMaterial(inlineStyled, 1).baseColorFactor == wood.baseColorFactor,
            "optional palette broke existing inline v2 assignments");
}

void checkSnapshotAndTarget(const SceneStyleAssetPaths& paths) {
    auto theme = themeFixture();
    auto assignment = assignmentFixture();
    assignment["rules"][1]["label"] = "test.surface";
    writeJson(paths.theme, theme);
    writeJson(paths.assignment, assignment);
    SceneStyleAssetCache accepted;
    const auto first = loadSceneStyleAssetPackage(paths, {}, &accepted);
    theme["palette"]["wood"] = {0.7, 0.8, 0.9, 1.0};
    writeJson(paths.theme, theme);
    SceneStyleAssetLoadPolicy mobile;
    mobile.target = SurfaceTarget::Mobile;
    const auto sameGeneration = loadSceneStyleAssetPackage(paths, mobile, &accepted);
    require(sameGeneration.definition.rules[1].replacementBaseColor == first.definition.rules[1].replacementBaseColor &&
            sameGeneration.definition.themeSha256 == first.definition.themeSha256 &&
            sameGeneration.definition.rules[1].response.roughness == 0.8f &&
            first.definition.rules[1].response.roughness == 0.6f,
            "palette cache revision drifted or target response resolution broke");
    SceneStyleAssetCache replacement;
    replacement.seedReusableTextures(accepted, 0);
    const auto next = loadSceneStyleAssetPackage(paths, {}, &replacement);
    require(next.definition.rules[1].replacementBaseColor == mgfx::math::vec4(0.7f, 0.8f, 0.9f, 1.0f) &&
            next.definition.themeSha256 != first.definition.themeSha256 &&
            next.definition.assignmentSha256 == first.definition.assignmentSha256 &&
            next.definition.surfaceResolutionSha256 != first.definition.surfaceResolutionSha256,
            "new generation did not adopt palette revision/provenance independently");
    const auto source = sourceScene();
    const auto original = compileSceneStyle(source, first.definition);
    const auto updated = compileSceneStyle(source, next.definition);
    require(selectedMaterial(original, 1).baseColorFactor != selectedMaterial(updated, 1).baseColorFactor,
            "palette-only theme change did not reach compiled appearance");
    const auto sourceAware = loadSceneStyleAssetPackageForScene(source, paths);
    require(sourceAware.definition.rules[1].replacementBaseColor == next.definition.rules[1].replacementBaseColor &&
            sourceAware.definition.implicitResolution.assignmentSurfaces == 2 &&
            sourceAware.definition.implicitResolution.preservedSurfaces == 1,
            "source-aware import path lost palette resolution/ownership");
}

void expectRejected(const SceneStyleAssetPaths& paths, const Json& theme,
                    const Json& assignment, std::string_view diagnostic) {
    writeJson(paths.theme, theme);
    writeJson(paths.assignment, assignment);
    bool rejected = false;
    try {
        (void)loadSceneStyleAssetPackage(paths);
    } catch (const std::exception& error) {
        require(std::string_view(error.what()).find(diagnostic) != std::string_view::npos,
                "invalid palette rejected for an unrelated reason");
        rejected = true;
    }
    require(rejected, "invalid palette input accepted");
}

void checkRejections(const SceneStyleAssetPaths& paths) {
    const auto theme = themeFixture();
    const auto assignment = assignmentFixture();
    auto invalid = assignment;
    invalid["rules"][0]["paletteColor"] = "missing";
    expectRejected(paths, theme, invalid, "unknown palette color");
    for (const auto* field : {"colorMultiplier", "replacementBaseColor"}) {
        invalid = assignment;
        invalid["rules"][0][field] = {1, 1, 1, 1};
        expectRejected(paths, theme, invalid, "no literal color");
    }
    invalid = assignment;
    invalid["rules"][0]["colorPolicy"] = "preserve";
    expectRejected(paths, theme, invalid, "requires multiply/replace");
    invalid["rules"][0].erase("colorPolicy");
    expectRejected(paths, theme, invalid, "requires multiply/replace");
    invalid = assignment;
    invalid["rules"][0]["paletteColor"] = "";
    expectRejected(paths, theme, invalid, "invalid bounded string length");
    invalid["rules"][0]["paletteColor"] = 1;
    expectRejected(paths, theme, invalid, "must be a string");

    for (const auto& value : {Json::array({1, 1, 1}), Json::array({1, "bad", 1, 1}),
                             Json::array({1e300, 1, 1, 1}), Json::array({-1e-100, 1, 1, 1}),
                             Json::array({1, 1, 1, 1.000000001}), Json(nullptr)}) {
        auto badTheme = theme;
        badTheme["palette"]["accent"] = value;
        expectRejected(paths, badTheme, assignment, "theme.palette.accent");
    }
    auto badTheme = theme;
    badTheme["palette"] = Json::array();
    expectRejected(paths, badTheme, assignment, "bounded object");
    badTheme = theme;
    badTheme["palette"][""] = {1, 1, 1, 1};
    expectRejected(paths, badTheme, assignment, "invalid length");
    badTheme = theme;
    badTheme["palette"][std::string(513, 'a')] = {1, 1, 1, 1};
    expectRejected(paths, badTheme, assignment, "invalid length");
    badTheme = theme;
    for (int i = 0; i < 63; ++i) badTheme["palette"]["extra" + std::to_string(i)] = {1, 1, 1, 1};
    expectRejected(paths, badTheme, assignment, "bounded object");

    // A failed snapshot is never retained; the same owner may retry valid input.
    SceneStyleAssetCache cache;
    bool rejected = false;
    try { (void)cache.themeSnapshot(paths.theme); } catch (const std::exception&) { rejected = true; }
    require(rejected, "invalid oversized snapshot accepted");
    writeJson(paths.theme, theme);
    writeJson(paths.assignment, assignment);
    require(loadSceneStyleAssetPackage(paths, {}, &cache).definition.rules.size() == 2,
            "failed palette snapshot poisoned subsequent valid preparation");
}

void checkBundledPalette(const std::filesystem::path& root) {
    const auto path = root / "solarpunk-temple.json";
    const auto theme = readJson(path);
    SceneStyleAssetCache cache;
    for (const auto target : {SurfaceTarget::Desktop, SurfaceTarget::Mobile}) {
        SceneStyleAssetLoadPolicy policy;
        policy.target = target;
        for (const auto* name : {"room01.style.json", "room01s.style.json", "decorations.style.json",
                                "decorations-transmission.style.json", "light-guide.style.json"}) {
            const auto authored = readJson(root / name);
            const auto package = loadSceneStyleAssetPackage({path, root / name}, policy, &cache);
            require(package.definition.rules.size() == authored["rules"].size(), "bundled rule count changed");
            for (std::size_t i = 0; i < package.definition.rules.size(); ++i) {
                const auto& rule = authored["rules"][i];
                if (!rule.contains("paletteColor")) continue;
                const auto& value = theme["palette"].at(rule["paletteColor"].get<std::string>());
                const mgfx::math::vec4 expected(value[0].get<float>(), value[1].get<float>(),
                                                value[2].get<float>(), value[3].get<float>());
                const auto& resolved = package.definition.rules[i];
                require((resolved.colorPolicy == SurfaceColorPolicy::MultiplyAuthored ?
                         resolved.colorMultiplier : resolved.replacementBaseColor) == expected,
                        "bundled assignment palette reference failed to resolve");
            }
        }
    }
}
void checkAnchorDirectionRoundTrip(const SceneStyleAssetPaths& paths) {
    auto assignment = assignmentFixture();
    assignment["asset"]["sha256"] = std::string(64, 'a');
    assignment["anchors"] = Json::array({{
        {"id", 3001}, {"semantic", "crystal.mount"}, {"select", {{"node", 0}}},
        {"expectMatches", 1}, {"space", "meshLocal"}, {"position", {0.1f, 0.2f, 0.3f}},
        {"forward", {0.0123f, 0.76f, -0.15f}}, {"up", {-0.031f, 0.004f, 0.013f}}
    }});
    writeJson(paths.theme, themeFixture());
    writeJson(paths.assignment, assignment);
    const auto package = loadSceneStyleAssetPackage(paths);
    SourceAnchorRule generated;
    generated.stableId = 3001; generated.semantic = "crystal.mount";
    generated.select.sourceNode = 0;
    generated.localPosition = {0.1f, 0.2f, 0.3f};
    generated.localForward = {0.0123f, 0.76f, -0.15f};
    generated.localUp = {-0.031f, 0.004f, 0.013f};
    require(package.anchors.rules[0].localForward == generated.localForward &&
            package.anchors.rules[0].localUp == generated.localUp,
            "parser changed authored direction bytes before the shared resolver");
    auto source = sourceScene();
    source.objects[0].transform[0][0] = -0.013f;
    source.objects[0].transform[1][1] = 0.024f;
    source.objects[0].transform[2][2] = 0.037f;
    const auto native = resolveSourceAnchors(source, {{generated}});
    const auto loaded = resolveSourceAnchors(source, package.anchors);
    require(native.report.applied && loaded.report.applied &&
            native.set.selectionSha256 == loaded.set.selectionSha256 &&
            native.set.anchors[0].forward == loaded.set.anchors[0].forward &&
            native.set.anchors[0].up == loaded.set.anchors[0].up,
            "generated/file-loaded anchor frames or seed identities diverged");
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 2, "provide the isolated fixture directory");
        const auto directory = std::filesystem::path(argv[1]) / "palette-inputs";
        std::filesystem::create_directories(directory);
        const SceneStyleAssetPaths paths{directory / "theme.json", directory / "assignment.json"};
        checkResolvedColorsAndCompatibility(paths);
        checkSnapshotAndTarget(paths);
        checkRejections(paths);
        checkBundledPalette("assets/styles");
        checkAnchorDirectionRoundTrip(paths);
        std::puts("theme_palette_contract: PASS");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "theme_palette_contract: FAIL: %s\n", error.what());
        return 1;
    }
}
