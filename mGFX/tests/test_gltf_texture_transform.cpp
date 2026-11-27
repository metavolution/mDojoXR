// Exercises the loader's real UV helper without a device, importer, or shader.
#include "GLTFUVTransform.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

using tinygltf::Value;
using namespace mgfx::scene::gltf::detail;

#define MGFX_REPORT_BOUNDARY_DROP(boundary, key, path, authored, reason) drops.emplace_back(key)
#include "gltf_uv_slot_block.h"
#undef MGFX_REPORT_BOUNDARY_DROP

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
bool near(float a, float b) { return std::abs(a - b) < 0.00001f; }
Value object(Value::Object fields) { return Value(std::move(fields)); }
Value array(std::initializer_list<Value> values) { return Value(Value::Array(values)); }
UVRecipe recipe(Value value, int coord = 0) { return readUVRecipe(&value, coord); }
void rejects(Value value, int coord = 0) {
    try { (void)readUVRecipe(&value, coord); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("malformed UV recipe accepted");
}
void checkUV(const UVTransform& transform, float x, float y, float expectedX, float expectedY) {
    std::vector<mgfx::math::vec2> uv{{x, y}};
    applyUVTransform(uv, transform);
    require(near(uv[0].x, expectedX) && near(uv[0].y, expectedY), "incorrect transformed UV");
}
}

