// Current-source CPU integration: actual JSON/GLB -> registry -> Scene -> Animator.
// Fixtures own their bytes and expected values; no GPU, private-helper doubles or
// source-text assertions can conceal a broken decoder/consumer boundary.
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include "json.hpp"
#include "assets/DojoAssetAnalysis.h"
#include "mgfx/scene/Animator.h"
#include "mgfx/scene/EmbeddedImageStore.h"
#include "mgfx/scene/UniversalAssetLoader.h"
#include "mgfx/scene/gltf/GLTFLoader.h"

namespace {
using Json = nlohmann::json;
using namespace mgfx::scene;
namespace fs = std::filesystem;
std::string activeCase;
std::size_t assertions = 0;
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(activeCase + ": " + message);
    ++assertions;
}
void near(float actual, float expected, const char* message) {
    require(std::isfinite(actual) && std::abs(actual - expected) < 1e-5f, message);
}
struct Fixture {
    Json doc = {{"asset", {{"version", "2.0"}}}, {"scene", 0},
        {"scenes", {{{"nodes", {0}}}}}, {"nodes", {{{"mesh", 0}}}},
        {"meshes", {{{"primitives", {{{"attributes", Json::object()}, {"mode", 4}}}}}}},
        {"accessors", Json::array()}, {"bufferViews", Json::array()}};
    std::vector<std::uint8_t> bytes;

