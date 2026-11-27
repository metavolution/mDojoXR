#pragma once

// Cold-path helpers for the single TEXCOORD_0 stream supported by the loader.
#include "tiny_gltf.h"
#include "mgfx/math/Types.h"

#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace mgfx::scene::gltf::detail {

struct UVTransform {
    math::vec2 offset{0.0f, 0.0f};
    float rotation = 0.0f;
    math::vec2 scale{1.0f, 1.0f};

    bool isIdentity() const noexcept {
        return offset.x == 0.0f && offset.y == 0.0f && rotation == 0.0f &&
               scale.x == 1.0f && scale.y == 1.0f;
    }

    // Compare the effective affine mappings, including degenerate scales.
    bool equals(const UVTransform& other) const noexcept {
        const float c = std::cos(rotation), s = std::sin(rotation);
        const float oc = std::cos(other.rotation), os = std::sin(other.rotation);
        return offset.x == other.offset.x && offset.y == other.offset.y &&
               c * scale.x == oc * other.scale.x &&
               -s * scale.y == -os * other.scale.y &&
               s * scale.x == os * other.scale.x &&
               c * scale.y == oc * other.scale.y;
    }
};

struct UVRecipe {
    UVTransform transform;
    int texCoord = 0;
};

inline int readUVCoord(const tinygltf::Value& value) {
    if (!value.IsNumber())
        throw std::invalid_argument("glTF texture texCoord must be a nonnegative integer");
    const double number = value.GetNumberAsDouble();
    if (!std::isfinite(number) || number < 0.0 ||
        number > std::numeric_limits<int>::max() || std::trunc(number) != number)
        throw std::invalid_argument("glTF texture texCoord must be a nonnegative integer fitting int");
    return static_cast<int>(number);
}

// The extension pointer is null only when the extension is absent. Authored
// fields are admitted before conversion, never silently replaced by defaults.
inline UVRecipe readUVRecipe(const tinygltf::Value* extension, int baseCoord) {
    if (baseCoord < 0)
        throw std::invalid_argument("glTF texture texCoord must be nonnegative");
    UVRecipe result;
    result.texCoord = baseCoord;
    if (!extension) return result;
    if (!extension->IsObject())
        throw std::invalid_argument("glTF KHR_texture_transform must be an object");
    auto number = [](const tinygltf::Value& value, const char* field) {
        if (!value.IsNumber())
            throw std::invalid_argument(std::string("glTF KHR_texture_transform ") + field + " must be numeric");
        const double n = value.GetNumberAsDouble();
        if (!std::isfinite(n) || std::abs(n) > std::numeric_limits<float>::max())
            throw std::invalid_argument(std::string("glTF KHR_texture_transform ") + field + " must fit a finite float");
        return static_cast<float>(n);
    };
    auto vec2 = [&](const char* field, math::vec2& target) {
        if (!extension->Has(field)) return;
        const auto& value = extension->Get(field);
        if (!value.IsArray() || value.ArrayLen() != 2)
            throw std::invalid_argument(std::string("glTF KHR_texture_transform ") + field + " must contain exactly two numbers");
        target = {number(value.Get(0), field), number(value.Get(1), field)};
    };
    vec2("offset", result.transform.offset);
    vec2("scale", result.transform.scale);
    if (extension->Has("rotation"))
        result.transform.rotation = number(extension->Get("rotation"), "rotation");
    if (extension->Has("texCoord"))
        result.texCoord = readUVCoord(extension->Get("texCoord"));
    return result;
}

// Add only active slots, in loader priority order. Returns whether this slot's
// effective mapping differs from the first active slot's baked mapping.
struct UVRecipeSelector {
    UVRecipe selected;
    bool hasSelection = false;

    bool add(const UVRecipe& recipe) noexcept {
        if (!hasSelection) {
            selected = recipe;
            hasSelection = true;
            return false;
        }
        return selected.texCoord != recipe.texCoord ||
               !selected.transform.equals(recipe.transform);
    }
};

inline void applyUVTransform(std::vector<math::vec2>& uvs, const UVTransform& t) {
    const float c = std::cos(t.rotation), s = std::sin(t.rotation);
    for (auto& uv : uvs) {
        const float u = t.scale.x * uv.x, v = t.scale.y * uv.y;
        uv.x = c * u - s * v + t.offset.x;
        uv.y = s * u + c * v + t.offset.y;
    }
}

} // namespace mgfx::scene::gltf::detail