int main() {
    try {
        auto identity = readUVRecipe(nullptr, 0);
        require(identity.transform.isIdentity() && identity.texCoord == 0, "absent extension defaults");
        auto empty = recipe(object({}));
        require(empty.transform.isIdentity() && empty.texCoord == 0, "empty object defaults");
        checkUV(identity.transform, -2.0f, 3.0f, -2.0f, 3.0f);

        // Hand calculation: (1,2) -> (2,6) -> (-6,2) -> (-5.75,1.5).
        auto trs = recipe(object({{"offset", array({Value(0.25), Value(-0.5)})},
                                  {"scale", array({Value(2), Value(3)})},
                                  {"rotation", Value(1.5707963267948966)}}));
        checkUV(trs.transform, 1, 2, -5.75f, 1.5f);
        std::vector<mgfx::math::vec2> uv{{1, 2}};
        applyUVTransform(uv, trs.transform);
        require(!near(uv[0].x, -3.75f) && !near(uv[0].y, 2.5f), "old scale-after-rotation order survived");
        checkUV(recipe(object({{"scale", array({Value(-2), Value(3)})}})).transform,
                2, -1, -4, -3);
        checkUV(recipe(object({{"scale", array({Value(2), Value(2)})},
                               {"rotation", Value(-1.5707963267948966)}})).transform,
                1, 2, 4, -2);
        checkUV(recipe(object({{"offset", array({Value(-1), Value(2)})}})).transform,
                -3, -4, -4, -2);

        auto overrideZero = recipe(object({{"texCoord", Value(0)}}), 2);
        require(overrideZero.texCoord == 0, "extension override must win");
        auto nonzero = recipe(object({{"texCoord", Value(3)}}), 0);
        require(nonzero.texCoord == 3, "nonzero override lost");

        UVRecipeSelector selector;
        require(!selector.hasSelection, "empty selector must not select identity");
        require(!selector.add(trs) && selector.hasSelection, "first active recipe must anchor");
        require(!selector.add(trs), "identical recipe reported mismatch");
        require(selector.add(identity), "active identity mismatch must be reported");
        require(selector.selected.transform.equals(trs.transform), "later recipe replaced anchor");
        UVRecipeSelector extensionOnly;
        require(!extensionOnly.add(trs) && extensionOnly.selected.transform.equals(trs.transform),
                "first active extension recipe must anchor");
        require(extensionOnly.add(identity), "extension mismatch must be reported");
        UVRecipeSelector sameNonzero;
        require(!sameNonzero.add(nonzero) && !sameNonzero.add(nonzero), "equal nonzero recipes mismatch");
        require(sameNonzero.selected.texCoord != 0, "unsupported texCoord must remain observable");
        UVRecipeSelector differingCoord;
        require(!differingCoord.add(identity) && differingCoord.add(nonzero), "different UV sets must differ");

        // The following invokes the literal selection block extracted from
        // buildMaterial and a registry generated from the loader's own table.
        tinygltf::Material material;
        std::vector<std::string> drops;
        material.pbrMetallicRoughness.baseColorTexture.extensions["KHR_texture_transform"] = Value(false);
        material.normalTexture.index = 0;
        material.normalTexture.extensions["KHR_texture_transform"] = object({
            {"offset", array({Value(0.25), Value(-0.5)})},
            {"scale", array({Value(2), Value(3)})},
            {"rotation", Value(1.5707963267948966)}});
        auto selected = resolveSlots(material, drops);
        checkUV(selected, 1, 2, -5.75f, 1.5f); // inactive malformed base ignored
        require(drops.empty(), "inactive base generated a drop");
        material.emissiveTexture.index = 0;
        drops.clear();
        (void)resolveSlots(material, drops);
#if MGFX_BOUNDARY_LOGGING
        require(drops == std::vector<std::string>{"KHR_texture_transform.emissive"},
                "active identity mismatch not diagnosed");
#endif
        material.emissiveTexture.extensions["KHR_texture_transform"] =
            material.normalTexture.extensions["KHR_texture_transform"];
        drops.clear();
        (void)resolveSlots(material, drops);
        require(drops.empty(), "equal active transforms produced drops");

        tinygltf::Material baseFirst;
        baseFirst.pbrMetallicRoughness.baseColorTexture.index = 0;
        baseFirst.pbrMetallicRoughness.baseColorTexture.extensions["KHR_texture_transform"] =
            material.normalTexture.extensions["KHR_texture_transform"];
        baseFirst.normalTexture.index = 0;
        drops.clear();
        checkUV(resolveSlots(baseFirst, drops), 1, 2, -5.75f, 1.5f);
#if MGFX_BOUNDARY_LOGGING
        require(drops == std::vector<std::string>{"KHR_texture_transform.normal"},
                "active identity after transformed base must be diagnosed");
#endif
        for (const auto& slot : kKhrTextureSlots) {
            tinygltf::Material only;
            only.extensions[slot.extName] = object({{slot.texKey, object({
                {"index", Value(0)}, {"extensions", object({{"KHR_texture_transform",
                    material.normalTexture.extensions["KHR_texture_transform"]}})}})}});
            drops.clear();
            checkUV(resolveSlots(only, drops), 1, 2, -5.75f, 1.5f);
            require(drops.empty(), "single registered extension slot produced drops");
        }
        tinygltf::Material extOnly;
        extOnly.extensions["KHR_materials_transmission"] = object({{"transmissionTexture", object({
            {"index", Value(0)}, {"extensions", object({{"KHR_texture_transform", object({
                {"offset", array({Value(0.25), Value(-0.5)})},
                {"scale", array({Value(2), Value(3)})},
                {"rotation", Value(1.5707963267948966)}})}})}})}});
        drops.clear();
        checkUV(resolveSlots(extOnly, drops), 1, 2, -5.75f, 1.5f);
        require(drops.empty(), "first extension-only slot produced drops");
        tinygltf::Material malformedExt;
        malformedExt.extensions["KHR_materials_transmission"] = object({{"transmissionTexture", object({
            {"index", Value(0)}, {"extensions", object({{"KHR_texture_transform", Value(false)}})}})}});
        try {
            (void)resolveSlots(malformedExt, drops);
            throw std::runtime_error("active malformed extension transform accepted");
        } catch (const std::invalid_argument&) {}
        malformedExt.extensions["KHR_materials_transmission"] = object({{"transmissionTexture", object({
            {"index", Value(0)}, {"extensions", Value(false)}})}});
        try {
            (void)resolveSlots(malformedExt, drops);
            throw std::runtime_error("active malformed extensions container accepted");
        } catch (const std::invalid_argument&) {}
        extOnly.emissiveTexture.index = 0;
        drops.clear();
        selected = resolveSlots(extOnly, drops);
        require(selected.isIdentity(), "core slot must precede extension slot");
#if MGFX_BOUNDARY_LOGGING
        require(drops == std::vector<std::string>{"KHR_texture_transform.transmissionTexture"},
                "extension mismatch not diagnosed");
#endif
        tinygltf::Material coords;
        coords.normalTexture.index = 0;
        coords.normalTexture.texCoord = 2;
        coords.normalTexture.extensions["KHR_texture_transform"] = object({{"texCoord", Value(0)}});
        drops.clear();
        (void)resolveSlots(coords, drops);
        require(drops.empty(), "zero override did not cancel typed texCoord");
        coords.normalTexture.extensions.clear();
        coords.emissiveTexture.index = 0;
        coords.emissiveTexture.texCoord = 2;
        drops.clear();
        (void)resolveSlots(coords, drops);
#if MGFX_BOUNDARY_LOGGING
        require(drops == std::vector<std::string>({"texCoord.normal", "texCoord.emissive"}),
                "each unsupported UV set must be diagnosed even when recipes match");
#endif
        coords.normalTexture.extensions["KHR_texture_transform"] = Value(false);
        try {
            (void)resolveSlots(coords, drops);
            throw std::runtime_error("active malformed transform accepted");
        } catch (const std::invalid_argument&) {}

        rejects(Value(false));
        rejects(Value("object required"));
        for (const char* field : {"offset", "scale"}) {
            rejects(object({{field, Value(1)}}));
            rejects(object({{field, array({Value(1)})}}));
            rejects(object({{field, array({Value(1), Value(2), Value(3)})}}));
            rejects(object({{field, array({Value(1), Value("bad")})}}));
            rejects(object({{field, array({Value(1), Value(std::numeric_limits<double>::infinity())})}}));
            rejects(object({{field, array({Value(1), Value(std::numeric_limits<double>::quiet_NaN())})}}));
            rejects(object({{field, array({Value(1), Value(std::numeric_limits<double>::max())})}}));
        }
        for (Value bad : {Value(true), Value("1"), Value(std::numeric_limits<double>::infinity()),
                          Value(std::numeric_limits<double>::quiet_NaN()), Value(std::numeric_limits<double>::max())})
            rejects(object({{"rotation", bad}}));
        for (Value bad : {Value(true), Value("0"), Value(-1), Value(0.5),
                          Value(std::numeric_limits<double>::infinity()),
                          Value(std::numeric_limits<double>::quiet_NaN()),
                          Value(static_cast<double>(std::numeric_limits<int>::max()) + 1.0)})
            rejects(object({{"texCoord", bad}}));
        rejects(object({}), -1);
        try { (void)readUVCoord(Value(-1)); throw std::runtime_error("raw texCoord sentinel accepted"); }
        catch (const std::invalid_argument&) {}
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