    template<class T>
    int accessor(const char* shape, int component, std::size_t width,
                 const std::vector<T>& values, bool normalized = false,
                 std::size_t stride = 0, std::size_t prefix = 0) {
        static_assert(std::endian::native == std::endian::little,
                      "fixture bytes target the supported little-endian hosts");
        require(values.size() % width == 0, "invalid fixture component count");
        while (bytes.size() % 4) bytes.push_back(0);
        const auto start = bytes.size();
        const auto count = values.size() / width;
        const auto element = sizeof(T) * width;
        const auto step = stride ? stride : element;
        bytes.resize(start + prefix + count * step, 0xa5);
        for (std::size_t i = 0; i < count; ++i)
            std::memcpy(bytes.data() + start + prefix + i * step, values.data() + i * width, element);
        const auto view = doc["bufferViews"].size();
        Json v = {{"buffer", 0}, {"byteOffset", start}, {"byteLength", prefix + count * step}};
        if (stride) v["byteStride"] = stride;
        doc["bufferViews"].push_back(v);
        const auto id = static_cast<int>(doc["accessors"].size());
        doc["accessors"].push_back({{"bufferView", view}, {"byteOffset", prefix}, {"type", shape},
            {"componentType", component}, {"count", count}, {"normalized", normalized}});
        return id;
    }
    Json& primitive() { return doc["meshes"][0]["primitives"][0]; }
    int position() const { return doc["meshes"][0]["primitives"][0]["attributes"]["POSITION"]; }
    Fixture() {
        const auto pos = accessor<float>("VEC3", 5126, 3, {0,0,0, 1,0,0, 0,1,0}, false, 20, 4);
        const auto idx = accessor<std::uint16_t>("SCALAR", 5123, 1, {0,1,2});
        primitive()["attributes"]["POSITION"] = pos;
        primitive()["indices"] = idx;
    }
    fs::path write(const fs::path& root, const std::string& name, bool glb = false) const {
        Json data = doc;
        const auto path = root / (name + (glb ? ".glb" : ".gltf"));
        data["buffers"] = {{{"byteLength", bytes.size()}}};
        if (!glb) {
            data["buffers"][0]["uri"] = name + ".bin";
            std::ofstream bin(root / (name + ".bin"), std::ios::binary);
            bin.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            std::ofstream json(path); json << data.dump();
            require(bin.good() && json.good(), "fixture write failed");
        } else {
            auto text = data.dump(); while (text.size() % 4) text.push_back(' ');
            auto buffer = bytes; while (buffer.size() % 4) buffer.push_back(0);
            std::ofstream file(path, std::ios::binary);
            const auto word = [&](std::uint32_t value) { file.write(reinterpret_cast<const char*>(&value), 4); };
            word(0x46546c67); word(2); word(static_cast<std::uint32_t>(28 + text.size() + buffer.size()));
            word(static_cast<std::uint32_t>(text.size())); word(0x4e4f534a);
            file.write(text.data(), static_cast<std::streamsize>(text.size()));
            word(static_cast<std::uint32_t>(buffer.size())); word(0x004e4942);
            file.write(reinterpret_cast<const char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
            require(file.good(), "GLB fixture write failed");
        }
        return path;
    }
    void animation(const std::vector<float>& times, const std::vector<float>& values,
                   const char* interpolation = "LINEAR", const char* shape = "VEC3") {
        const int input = accessor<float>("SCALAR", 5126, 1, times);
        const int output = accessor<float>(shape, 5126, std::string(shape) == "VEC4" ? 4 : 3, values);
        doc["animations"] = {{{"samplers", {{{"input", input}, {"output", output},
            {"interpolation", interpolation}}}}, {"channels", {{{"sampler", 0},
            {"target", {{"node", 0}, {"path", "translation"}}}}}}}};
    }
};
struct OwnedOutcome {
    FormatLoadOutcome value;
    ~OwnedOutcome() {
        for (const auto& texture : value.scene.textures)
            EmbeddedImageStore::instance().release(texture.uri);
    }
};
void rejected(UniversalAssetLoader& loader, Fixture& fixture, const fs::path& root,
              const char* name, const char* diagnostic, bool uncached = false,
              bool glb = false, bool beforeNodes = false) {
    activeCase = name;
    const auto path = fixture.write(root, name, glb);
    const auto entries = EmbeddedImageStore::instance().entryCount();
    const auto bytes = EmbeddedImageStore::instance().totalBytes();
    OwnedOutcome result{uncached ? loader.loadAssetUncached(path.string())
                                : loader.loadAsset(path.string())};
    require(!result.value.success, "invalid input was admitted");
    require(loader.cacheSize() == 0, "failed glTF entered the scene cache");
    bool explains = false;
    for (const auto& d : result.value.diagnostics)
        explains |= d.message.find(diagnostic) != std::string::npos;
    require(explains, "failure lacked the expected diagnostic");
    if (beforeNodes) require(result.value.scene.nodes.empty() && result.value.scene.rootNodes.empty() &&
        result.value.scene.meshes.empty() && result.value.scene.jointMatrices.empty(),
        "invalid hierarchy published nodes or geometry before admission");
    require(EmbeddedImageStore::instance().entryCount() == entries &&
            EmbeddedImageStore::instance().totalBytes() == bytes, "rejection leaked encoded sources");
}

void rejectedAllLoadPaths(UniversalAssetLoader& loader, Fixture& fixture, const fs::path& root,
                       const std::string& name, const char* diagnostic, bool beforeNodes = false) {
    for (bool uncached : {false, true}) for (bool glb : {false, true}) {
        const auto label = name + (uncached ? "-uncached" : "-cached") + (glb ? "-glb" : "-gltf");
        rejected(loader, fixture, root, label.c_str(), diagnostic, uncached, glb, beforeNodes);
    }
}

Fixture texturedFixture() {
    Fixture f;
    f.primitive()["attributes"]["TEXCOORD_0"]=f.accessor<float>("VEC2",5126,2,{0,0,1,0,0,1});
    f.doc["images"]={{{"uri","data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+aC1kAAAAASUVORK5CYII="}}};
    f.doc["textures"]={{{"source",0}}};
    f.doc["materials"]={{{"pbrMetallicRoughness",{{"baseColorTexture",{{"index",0}}}}}}};
    f.primitive()["material"]=0;
    return f;
}

void defaultMaterialAdmission(UniversalAssetLoader& loader, const fs::path& root) {
    // Test actual loader output, then the product's drawable-bounds consumer.
    // The mixed fixture intentionally places the authored material between
    // two defaulted primitives to catch accidental cache/index aliasing.
    for (bool glb : {false, true}) for (bool uncached : {false, true}) {
        for (int fixtureKind : {0, 1, 2}) {
            Fixture fixture;
            if (fixtureKind == 1) {
                fixture.doc["meshes"][0]["primitives"].push_back(fixture.primitive());
            } else if (fixtureKind == 2) {
                auto authored = fixture.primitive();
                authored["material"] = 0;
                fixture.doc["materials"] = {{{"pbrMetallicRoughness", {
                    {"baseColorFactor", {0.25, 0.5, 0.75, 1.0}},
                    {"metallicFactor", 0.2}, {"roughnessFactor", 0.4}}}}};
                fixture.doc["meshes"][0]["primitives"].push_back(authored);
                fixture.doc["meshes"][0]["primitives"].push_back(fixture.primitive());
            }
            activeCase = "default-material-" + std::to_string(fixtureKind) +
                (uncached ? "-uncached" : "-cached") + (glb ? "-glb" : "-gltf");
            const auto path = fixture.write(root, activeCase, glb);
            OwnedOutcome result{uncached ? loader.loadAssetUncached(path.string())
                                         : loader.loadAsset(path.string())};
            require(result.value.success, "material-less primitive rejected");
            const auto& scene = result.value.scene;
            const std::size_t count = fixtureKind == 0 ? 1 : fixtureKind == 1 ? 2 : 3;
            require(scene.objects.size() == count && scene.materials.size() == (fixtureKind == 2 ? 2u : 1u),
                    "material fallback object or material count changed");
            const auto fallbackIndex = scene.objects[0].material;
            require(fallbackIndex >= 0 && static_cast<std::size_t>(fallbackIndex) < scene.materials.size(),
                    "default material is not a valid scene index");
            const auto& fallback = scene.materials[static_cast<std::size_t>(fallbackIndex)];
            require(fallback.baseColorFactor == mgfx::math::vec4(1.0f) &&
                    fallback.metallicFactor == 1.0f && fallback.roughnessFactor == 1.0f &&
                    fallback.emissiveFactor == mgfx::math::vec3(0.0f) &&
                    fallback.alphaMode == AlphaMode::Opaque && !fallback.doubleSided && !fallback.unlit &&
                    fallback.baseColor == kNoTexture && fallback.metallicRoughness == kNoTexture &&
                    fallback.normal == kNoTexture && fallback.occlusion == kNoTexture &&
                    fallback.emissive == kNoTexture, "default material factors or flags changed");
            for (std::size_t i = 0; i < count; ++i) {
                const auto& object = scene.objects[i];
                if (fixtureKind == 2 && i == 1) {
                    require(object.sourceMaterialIndex == 0 && object.material != fallbackIndex &&
                            object.material >= 0 && static_cast<std::size_t>(object.material) < scene.materials.size(),
                            "authored material lost its identity");
                    const auto& material = scene.materials[static_cast<std::size_t>(object.material)];
                    require(material.baseColorFactor == mgfx::math::vec4(0.25f, 0.5f, 0.75f, 1.0f),
                            "authored base color changed");
                    near(material.metallicFactor, 0.2f, "authored metallic factor changed");
                    near(material.roughnessFactor, 0.4f, "authored roughness factor changed");
                } else {
                    require(object.sourceMaterialIndex == -1 && object.material == fallbackIndex,
                            "absent materials lost provenance or shared fallback identity");
                }
            }
            const auto summary = mdojo::summarizeCpuScene(path.string(), scene);
            require(summary.hasBounds && summary.aabbMin == mgfx::math::vec3(0.0f) &&
                    summary.aabbMax == mgfx::math::vec3(1.0f, 1.0f, 0.0f) &&
                    mdojo::classifyCpuAssetReadiness(true, true, summary) == mdojo::AssetReadiness::Renderable,
                    "defaulted primitive did not reach drawable CPU bounds");
            if (!uncached) {
                require(loader.cacheSize() == 1, "valid scene not cached");
                OwnedOutcome cached{loader.loadAsset(path.string())};
                require(cached.value.success && cached.value.scene.objects.size() == count &&
                        cached.value.scene.objects[0].material == fallbackIndex &&
                        cached.value.scene.objects[0].sourceMaterialIndex == -1,
                        "cached scene lost default material identity");
                loader.invalidate(path.string());
                require(loader.cacheSize() == 0, "fixture cache was not cleared");
            }
        }
    }
}

void materialTextureAdmission(UniversalAssetLoader& loader, const fs::path& root) {
    // Safe pre-fix regression first: the loader silently substituted default
    // sampling for this authored, nonexistent sampler. Bad texture/image IDs
    // below must only run after that boundary is repaired.
    Fixture f=texturedFixture(); f.doc["textures"][0]["sampler"]=99;
    rejectedAllLoadPaths(loader,f,root,"texture-missing-sampler","sampler index is out of range");
    for (int id : {-2,std::numeric_limits<int>::max()}) {
        f=texturedFixture(); f.primitive()["material"]=id;
        rejectedAllLoadPaths(loader,f,root,"material-reference-"+std::to_string(id),"material index is out of range");
        f=texturedFixture(); f.doc["textures"][0]["sampler"]=id;
        rejectedAllLoadPaths(loader,f,root,"sampler-reference-"+std::to_string(id),"sampler index is out of range");
    }
    for (int id : {-2,-1,99,std::numeric_limits<int>::max()}) {
        f=texturedFixture(); f.doc["textures"][0]["source"]=id;
        rejectedAllLoadPaths(loader,f,root,"image-reference-"+std::to_string(id),"image source index is out of range");
    }
    for (const char* slot : {"baseColorTexture","metallicRoughnessTexture","normalTexture","occlusionTexture","emissiveTexture"}) {
        for (int id : {-2,99,std::numeric_limits<int>::max()}) {
            f=texturedFixture(); const std::string name=slot;
            auto& material=f.doc["materials"][0];
            if (name=="baseColorTexture" || name=="metallicRoughnessTexture")
                material["pbrMetallicRoughness"][slot]={{"index",id}};
            else material[slot]={{"index",id}};
            rejectedAllLoadPaths(loader,f,root,name+"-reference-"+std::to_string(id),"texture index is out of range");
        }
    }
    for (const char* field : {"magFilter","minFilter","wrapS","wrapT"}) {
        for (int value : {-2,99}) {
            f=texturedFixture(); f.doc["samplers"]={{{field,value}}}; f.doc["textures"][0]["sampler"]=0;
            rejectedAllLoadPaths(loader,f,root,std::string("sampler-")+field+"-"+std::to_string(value),"unsupported sampler");
        }
    }
    std::size_t extensionCase=0;
    for (Json index : {Json(-2),Json(-1),Json(99),Json(std::numeric_limits<int>::max()),Json(1.5),Json(1e100),Json("0")}) {
        f=texturedFixture(); f.doc["materials"][0]["extensions"]["KHR_materials_transmission"]["transmissionTexture"]={{"index",index}};
        const char* diagnostic=index.is_number_integer() && index.get<int>()>=0 ? "texture index is out of range" : "extension texture requires a nonnegative integer index";
        rejectedAllLoadPaths(loader,f,root,"extension-texture-index-"+std::to_string(extensionCase++),diagnostic);
    }
    // TinyGLTF discards empty extension objects; keep this authored texture
    // object present in its parsed metadata while deliberately omitting index.
    f=texturedFixture(); f.doc["materials"][0]["extensions"]["KHR_materials_transmission"]["transmissionTexture"]={{"texCoord",0}};
    rejectedAllLoadPaths(loader,f,root,"extension-texture-missing-index","extension texture requires a nonnegative integer index");
}

void materialTextureIntent(UniversalAssetLoader& loader, const fs::path& root) {
    const std::array<int,7> minFilters{-1,9728,9729,9984,9985,9986,9987};
    const std::array<TextureSource::Filter,7> expectedMin{TextureSource::Filter::Linear,
        TextureSource::Filter::Nearest,TextureSource::Filter::Linear,TextureSource::Filter::Nearest,
        TextureSource::Filter::Linear,TextureSource::Filter::Nearest,TextureSource::Filter::Linear};
    const std::array<int,3> wraps{10497,33071,33648};
    const std::array<TextureSource::Wrap,3> expectedWrap{TextureSource::Wrap::Repeat,
        TextureSource::Wrap::ClampToEdge,TextureSource::Wrap::MirrorRepeat};
    for (bool glb : {false,true}) for (std::size_t i=0; i<minFilters.size(); ++i) {
        Fixture f=texturedFixture();
        f.doc["samplers"]={{{"minFilter",minFilters[i]},{"magFilter",i%2?9728:9729},
            {"wrapS",wraps[i%3]},{"wrapT",wraps[(i+1)%3]}}}; f.doc["textures"][0]["sampler"]=0;
        f.doc["materials"][0]["emissiveTexture"]={{"index",0}};
        f.doc["materials"][0]["pbrMetallicRoughness"]["metallicRoughnessTexture"]={{"index",0}};
        f.doc["materials"][0]["normalTexture"]={{"index",0}};
        f.doc["materials"][0]["extensions"]["KHR_materials_transmission"]["transmissionTexture"]={{"index",0.0}};
        activeCase="valid-sampler-"+std::to_string(i)+(glb?"-glb":"-gltf");
        OwnedOutcome result{loader.loadAssetUncached(f.write(root,activeCase,glb).string())};
        require(result.value.success,"supported sampler rejected"); const auto& scene=result.value.scene;
        require(scene.textures.size()==3,"texture role cache population changed");
        const auto& mat=scene.materials.at(0);
        require(mat.baseColor==mat.emissive && mat.baseColor!=mat.metallicRoughness &&
            mat.normal!=mat.baseColor && mat.normal!=mat.metallicRoughness,"role/sRGB cache alias changed");
        require(mat.transmissionTex==mat.metallicRoughness,"integral real extension index lost scalar cache identity");
        require(scene.textures.at(mat.baseColor).sRGB && scene.textures.at(mat.baseColor).role==TextureSource::Role::Color,
            "color source intent lost");
        require(!scene.textures.at(mat.normal).sRGB && scene.textures.at(mat.normal).role==TextureSource::Role::Normal &&
            !scene.textures.at(mat.metallicRoughness).sRGB && scene.textures.at(mat.metallicRoughness).role==TextureSource::Role::ScalarData,
            "scalar/normal intent aliased");
        // TinyGLTF decodes data URIs; the existing handoff packs little-endian
        // dimensions followed by RGBA. This authored PNG is one opaque white pixel.
        const std::array<std::uint8_t,12> expectedImage{1,0,0,0,1,0,0,0,255,255,255,255};
        const std::uint8_t* first=nullptr; std::size_t firstSize=0; std::string mime;
        require(EmbeddedImageStore::instance().retrieve(scene.textures[0].uri,&first,&firstSize,&mime) &&
            mime=="image/x-mgfx-raw-rgba" && firstSize==expectedImage.size() &&
            std::memcmp(first,expectedImage.data(),firstSize)==0,"authored image dimensions/pixels were lost");
        for (const auto& texture:scene.textures) {
            require(texture.min==expectedMin[i] && texture.mag==(i%2?TextureSource::Filter::Nearest:TextureSource::Filter::Linear),
                "supported filter mapping changed");
            require(texture.wrapU==expectedWrap[i%3] && texture.wrapV==expectedWrap[(i+1)%3],"supported wrap mapping changed");
            const std::uint8_t* data=nullptr; std::size_t size=0;
            require(EmbeddedImageStore::instance().retrieve(texture.uri,&data,&size) && size==firstSize &&
                std::memcmp(data,first,size)==0,"role-specific source bytes changed");
        }
    }
    for (bool explicitSampler : {false,true}) {
        Fixture f=texturedFixture(); if (explicitSampler) {
            f.doc["samplers"]={Json::object()}; f.doc["textures"][0]["sampler"]=0;
        }
        activeCase=explicitSampler?"default-empty-sampler":"default-missing-sampler";
        OwnedOutcome result{loader.loadAssetUncached(f.write(root,activeCase).string())};
        require(result.value.success,"absent sampler defaults rejected"); const auto& t=result.value.scene.textures.at(0);
        require(t.wrapU==TextureSource::Wrap::Repeat && t.wrapV==TextureSource::Wrap::Repeat &&
            t.min==TextureSource::Filter::Linear && t.mag==TextureSource::Filter::Linear,"absent sampler defaults changed");
    }
    Fixture f=texturedFixture(); f.doc["materials"][0]["pbrMetallicRoughness"].erase("baseColorTexture");
    activeCase="default-missing-texture-slot";
    OwnedOutcome result{loader.loadAssetUncached(f.write(root,activeCase).string())};
    require(result.value.success && result.value.scene.textures.empty(),"absent texture slot became consumed");
}

void materialTextureRollback(UniversalAssetLoader& loader, const fs::path& root) {
    for (bool uncached : {false,true}) for (bool glb : {false,true}) {
        Fixture f=texturedFixture(); f.doc["materials"].push_back({{"pbrMetallicRoughness",{{"baseColorTexture",{{"index",99}}}}}});
        auto bad=f.primitive(); bad["material"]=1; f.doc["meshes"][0]["primitives"].push_back(bad);
        activeCase=std::string("material-texture-rollback")+(uncached?"-uncached":"-cached")+(glb?"-glb":"-gltf");
        const auto path=f.write(root,activeCase,glb);
        const auto entries=EmbeddedImageStore::instance().entryCount(); const auto bytes=EmbeddedImageStore::instance().totalBytes();
        OwnedOutcome result{uncached?loader.loadAssetUncached(path.string()):loader.loadAsset(path.string())};
        require(!result.value.success && !result.value.scene.textures.empty(),"fixture did not publish before material rejection");
        require(loader.cacheSize()==0,"malformed material entered scene cache");
        bool explains=false; for (const auto& d:result.value.diagnostics) explains|=d.message.find("texture index is out of range")!=std::string::npos;
        require(explains,"material rejection lost diagnostic");
        require(EmbeddedImageStore::instance().entryCount()==entries && EmbeddedImageStore::instance().totalBytes()==bytes,
            "material rejection leaked sources before outcome destruction");
    }
}

Fixture hierarchyChain(std::size_t depth) {
    Fixture f; f.doc["nodes"]=Json::array();
    for (std::size_t i=0; i<depth; ++i) {
        Json node={{"translation",{1,0,0}}};
        if (i+1<depth) node["children"]={i+1};
        else node["mesh"]=0;
        f.doc["nodes"].push_back(std::move(node));
    }
    return f;
}

void nodeMeshReferenceAdmission(UniversalAssetLoader& loader, const fs::path& root) {
    for (bool glb : {false, true}) for (bool uncached : {false, true}) {
        // A meshless parent is legal; only the selected child produces a draw.
        Fixture valid;
        valid.doc["nodes"] = {{{"children", {1}}}, {{"mesh", 0}}, {{"mesh", 0}}};
        activeCase = std::string("node-mesh-valid") + (uncached ? "-uncached" : "-cached") +
                     (glb ? "-glb" : "-gltf");
        const auto path = valid.write(root, activeCase, glb);
        OwnedOutcome accepted{uncached ? loader.loadAssetUncached(path.string())
                                       : loader.loadAsset(path.string())};
        require(accepted.value.success && accepted.value.scene.nodes.size() == 3 &&
                accepted.value.scene.objects.size() == 1 &&
                accepted.value.scene.objects[0].sourceNodeIndex == 1 &&
                accepted.value.scene.objects[0].sourceMeshIndex == 0,
                "valid selected or unselected node mesh changed draw selection");
        if (!uncached) {
            require(loader.cacheSize() == 1, "valid node scene not cached");
            loader.invalidate(path.string());
        }
        require(loader.cacheSize() == 0, "node fixture cache was not cleared");

        for (int mesh : {-2, 1, std::numeric_limits<int>::max()}) {
            for (int scenario : {0, 1, 2}) {
                Fixture invalid;
                int badNode = 0;
                if (scenario == 0) {
                    invalid.doc["nodes"][0]["mesh"] = mesh;
                } else {
                    badNode = 1;
                    invalid.doc["nodes"].push_back({{"mesh", mesh}});
                    // Scenario 1 visits both roots; scenario 2 keeps the bad
                    // node outside the selected scene but in the retained forest.
                    if (scenario == 1) invalid.doc["scenes"][0]["nodes"] = {0, 1};
                }
                activeCase = "node-mesh-invalid-" + std::to_string(scenario) + "-" +
                    std::to_string(mesh) + (uncached ? "-uncached" : "-cached") +
                    (glb ? "-glb" : "-gltf");
                const auto invalidPath = invalid.write(root, activeCase, glb);
                const auto entries = EmbeddedImageStore::instance().entryCount();
                const auto bytes = EmbeddedImageStore::instance().totalBytes();
                OwnedOutcome rejected{uncached ? loader.loadAssetUncached(invalidPath.string())
                                                : loader.loadAsset(invalidPath.string())};
                require(!rejected.value.success && loader.cacheSize() == 0,
                        "invalid node mesh produced a successful or cached scene");
                const auto diagnostic = "glTF node[" + std::to_string(badNode) +
                                        "]: mesh reference is out of range";
                bool explains = false;
                for (const auto& d : rejected.value.diagnostics)
                    explains |= d.message.find(diagnostic) != std::string::npos;
                require(explains, "node mesh failure lacked node-indexed diagnostic");
                require(rejected.value.scene.objects.empty() && rejected.value.scene.meshes.empty(),
                        "invalid mesh published partial drawable geometry");
                require(EmbeddedImageStore::instance().entryCount() == entries &&
                        EmbeddedImageStore::instance().totalBytes() == bytes,
                        "node mesh failure leaked embedded sources");
            }
        }
    }
}

void hierarchyAdmission(UniversalAssetLoader& loader, const fs::path& root) {
    // The first regression is safe on the old loader: a missing child was
    // silently skipped. It fails before the potentially cyclic fixtures run.
    for (int id : {99,-1}) {
        Fixture f; f.doc["nodes"][0]["children"]={id};
        rejectedAllLoadPaths(loader,f,root,"hierarchy-child-"+std::to_string(id),"child index is out of range",true);
        f=Fixture{}; f.doc["scenes"][0]["nodes"]={id};
        rejectedAllLoadPaths(loader,f,root,"hierarchy-root-"+std::to_string(id),"root index is out of range",true);
    }
    Fixture f; f.doc["nodes"][0]["children"]={0};
    rejectedAllLoadPaths(loader,f,root,"hierarchy-self-cycle","node cycle",true);
    f=Fixture{}; f.doc["nodes"][0]["children"]={1};
    f.doc["nodes"].push_back({{"children",{0}}});
    rejectedAllLoadPaths(loader,f,root,"hierarchy-two-node-cycle","node cycle",true);
    f=Fixture{}; f.doc["nodes"].push_back({{"children",{2}}});
    f.doc["nodes"].push_back({{"children",{1}}});
    rejectedAllLoadPaths(loader,f,root,"hierarchy-unselected-cycle","node cycle",true);
    f=Fixture{}; f.doc["nodes"][0]["children"]={1,1}; f.doc["nodes"].push_back(Json::object());
    rejectedAllLoadPaths(loader,f,root,"hierarchy-duplicate-child","duplicate child",true);
    f=Fixture{}; f.doc["nodes"][0]["children"]={2};
    f.doc["nodes"].push_back({{"children",{2}}}); f.doc["nodes"].push_back(Json::object());
    rejectedAllLoadPaths(loader,f,root,"hierarchy-multiple-parents","multiple parents",true);
    f=Fixture{}; f.doc["scenes"][0]["nodes"]={0,0};
    rejectedAllLoadPaths(loader,f,root,"hierarchy-duplicate-root","duplicate scene root",true);
    f=Fixture{}; f.doc["nodes"][0]["children"]={1}; f.doc["nodes"].push_back(Json::object());
    f.doc["scenes"][0]["nodes"]={1};
    rejectedAllLoadPaths(loader,f,root,"hierarchy-root-as-child","root has a parent",true);
    f=hierarchyChain(257);
    rejectedAllLoadPaths(loader,f,root,"hierarchy-depth-over-cap","exceeds maximum depth",true);
    // Depth admission covers retained but unselected branches as well.
    f.doc["nodes"].push_back({{"mesh",0}}); f.doc["scenes"][0]["nodes"]={257};
    rejectedAllLoadPaths(loader,f,root,"hierarchy-unselected-depth-over-cap","exceeds maximum depth",true);
}

void validHierarchyConsumers(UniversalAssetLoader& loader, const fs::path& root) {
    for (bool glb : {false,true}) {
        Fixture f;
        f.doc["nodes"]={{{"children",{1}},{"translation",{2,0,0}},{"scale",{2,3,1}}},
            {{"mesh",0},{"translation",{1,1,0}}}, {{"mesh",0},{"translation",{10,0,0}}},
            {{"children",{4}},{"translation",{99,0,0}}}, {{"mesh",0},{"translation",{2,0,0}}}};
        f.doc["scenes"][0]["nodes"]={2,0};
        // A root shared between distinct scenes is valid, not a duplicate
        // selected root; unselected nodes remain retained but emit no objects.
        f.doc["scenes"].push_back({{"nodes",{0}}});
        f.animation({0,1},{1,1,0,3,2,0}); f.doc["animations"][0]["channels"][0]["target"]["node"]=1;
        activeCase=glb?"valid-hierarchy-glb":"valid-hierarchy-gltf";
        OwnedOutcome result{loader.loadAssetUncached(f.write(root,activeCase,glb).string())};
        require(result.value.success,"valid forest rejected"); auto& scene=result.value.scene;
        require(scene.nodes.size()==5 && scene.objects.size()==2,"unselected hierarchy changed object population");
        require(scene.rootNodes==std::vector<int>({2,0}),"selected root order changed");
        require(scene.nodes[0].parent==-1 && scene.nodes[1].parent==0 && scene.nodes[2].parent==-1 &&
            scene.nodes[3].parent==-1 && scene.nodes[4].parent==3,"admitted parent ownership changed");
        require(scene.objects[0].sourceNodeIndex==2 && scene.objects[1].sourceNodeIndex==1,"object/source order changed");
        near(scene.objects[0].transform[3].x,10,"first root transform changed");
        near(scene.objects[1].transform[3].x,4,"parent/child transform multiplication order changed");
        near(scene.objects[1].transform[3].y,3,"scaled child translation changed");
        Animator::evaluate(scene,0,0.5f);
        near(scene.nodes[1].globalTransform[3].x,6,"animated child ignored admitted hierarchy");
        near(scene.nodes[1].globalTransform[3].y,4.5f,"animated scaled child translation changed");

        Fixture deep=hierarchyChain(256); deep.animation({0},{2,0,0},"STEP");
        activeCase=glb?"hierarchy-at-cap-glb":"hierarchy-at-cap-gltf";
        OwnedOutcome limit{loader.loadAssetUncached(deep.write(root,activeCase,glb).string())};
        require(limit.value.success && limit.value.scene.nodes.size()==256,"documented hierarchy depth cap rejected");
        near(limit.value.scene.objects.at(0).transform[3].x,256,"deep object transform changed");
        Animator::evaluate(limit.value.scene,0,9);
        near(limit.value.scene.nodes.back().globalTransform[3].x,257,"deep Animator traversal changed");
    }
}

void primitiveSemanticAdmission(UniversalAssetLoader& loader, const fs::path& root) {
    // Byte-valid attributes with the wrong population must not become padded
    // or truncated authored data. Pair both skin streams for count cases.
    for (const char* semantic : {"NORMAL", "TEXCOORD_0", "TANGENT", "COLOR_0", "JOINTS_0", "WEIGHTS_0"}) {
        const std::string name = semantic;
        const auto width = name == "TEXCOORD_0" ? 2u : name == "NORMAL" ? 3u : 4u;
        const char* shape = width == 2 ? "VEC2" : width == 3 ? "VEC3" : "VEC4";
        for (const auto count : {2u, 4u}) {
            Fixture f;
            if (name == "JOINTS_0") {
                f.primitive()["attributes"][semantic] = f.accessor<std::uint8_t>(shape,5121,width,
                    std::vector<std::uint8_t>(count * width,0));
                f.primitive()["attributes"]["WEIGHTS_0"] = f.accessor<float>("VEC4",5126,4,
                    {1,0,0,0, 1,0,0,0, 1,0,0,0});
            } else {
                f.primitive()["attributes"][semantic] = f.accessor<float>(shape,5126,width,
                    std::vector<float>(count * width,1));
                if (name == "WEIGHTS_0") f.primitive()["attributes"]["JOINTS_0"] =
                    f.accessor<std::uint8_t>("VEC4",5121,4,std::vector<std::uint8_t>(12,0));
            }
            rejectedAllLoadPaths(loader,f,root,name+(count==2?"-short":"-long"),"count must match POSITION");
        }
    }
    for (const char* semantic : {"POSITION", "NORMAL", "TEXCOORD_0", "TANGENT", "COLOR_0", "JOINTS_0", "WEIGHTS_0"}) {
        for (int id : {-1,-2}) {
            Fixture f; f.primitive()["attributes"][semantic] = id;
            rejectedAllLoadPaths(loader,f,root,std::string(semantic)+"-negative-"+std::to_string(-id),"out of range");
        }
    }
    for (bool joints : {false,true}) {
        Fixture f;
        if (joints) f.primitive()["attributes"]["JOINTS_0"] =
            f.accessor<std::uint8_t>("VEC4",5121,4,std::vector<std::uint8_t>(12,0));
        else f.primitive()["attributes"]["WEIGHTS_0"] =
            f.accessor<float>("VEC4",5126,4,{1,0,0,0, 1,0,0,0, 1,0,0,0});
        rejectedAllLoadPaths(loader,f,root,joints?"joints-without-weights":"weights-without-joints","must appear together");
    }
    for (const auto index : {3u,std::numeric_limits<std::uint32_t>::max()}) {
        Fixture f; f.primitive()["indices"] = f.accessor<std::uint32_t>("SCALAR",5125,1,{0,1,index});
        rejectedAllLoadPaths(loader,f,root,"index-range-"+std::to_string(index),"index exceeds POSITION count");
    }
    Fixture f; f.primitive()["indices"] = -2;
    rejectedAllLoadPaths(loader,f,root,"negative-index-accessor","out of range");
    for (const auto count : {1u,2u,4u}) {
        f=Fixture{}; f.primitive()["indices"] = f.accessor<std::uint16_t>("SCALAR",5123,1,
            std::vector<std::uint16_t>(count,0));
        rejectedAllLoadPaths(loader,f,root,"incomplete-triangles-"+std::to_string(count),"multiple of three");
    }
    f=Fixture{}; f.primitive().erase("indices");
    f.primitive()["attributes"]["POSITION"] = f.accessor<float>("VEC3",5126,3,{0,0,0,1,0,0,0,1,0,1,1,0});
    rejectedAllLoadPaths(loader,f,root,"incomplete-nonindexed-triangles","multiple of three");
}

void primitiveTopologyAndDefaults(UniversalAssetLoader& loader, const fs::path& root) {
    for (bool glb : {false,true}) for (const int mode : {4,5,6}) {
        Fixture f; f.primitive()["mode"]=mode;
        if (mode == 4) f.primitive().erase("indices");
        else {
            f.primitive()["attributes"]["POSITION"] = f.accessor<float>("VEC3",5126,3,{0,0,0,1,0,0,0,1,0,1,1,0});
            f.primitive()["indices"] = f.accessor<std::uint16_t>("SCALAR",5123,1,{0,1,2,3});
        }
        activeCase="valid-topology-"+std::to_string(mode)+(glb?"-glb":"-gltf");
        OwnedOutcome result{loader.loadAssetUncached(f.write(root,activeCase,glb).string())};
        require(result.value.success,"valid triangle topology rejected");
        const auto& mesh=result.value.scene.meshes.at(0);
        const std::vector<std::uint32_t> expected = mode==4 ? std::vector<std::uint32_t>{0,1,2} :
            mode==5 ? std::vector<std::uint32_t>{0,1,2,1,3,2} : std::vector<std::uint32_t>{0,1,2,0,2,3};
        require(mesh.indices==expected,"triangle conversion changed");
        near(mesh.vertices.at(1).position.x,1,"authored position changed");
        require(!mesh.sourceHasUv0 && !mesh.sourceHasColors && !mesh.sourceHasTangents,"absent attributes became authored");
        near(mesh.vertices.at(0).uv.x,0,"missing UV default changed");
        near(mesh.vertices.at(0).color.a,1,"missing color default changed");
        near(mesh.vertices.at(0).weights.x,0,"missing weights default changed");
    }
    for (bool glb : {false,true}) {
        Fixture authored;
        authored.primitive()["attributes"]["NORMAL"] = authored.accessor<float>("VEC3",5126,3,{0,0,1,0,0,1,0,0,1});
        authored.primitive()["attributes"]["TANGENT"] = authored.accessor<float>("VEC4",5126,4,{1,0,0,-1,1,0,0,-1,1,0,0,-1});
        activeCase=glb?"matching-authored-frame-glb":"matching-authored-frame-gltf";
        OwnedOutcome result{loader.loadAssetUncached(authored.write(root,activeCase,glb).string())};
        require(result.value.success,"matching authored frame rejected");
        const auto& mesh=result.value.scene.meshes.at(0);
        require(mesh.sourceHasNormals && mesh.sourceHasTangents,"authored frame provenance lost");
        for (const auto& vertex : mesh.vertices) {
            near(vertex.normal.z,1,"authored normal changed");
            near(vertex.tangent.x,1,"authored tangent changed");
            near(vertex.tangent.w,-1,"authored tangent handedness changed");
        }
    }
    Fixture f; auto line=f.primitive(); line["mode"]=1;
    // Byte-valid line indices are irrelevant to triangle geometry; the
    // established unsupported-topology policy must still drop this primitive.
    line["indices"]=f.accessor<std::uint32_t>("SCALAR",5125,1,{0,1,99});
    f.doc["meshes"][0]["primitives"].push_back(line);
    activeCase="unsupported-lines-still-skipped";
    OwnedOutcome result{loader.loadAssetUncached(f.write(root,activeCase).string())};
    require(result.value.success && result.value.scene.meshes.size()==1,"unsupported topology skip changed");
}

void primitiveRejectionRollback(UniversalAssetLoader& loader, const fs::path& root) {
    for (bool uncached : {false,true}) for (bool glb : {false,true}) {
        Fixture f;
        f.primitive()["attributes"]["TEXCOORD_0"] = f.accessor<float>("VEC2",5126,2,{0,0,1,0,0,1});
        f.doc["images"]={{{"uri","data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+aC1kAAAAASUVORK5CYII="}}};
        f.doc["textures"]={{{"source",0}}};
        f.doc["materials"]={{{"pbrMetallicRoughness",{{"baseColorTexture",{{"index",0}}}}}}};
        f.primitive()["material"]=0;
        auto bad=f.primitive(); bad["indices"]=f.accessor<std::uint32_t>("SCALAR",5125,1,{0,1,3});
        f.doc["meshes"][0]["primitives"].push_back(bad);
        activeCase=std::string("primitive-index-source-rollback")+(uncached?"-uncached":"-cached")+(glb?"-glb":"-gltf");
        const auto path=f.write(root,activeCase,glb);
        const auto entries=EmbeddedImageStore::instance().entryCount(); const auto bytes=EmbeddedImageStore::instance().totalBytes();
        OwnedOutcome result{uncached?loader.loadAssetUncached(path.string()):loader.loadAsset(path.string())};
        require(!result.value.success && !result.value.scene.textures.empty(),"fixture did not publish texture before rejection");
        require(loader.cacheSize()==0,"failed primitive entered cache");
        bool explains=false; for (const auto& d:result.value.diagnostics) explains|=d.message.find("index exceeds POSITION count")!=std::string::npos;
        require(explains,"primitive failure lost diagnostic");
        require(EmbeddedImageStore::instance().entryCount()==entries && EmbeddedImageStore::instance().totalBytes()==bytes,
            "primitive rejection leaked source before outcome cleanup");
    }
}

void decodedValues(UniversalAssetLoader& loader, const fs::path& root) {
    for (const bool glb : {false, true}) {
        activeCase = glb ? "packed-glb" : "interleaved-gltf";
        Fixture f;
        const auto uv = f.accessor<std::uint16_t>("VEC2",5123,2,{65535,32768, 0,0, 65535,65535},true,8);
        const auto color = f.accessor<std::uint8_t>("VEC3",5121,3,{255,128,0, 0,255,0, 0,0,255},true,4);
        f.primitive()["attributes"]["TEXCOORD_0"] = uv;
        f.primitive()["attributes"]["COLOR_0"] = color;
        // Parser-admitted index stride policy: padding bytes must not become indices.
        f.primitive()["indices"] = f.accessor<std::uint8_t>("SCALAR",5121,1,{0,1,2},false,4);
        OwnedOutcome result{loader.loadAssetUncached(f.write(root, activeCase, glb).string())};
        require(result.value.success, "valid fixture was rejected");
        const auto& mesh = result.value.scene.meshes.at(0);
        require(mesh.indices == std::vector<std::uint32_t>({0,1,2}), "index stride was ignored");
        near(mesh.vertices.at(1).position.x, 1, "interleaved position stride/offset wrong");
        near(mesh.vertices.at(2).position.y, 1, "position component order wrong");
        near(mesh.vertices.at(0).uv.x, 1, "normalized ushort UV wrong");
        near(mesh.vertices.at(0).uv.y, 32768.0f/65535, "normalized UV fraction wrong");
        near(mesh.vertices.at(0).color.g, 128.0f/255, "normalized byte color wrong");
        near(mesh.vertices.at(0).color.a, 1, "VEC3 alpha default wrong");
    }
    activeCase = "implicit-zero-uv";
    Fixture zero;
    const auto uv = zero.doc["accessors"].size();
    zero.doc["accessors"].push_back({{"type","VEC2"},{"componentType",5126},{"count",3}});
    zero.primitive()["attributes"]["TEXCOORD_0"] = uv;
    OwnedOutcome result{loader.loadAssetUncached(zero.write(root,activeCase).string())};
    require(result.value.success, "valid zero-initialized accessor was rejected");
    near(result.value.scene.meshes.at(0).vertices.at(0).uv.x,0,"implicit-zero UV fabricated data");
}

void skinAndInstances(UniversalAssetLoader& loader, const fs::path& root) {
    activeCase = "typed-skin-matrices";
    Fixture f;
    const auto joints=f.accessor<std::uint8_t>("VEC4",5121,4,{0,1,0,0, 0,1,0,0, 0,1,0,0});
    const auto weights=f.accessor<std::uint8_t>("VEC4",5121,4,{128,127,0,0, 128,127,0,0, 128,127,0,0},true);
    f.primitive()["attributes"]["JOINTS_0"]=joints; f.primitive()["attributes"]["WEIGHTS_0"]=weights;
    const std::vector<float> matrices={2,0,0,0, 0,3,0,0, 0,0,4,0, -1,-2,-3,1,
                                      1,2,0,0, 0,1,0,0, 0,0,1,0, 5,6,7,1};
    const int binds=f.accessor<float>("MAT4",5126,16,matrices,false,80,4);
    f.doc["nodes"][0]["skin"]=0; f.doc["nodes"][0]["children"]={1,2};
    f.doc["nodes"].push_back({{"translation",{2,0,0}}}); f.doc["nodes"].push_back({{"translation",{0,3,0}}});
    f.doc["skins"]={{{"joints",{1,2}},{"inverseBindMatrices",binds}}};
    OwnedOutcome loaded{loader.loadAssetUncached(f.write(root,activeCase,true).string())};
    require(loaded.value.success, "valid skinned GLB was rejected");
    auto& scene=loaded.value.scene;
    require(scene.skins.size()==1 && scene.skins[0].inverseBindMatrices.size()==2,"matrix count wrong");
    for (std::size_t i=0;i<2;++i) for(int col=0;col<4;++col) for(int row=0;row<4;++row)
        near(scene.skins[0].inverseBindMatrices[i][col][row],matrices[i*16+col*4+row],"MAT4 order/value wrong");
    near(scene.meshes.at(0).vertices.at(0).weights.x,128.0f/255,"normalized skin weights wrong");
    require(scene.jointMatrices.size()==2,"initial joint palette missing");
    near(scene.jointMatrices[0][3].x,1,"initial pose did not use inverse binds");
    near(scene.jointMatrices[1][3].y,9,"second inverse bind/pose wrong");
    Animation move;
    AnimationSampler sampler;
    sampler.interpolation = Interpolation::Step;
    sampler.input = {0};
    sampler.output = {4,0,0};
    move.samplers.push_back(sampler);
    move.channels.push_back({0,1,TargetPath::Translation});
    scene.animations.push_back(move);
    Animator::evaluate(scene,0,9);
    near(scene.jointMatrices[0][3].x,3,"Animator did not reuse inverse binds/one-key value");
    f.doc["skins"][0].erase("inverseBindMatrices");
    OwnedOutcome absent{loader.loadAssetUncached(f.write(root,"omitted-inverse-binds").string())};
    require(absent.value.success,"omitted inverse binds rejected");
    near(absent.value.scene.skins[0].inverseBindMatrices[0][0][0],1,"omitted inverse binds not identity");
    f.doc["skins"][0]["inverseBindMatrices"]=binds; f.doc["accessors"][binds]["count"]=1;
    rejected(loader,f,root,"short-inverse-binds","fewer matrices than joints");

    for (const int type : {5120,5122}) {
        Fixture inst; activeCase = type==5120 ? "signed-byte-rotation" : "signed-short-rotation";
        const int rotation = type==5120 ? inst.accessor<std::int8_t>("VEC4",5120,4,{0,0,127,0},true) :
                                         inst.accessor<std::int16_t>("VEC4",5122,4,{0,0,32767,0},true);
        inst.doc["nodes"][0]["extensions"]["EXT_mesh_gpu_instancing"]={{"attributes",{{"ROTATION",rotation}}}};
        OwnedOutcome result{loader.loadAssetUncached(inst.write(root,activeCase).string())};
        require(result.value.success,"normalized signed rotation rejected");
        const auto& transforms=result.value.scene.objects.at(0).instanceTransforms;
        require(transforms.size()==1,"instance transform missing"); near(transforms[0][0][0],-1,"rotation not decoded");
        near(transforms[0][1][1],-1,"rotation component order wrong");
        const int translation=inst.accessor<float>("VEC3",5126,3,{0,0,0, 1,0,0});
        inst.doc["nodes"][0]["extensions"]["EXT_mesh_gpu_instancing"]["attributes"]["TRANSLATION"]=translation;
        rejected(loader,inst,root,"mismatched-instance-count","counts must match");
    }
}

void animationConsumer(UniversalAssetLoader& loader,const fs::path& root) {
    for (const char* interpolation : {"LINEAR","STEP","CUBICSPLINE"}) {
        activeCase=std::string("animation-")+interpolation;
        Fixture f;
        const bool cubic=std::string(interpolation)=="CUBICSPLINE";
        f.animation({0,1},cubic ? std::vector<float>{90,90,90, 7,8,9, 80,80,80, 70,70,70, 17,18,19, 60,60,60} :
                                 std::vector<float>{7,8,9, 17,18,19},interpolation);
        OwnedOutcome result{loader.loadAssetUncached(f.write(root,activeCase).string())};
        require(result.value.success,"valid animation rejected");
        auto& scene=result.value.scene;
        Animator::evaluate(scene,0,0); near(scene.nodes[0].globalTransform[3].x,7,"first pose was not authored value");
        Animator::evaluate(scene,0,.5f); near(scene.nodes[0].globalTransform[3].x,
            cubic?13.25f:(std::string(interpolation)=="LINEAR"?12:7),"interpolation wrong");
        Animator::evaluate(scene,0,1); near(scene.nodes[0].globalTransform[3].x,17,"STEP/final boundary wrong");
        Animator::evaluateBlended(scene,0,0,0,1,.5f); near(scene.nodes[0].globalTransform[3].x,12,"blended consumer wrong");
    }
    Fixture one; one.animation({0},{4,5,6}); activeCase="one-key-animation";
    OwnedOutcome single{loader.loadAssetUncached(one.write(root,activeCase).string())};
    require(single.value.success,"one-key animation rejected");
    for(float time:{-1.0f,0.0f,2.0f}) {
        Animator::evaluate(single.value.scene,0,time);
        near(single.value.scene.nodes[0].globalTransform[3].y,5,"one-key sampling wrong");
    }
    Fixture bad; bad.animation({0,1},{1,2,3});
    rejected(loader,bad,root,"missing-animation-values","do not match keyframes");
    bad.animation({0,0},{1,2,3,4,5,6});
    rejected(loader,bad,root,"duplicate-animation-times","strictly increasing");
    bad.animation({0,1},{1,2,3,4,5,6}); bad.doc["animations"][0]["channels"][0]["target"]["path"]="rotation";
    rejected(loader,bad,root,"wrong-animation-shape","unexpected accessor shape");
    bad.animation({0,1},{1,2,3,4,5,6}); bad.doc["animations"][0]["channels"][0]["sampler"]=9;
    rejected(loader,bad,root,"missing-channel-sampler","unavailable sampler/node");

    activeCase="step-interior-boundary";
    Fixture step; step.animation({0,1,2},{1,0,0,2,0,0,3,0,0},"STEP");
    OwnedOutcome steps{loader.loadAssetUncached(step.write(root,activeCase).string())};
    require(steps.value.success,"three-key STEP fixture rejected");
    Animator::evaluate(steps.value.scene,0,.9f); near(steps.value.scene.nodes[0].globalTransform[3].x,1,"STEP changed before key");
    Animator::evaluate(steps.value.scene,0,1); near(steps.value.scene.nodes[0].globalTransform[3].x,2,"STEP exact interior key wrong");

    for (const int type : {5120,5122}) {
        Fixture rotation; activeCase=type==5120?"animation-byte-rotation":"animation-short-rotation";
        rotation.animation({0,1},{0,0,0,1,0,0,1,0},"LINEAR","VEC4");
        const int values=type==5120 ? rotation.accessor<std::int8_t>("VEC4",5120,4,{0,0,0,127,0,0,127,0},true) :
                                     rotation.accessor<std::int16_t>("VEC4",5122,4,{0,0,0,32767,0,0,32767,0},true);
        rotation.doc["animations"][0]["samplers"][0]["output"]=values;
        rotation.doc["animations"][0]["channels"][0]["target"]["path"]="rotation";
        OwnedOutcome result{loader.loadAssetUncached(rotation.write(root,activeCase).string())};
        require(result.value.success,"normalized integer animation rejected");
        Animator::evaluate(result.value.scene,0,0); near(result.value.scene.nodes[0].globalTransform[0][0],1,"first integer rotation wrong");
        Animator::evaluate(result.value.scene,0,1); near(result.value.scene.nodes[0].globalTransform[0][0],-1,"integer animation stride wrong");
        Animator::evaluate(result.value.scene,0,.5f); near(result.value.scene.nodes[0].globalTransform[0][0],0,"integer animation slerp wrong");
    }
}

void cubicInterpolation(UniversalAssetLoader& loader, const fs::path& root) {
    activeCase="cubic-duration-and-tangents";
    Fixture translation;
    translation.animation({0,2},{0,0,0, 0,0,0, 4,0,0, 0,0,0, 8,16,24, 0,0,0},"CUBICSPLINE");
    OwnedOutcome translated{loader.loadAssetUncached(translation.write(root,activeCase,true).string())};
    require(translated.value.success,"cubic translation fixture rejected");
    auto& scene=translated.value.scene;
    Animator::evaluate(scene,0,.5f);
    near(scene.nodes[0].globalTransform[3].x,2.375f,"cubic tangents were not scaled by duration");
    near(scene.nodes[0].globalTransform[3].y,2.5f,"cubic zero-tangent curve was not smoothstep");
    near(scene.nodes[0].globalTransform[3].z,3.75f,"cubic vector components wrong");
    Animator::evaluate(scene,0,1);
    near(scene.nodes[0].globalTransform[3].x,5,"cubic middle pose wrong");
    Animator::evaluateBlended(scene,0,.5f,0,1,.5f);
    near(scene.nodes[0].globalTransform[3].x,3.6875f,"blending bypassed cubic evaluation");
    for (float time : {-1.0f,0.0f,2.0f,3.0f}) {
        Animator::evaluate(scene,0,time);
        near(scene.nodes[0].globalTransform[3].x,time<=0?0:8,"cubic endpoint/clamp changed authored value");
    }
    // Public Scene callers can bypass importer validation; endpoint evaluation
    // must still avoid publishing a nonfinite transform.
    scene.animations[0].samplers[0].output[12]=std::numeric_limits<float>::quiet_NaN();
    Animator::evaluate(scene,0,2);
    near(scene.nodes[0].globalTransform[3].x,0,"nonfinite endpoint poisoned authored pose");

    activeCase="cubic-nonuniform-segments";
    Fixture segments;
    segments.animation({0,2,5},{0,0,0, 0,0,0, 0,0,0,
        1,0,0, 2,0,0, 4,0,0, 0,0,0, 14,0,0, 0,0,0},"CUBICSPLINE");
    OwnedOutcome segmented{loader.loadAssetUncached(segments.write(root,activeCase).string())};
    require(segmented.value.success,"nonuniform cubic fixture rejected");
    Animator::evaluate(segmented.value.scene,0,1);
    near(segmented.value.scene.nodes[0].globalTransform[3].x,.75f,"first segment used wrong incoming tangent");
    Animator::evaluate(segmented.value.scene,0,2);
    near(segmented.value.scene.nodes[0].globalTransform[3].x,2,"interior cubic key changed authored value");
    Animator::evaluate(segmented.value.scene,0,3.5f);
    near(segmented.value.scene.nodes[0].globalTransform[3].x,9.5f,"later segment used wrong duration/tangents");

    activeCase="cubic-scale";
    Fixture scale;
    scale.animation({0,2},{0,0,0, 1,2,3, 0,0,0, 0,0,0, 3,4,5, 0,0,0},"CUBICSPLINE");
    scale.doc["animations"][0]["channels"][0]["target"]["path"]="scale";
    OwnedOutcome scaled{loader.loadAssetUncached(scale.write(root,activeCase).string())};
    require(scaled.value.success,"cubic scale fixture rejected");
    Animator::evaluate(scaled.value.scene,0,.5f);
    near(scaled.value.scene.nodes[0].globalTransform[0][0],1.3125f,"cubic scale x wrong");
    near(scaled.value.scene.nodes[0].globalTransform[1][1],2.3125f,"cubic scale y wrong");
    near(scaled.value.scene.nodes[0].globalTransform[2][2],3.3125f,"cubic scale z wrong");

    constexpr float halfRoot=0.7071067811865475f;
    for (const bool negativeDot : {false,true}) {
        activeCase=negativeDot?"cubic-authored-quaternion-sign":"cubic-rotation-normalization";
        Fixture rotation;
        rotation.animation({0,2},{0,0,0,0, 0,0,0,1, 0,0,negativeDot?0.0f:1.0f,0,
            0,0,0,0, 0,0,halfRoot,negativeDot?-halfRoot:halfRoot, 0,0,0,0},"CUBICSPLINE","VEC4");
        rotation.doc["animations"][0]["channels"][0]["target"]["path"]="rotation";
        OwnedOutcome result{loader.loadAssetUncached(rotation.write(root,activeCase).string())};
        require(result.value.success,"cubic rotation fixture rejected");
        Animator::evaluate(result.value.scene,0,1);
        const auto& transform=result.value.scene.nodes[0].globalTransform;
        near(transform[0][0],negativeDot?-halfRoot:1.0f/3,"cubic quaternion curve/sign wrong");
        near(transform[0][1],negativeDot?halfRoot:2*std::sqrt(2.0f)/3,"cubic rotation not normalized after sampling");
        near(transform[0][0]*transform[0][0]+transform[0][1]*transform[0][1],1,"cubic rotation distorted unit basis");
    }

    activeCase="cubic-zero-quaternion-guard";
    Fixture invalidRotation;
    invalidRotation.animation({0,2},{0,0,0,0, 0,0,0,1, 0,0,0,0,
        0,0,0,0, 0,0,0,-1, 0,0,0,0},"CUBICSPLINE","VEC4");
    invalidRotation.doc["animations"][0]["channels"][0]["target"]["path"]="rotation";
    OwnedOutcome guarded{loader.loadAssetUncached(invalidRotation.write(root,activeCase).string())};
    require(guarded.value.success,"zero-crossing fixture did not reach consumer");
    Animator::evaluate(guarded.value.scene,0,1);
    near(guarded.value.scene.nodes[0].globalTransform[0][0],1,"invalid cubic rotation did not retain authored pose");
    for (int col=0;col<4;++col) for(int row=0;row<4;++row)
        require(std::isfinite(guarded.value.scene.nodes[0].globalTransform[col][row]),"zero cubic quaternion published NaN");

    activeCase="cubic-overflow-guard";
    Fixture overflow;
    overflow.animation({0,16},{0,0,0, 0,0,0, std::numeric_limits<float>::max(),0,0,
        0,0,0, 0,0,0, 0,0,0},"CUBICSPLINE");
    OwnedOutcome bounded{loader.loadAssetUncached(overflow.write(root,activeCase).string())};
    require(bounded.value.success,"finite-tangent overflow fixture rejected before consumer");
    Animator::evaluate(bounded.value.scene,0,8);
    near(bounded.value.scene.nodes[0].globalTransform[3].x,0,"unrepresentable cubic value poisoned pose");

    activeCase="cubic-large-quaternion-normalization";
    Fixture largeRotation;
    largeRotation.animation({0,16},{0,0,0,0, 0,0,0,1, 0,0,std::numeric_limits<float>::max(),0,
        0,0,0,0, 0,0,0,1, 0,0,0,0},"CUBICSPLINE","VEC4");
    largeRotation.doc["animations"][0]["channels"][0]["target"]["path"]="rotation";
    OwnedOutcome large{loader.loadAssetUncached(largeRotation.write(root,activeCase).string())};
    require(large.value.success,"large finite quaternion-tangent fixture rejected");
    Animator::evaluate(large.value.scene,0,8);
    near(large.value.scene.nodes[0].globalTransform[0][0],-1,"cubic quaternion overflowed before normalization");
}

void invalidInputsAndRollback(UniversalAssetLoader& loader,const fs::path& root) {
    Fixture f; f.doc["accessors"][f.position()]["count"]=1000;
    rejected(loader,f,root,"truncated-position","exceeds its bufferView");
    f=Fixture{}; f.doc["accessors"][f.position()]["count"]=std::numeric_limits<std::uint64_t>::max();
    rejected(loader,f,root,"overflow-position-count","exceeds its bufferView");
    f=Fixture{}; f.doc["accessors"][f.position()]["byteOffset"]=1;
    rejected(loader,f,root,"misaligned-position","offset/stride");
    f=Fixture{}; f.primitive()["attributes"]["POSITION"]=999;
    rejected(loader,f,root,"missing-position-accessor","out of range");
    f=Fixture{}; f.doc["accessors"][f.position()]["type"]="VEC2";
    rejected(loader,f,root,"wrong-position-shape","unexpected accessor shape");
    f=Fixture{};
    const int sparseIndices=f.accessor<std::uint8_t>("SCALAR",5121,1,{0});
    const int sparseValues=f.accessor<float>("VEC3",5126,3,{1,0,0});
    f.doc["accessors"][f.position()]["sparse"]={{"count",1},
        {"indices",{{"bufferView",f.doc["accessors"][sparseIndices]["bufferView"]},{"componentType",5121}}},
        {"values",{{"bufferView",f.doc["accessors"][sparseValues]["bufferView"]}}}};
    rejected(loader,f,root,"unsupported-sparse-position","sparse accessors");
    f=Fixture{};
    f.primitive()["attributes"]["POSITION"]=f.accessor<float>("VEC3",5126,3,
        {0,0,0,1,0,0,0,std::numeric_limits<float>::quiet_NaN(),0});
    rejected(loader,f,root,"nonfinite-position","non-finite");
    // Publish an actual decoded texture from primitive 0; primitive 1 then
    // throws at consumed NORMAL shape admission. Observe cleanup BEFORE our
    // outcome destructor so fixture cleanup cannot conceal a importer leak.
    f=Fixture{};
    const int uv=f.accessor<float>("VEC2",5126,2,{0,0,1,0,0,1}); f.primitive()["attributes"]["TEXCOORD_0"]=uv;
    f.doc["images"]={{{"uri","data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+aC1kAAAAASUVORK5CYII="}}};
    f.doc["textures"]={{{"source",0}}};
    f.doc["materials"]={{{"pbrMetallicRoughness",{{"baseColorTexture",{{"index",0}}}}}}};
    f.primitive()["material"]=0;
    auto second=f.primitive(); second["attributes"]["NORMAL"]=uv;
    f.doc["meshes"][0]["primitives"].push_back(second);
    activeCase="real-gltf-source-rollback";
    const auto entries=EmbeddedImageStore::instance().entryCount(); const auto bytes=EmbeddedImageStore::instance().totalBytes();
    OwnedOutcome outcome{loader.loadAssetUncached(f.write(root,activeCase).string())};
    require(!outcome.value.success && !outcome.value.scene.textures.empty(),"fixture did not publish before rejection");
    require(EmbeddedImageStore::instance().entryCount()==entries && EmbeddedImageStore::instance().totalBytes()==bytes,
        "actual glTF rejection leaked encoded source");
}
} // namespace
int main(int argc,char** argv) {
    try {
        const fs::path root=argc>1?argv[1]:"build/contract-gltf-accessor-animation";
        fs::create_directories(root);
        UniversalAssetLoader loader; loader.registerFormatLoader(std::make_unique<gltf::GLTFLoader>());
        auto& store=EmbeddedImageStore::instance(); const std::array<std::uint8_t,3> unrelated{17,29,41};
        const auto originalEntries=store.entryCount(); const auto originalBytes=store.totalBytes();
        const auto uri=store.store("image/x-contract-unrelated",unrelated.data(),unrelated.size());
        defaultMaterialAdmission(loader,root); materialTextureAdmission(loader,root);
        materialTextureIntent(loader,root); materialTextureRollback(loader,root);
        nodeMeshReferenceAdmission(loader,root); hierarchyAdmission(loader,root); validHierarchyConsumers(loader,root);
        primitiveSemanticAdmission(loader,root); primitiveTopologyAndDefaults(loader,root);
        primitiveRejectionRollback(loader,root);
        decodedValues(loader,root); skinAndInstances(loader,root); animationConsumer(loader,root);
        cubicInterpolation(loader,root); invalidInputsAndRollback(loader,root);
        const std::uint8_t* bytes=nullptr; std::size_t size=0;
        require(store.retrieve(uri,&bytes,&size) && size==3 && std::memcmp(bytes,unrelated.data(),3)==0,"unrelated source damaged");
        store.release(uri);
        require(store.entryCount()==originalEntries && store.totalBytes()==originalBytes,"contract leaked source entries");
        std::cout<<"gltf accessor/animation contract: "<<assertions<<" assertions passed\n";
        return 0;
    } catch(const std::exception& error) {
        std::cerr<<"FAIL: "<<error.what()<<'\n'; return 1;
    }
}
