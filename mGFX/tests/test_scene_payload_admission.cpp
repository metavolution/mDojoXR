#include <ScenePayloadAdmission.h>

#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace s = mgfx::scene;
namespace a = mgfx::scene_adopt;

namespace {
struct ProbeCall {
    std::string uri;
    s::TextureDecodeLimits limits;
};
std::vector<ProbeCall> calls;

[[noreturn]] void fail(const std::string& message) { throw std::runtime_error(message); }
void check(bool condition, const std::string& message) {
    if (!condition) fail(message);
}

s::TextureDecodeLimits limits() { return {123456, 987}; }

// Expectations below are independent of the production accounting helper.
// The error identifies both the case and which side of its boundary failed.
a::ScenePayloadAdmission boundary(const char* label, const s::Scene& scene,
                                  bool refraction, std::size_t expected) {
    a::ScenePayloadAdmission result;
    try {
        result = a::admitScenePayload(scene, refraction, expected, limits());
    } catch (const std::exception& e) {
        fail(std::string(label) + ": exact budget rejected: " + e.what());
    }
    if (expected) {
        bool rejected = false;
        try {
            (void)a::admitScenePayload(scene, refraction, expected - 1, limits());
        } catch (const mgfx::SceneAdoptionCapacityError&) {
            rejected = true;
        } catch (const std::exception& e) {
            fail(std::string(label) + ": wrong exception at one byte short: " + e.what());
        }
        check(rejected, std::string(label) + ": one byte short accepted");
    }
    return result;
}

s::MeshData mesh(std::size_t vertices, std::size_t indices) {
    s::MeshData result;
    result.vertices.resize(vertices);
    result.indices.resize(indices);
    return result;
}
s::SceneObject object(int meshIndex = 0, int materialIndex = 0) {
    s::SceneObject result;
    result.mesh = meshIndex;
    result.material = materialIndex;
    return result;
}
s::Scene basicScene() {
    s::Scene result;
    result.meshes.push_back(mesh(1, 3)); // 96 + 12 = 108
    result.materials.emplace_back();
    return result;
}
void selection(const char* label, const s::Scene& scene, const s::SceneObject& obj,
               bool refraction, bool retained, bool translucent, bool staticBatched,
               std::size_t count) {
    const auto actual = a::selectSceneObject(scene, obj, refraction);
    check(actual.retained == retained && actual.translucent == translucent &&
          actual.staticBatched == staticBatched && actual.instanceCount == count,
          std::string(label) + ": wrong selection");
}
std::shared_ptr<const s::TexturePayload> prepared() {
    // 4x2 RGBA8: 32 + 8 + 4 = 44 bytes, with a complete mip chain.
    return std::make_shared<s::TexturePayload>(s::TexturePayload::fromPreparedMipData(
        s::TexturePayloadFormat::Rgba8Unorm, s::TextureSource::Role::Color, 4, 2,
        std::vector<std::uint8_t>(44), {{0, 4, 2, 0, 32}, {1, 2, 1, 32, 8},
                                       {2, 1, 1, 40, 4}}));
}
s::TextureSource encoded(const char* uri, bool mip = true) {
    s::TextureSource result;
    result.uri = uri;
    if (!mip) result.mip = s::TextureSource::MipFilter::Disabled;
    return result;
}
void testPrepared() {
    s::Scene scene;
    s::TextureSource slot;
    slot.preparedPayload = prepared();
    slot.verifiedContentSha256 = slot.preparedPayload->contentSha256();
    slot.mip = s::TextureSource::MipFilter::Disabled;
    scene.textures.push_back(slot);
    scene.textures.push_back(slot); // same immutable object is still two logical slots
    calls.clear();
    const auto result = boundary("prepared slots", scene, false, 88);
    check(calls.empty(), "prepared slots: probe called for prepared slot");
    check(result.textureInputs.size() == 2 && !result.textureInputs[0].probe.valid &&
          !result.textureInputs[1].probe.valid, "prepared slots: probes should be unused");
}
void testSelectionAndMeshes() {
    auto scene = basicScene();
    scene.meshes.push_back(mesh(2, 1)); // unreferenced: 196
    scene.meshes.push_back(mesh(0, 5));
    scene.meshes.push_back(mesh(2, 0));
    boundary("unreferenced and empty meshes", scene, false, 304);

    auto rich = object();
    rich.instanceAttributes.resize(2);
    rich.instanceTransforms.resize(3);
    scene = basicScene();
    scene.objects.push_back(rich);
    // Run the boundary before the direct check so a wrong-selector control
    // points to the logical cap failure.
    boundary("rich precedence", scene, false, 108 + 2 * 112);
    selection("rich precedence", scene, rich, false, true, false, true, 2);

    auto transforms = object();
    transforms.instanceTransforms.resize(3);
    scene.objects = {transforms};
    selection("transforms only", scene, transforms, false, true, false, true, 3);
    boundary("transforms only", scene, false, 108 + 3 * 112);

    auto skinnedRich = rich;
    skinnedRich.hasSkinning = true;
    scene.objects = {skinnedRich};
    selection("skinned rich precedence", scene, skinnedRich, false, true, false, false, 2);
    boundary("skinned rich precedence", scene, false, 108 + 2 * 112);

    scene.objects.clear();
    auto identity = object();
    scene.objects.push_back(identity);
    selection("static identity", scene, identity, false, true, false, true, 1);
    boundary("static identity", scene, false, 108 + 112);

    scene.materials[0].alphaMode = s::AlphaMode::Blend;
    auto plain = object();
    auto skin = object(); skin.hasSkinning = true;
    auto tint = object(); tint.instanceTints.resize(3);
    auto pbr = object(); pbr.instancePbrOverrides.resize(2);
    scene.objects = {plain, skin, tint, pbr};
    selection("dynamic plain", scene, plain, false, true, true, false, 0);
    selection("dynamic skin", scene, skin, false, true, true, false, 1);
    selection("dynamic tint", scene, tint, false, true, true, false, 1);
    selection("dynamic pbr", scene, pbr, false, true, true, false, 1);
    boundary("dynamic fallback", scene, false, 108 + 3 * 112);

    scene = basicScene();
    scene.meshes.push_back(mesh(1, 0));
    auto noMesh = object(-1, 0), badMesh = object(8, 0);
    auto noMaterial = object(0, -1), badMaterial = object(0, 8);
    auto emptyMesh = object(1, 0);
    scene.objects = {noMesh, badMesh, noMaterial, badMaterial, emptyMesh};
    for (const auto& invalid : scene.objects)
        selection("invalid or empty reference", scene, invalid, false, false, false, false, 0);
    boundary("invalid or empty reference", scene, false, 108);

    scene = basicScene();
    scene.materials[0].transmission = 0.5f;
    scene.objects.push_back(object());
    selection("refraction disabled", scene, scene.objects[0], false, true, false, true, 1);
    selection("refraction enabled", scene, scene.objects[0], true, true, true, false, 0);
    boundary("refraction disabled", scene, false, 108 + 112);
    boundary("refraction enabled", scene, true, 108);
    scene.objects[0].hasSkinning = true;
    selection("refraction with skin", scene, scene.objects[0], true, true, true, false, 1);
    boundary("refraction with skin", scene, true, 108 + 112);

    scene = {};
    scene.jointMatrices.resize(3);
    boundary("joint matrices", scene, false, 3 * 64);
}
void testProbes() {
    s::Scene scene;
    scene.textures = {encoded("odd-chain"), encoded("odd-base", false),
                      encoded("missing"), encoded("malformed")};
    calls.clear();
    // 5x3 -> 5x3 + 2x1 + 1x1 = 72; base = 60; fallback = 4 each.
    const auto result = boundary("encoded footprints", scene, false, 72 + 60 + 4 + 4);
    // Exact admission probes all four; the short-budget run reaches the fourth.
    check(calls.size() == 8, "encoded footprints: unexpected probe call count");
    const char* names[] = {"odd-chain", "odd-base", "missing", "malformed"};
    for (std::size_t i = 0; i < calls.size(); ++i) {
        check(calls[i].uri == names[i % 4] && calls[i].limits.maxDecodedBytes == 123456 &&
              calls[i].limits.maxDimension == 987, "encoded footprints: wrong probe call or limits");
    }
    check(result.textureInputs.size() == 4, "encoded footprints: wrong probe count");
    for (std::size_t i = 0; i < 2; ++i) {
        const auto& p = result.textureInputs[i].probe;
        check(p.width == 5 && p.height == 3 && p.rgbaBytes == 60 && p.valid,
              "encoded footprints: lost valid probe facts");
    }
    for (std::size_t i = 2; i < 4; ++i) {
        const auto& p = result.textureInputs[i].probe;
        check(p.width == 1 && p.height == 1 && p.rgbaBytes == 4 && !p.valid,
              "encoded footprints: lost fallback probe facts");
    }
    scene.textures = {encoded("limit")};
    calls.clear();
    bool limitError = false;
    try { (void)a::admitScenePayload(scene, false, 1000, limits()); }
    catch (const s::TextureDecodeCapacityError&) { limitError = true; }
    check(limitError && calls.size() == 1 && calls[0].limits.maxDecodedBytes == 123456 &&
          calls[0].limits.maxDimension == 987, "probe limit: exception type or limits lost");

    scene.textures = {encoded("extreme")};
    bool overflowRejected = false;
    try { (void)a::admitScenePayload(scene, false, std::numeric_limits<std::size_t>::max(), limits()); }
    catch (const mgfx::SceneAdoptionCapacityError&) { overflowRejected = true; }
    check(overflowRejected, "extreme probe: footprint overflow accepted");
}
void testMixed() {
    auto scene = basicScene();
    scene.meshes.push_back(mesh(2, 1));
    scene.meshes.push_back(mesh(1, 0));
    scene.materials.emplace_back();
    scene.materials[1].alphaMode = s::AlphaMode::Blend;
    auto identity = object();
    auto skin = object(0, 1); skin.hasSkinning = true;
    auto rich = object(); rich.instanceAttributes.resize(2); rich.instanceTransforms.resize(3);
    scene.objects = {identity, skin, rich, object(2, 0), object(-1, 0)};
    scene.jointMatrices.resize(2);
    s::TextureSource slot; slot.preparedPayload = prepared();
    slot.mip = s::TextureSource::MipFilter::Disabled;
    scene.textures = {slot, slot, encoded("odd-chain"), encoded("odd-base", false), encoded("missing")};
    // Mesh 304 + four instance records 448 + joints 128 + prepared 88
    // + encoded 72 + 60 + 4 = 1104 logical bytes.
    boundary("mixed", scene, false, 1104);
}
} // namespace

namespace mgfx::scene {
void DecodedImage::Deleter::operator()(std::uint8_t* p) const noexcept { delete[] p; }
// Controlled header facts isolate payload accounting. The publication fixture
// separately exercises the real input capture, decoder and encoded ownership.
ImageInput::ImageInput(std::string_view uri) : m_uri(uri) {}
ImageProbe ImageInput::probe(const TextureDecodeLimits& limits) const {
    calls.push_back({m_uri, limits});
    if (m_uri == "limit") throw TextureDecodeCapacityError("controlled limit");
    if (m_uri == "odd-chain" || m_uri == "odd-base") return {5, 3, 60, true};
    if (m_uri == "extreme") return {UINT32_MAX, UINT32_MAX, 0, true};
    return {}; // Missing/malformed input follows the probe's 1x1 fallback contract.
}
} // namespace mgfx::scene

int main() {
    try {
        boundary("empty scene", s::Scene{}, false, 0);
        testPrepared();
        testSelectionAndMeshes();
        testProbes();
        testMixed();
        std::cout << "scene payload admission checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
