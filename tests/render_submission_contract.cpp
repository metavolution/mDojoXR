// Source-level contract for draw submission invariants that are easy to regress
// while refactoring the renderer but expensive to reproduce on a headless host.

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>

namespace {

std::string read(const std::filesystem::path& path) {
    std::ifstream stream(path);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

bool require(bool condition, std::string_view message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}

std::size_t count(std::string_view text, std::string_view needle) {
    std::size_t result = 0;
    for (std::size_t pos = 0; (pos = text.find(needle, pos)) != std::string_view::npos;
         pos += needle.size()) {
        ++result;
    }
    return result;
}

}  // namespace

int main() {
    bool ok = true;
    const std::string header = read("mGFX/include/mgfx/DrawQueue.h");
    const std::string source = read("mGFX/src/DrawQueue.cpp");

    ok &= require(!header.empty() && !source.empty(),
                  "draw submission sources must be readable from repo root");

    ok &= require(header.find("bool                 cullingEligible = true") != std::string::npos &&
                      header.find("item.cullingEligible && !item.translucent && !item.isIndirect") != std::string::npos,
                  "generic culling must require an explicit trustworthy-bounds contract");

    ok &= require(source.find("DrawQueue::ArenaSlice DrawQueue::allocateInstanceBytes") != std::string::npos &&
                      source.find("requireDrawCapacity(DrawCapacityStage::InstanceBytes") != std::string::npos &&
                      source.find("if (arena.byteOffset + bytesNeeded <= arena.capacity)") == std::string::npos,
                  "all instance-arena paths must fail explicitly instead of silently dropping work");

    ok &= require(source.find("aggregateCompactInstanceBounds") != std::string::npos &&
                      source.find("std::holds_alternative<CompactKineticParams>(options.features.deformation)") != std::string::npos,
                  "compact batches need real static bounds and a fail-open culling policy for kinetic deformation");

    ok &= require(count(source, "item.cullingEligible = false;") >= 3 &&
                      count(source, "item.indexCount = mesh.indexCount();") >= 2,
                  "external/direct-late-filled instance streams must bypass generic culling and retain real draw counts");

    ok &= require(source.find("draw(mesh, material, model, baseColorTint, options);") != std::string::npos &&
                      source.find("drawInstanced(mesh, material, instances, groupModel, baseColorTint, options, precomputedBounds);") != std::string::npos,
                  "translucent wrappers must preserve typed options and precomputed bounds");

    ok &= require(source.find("BoundingSphere{math::vec3(0.0f), 1000.0f}") == std::string::npos,
                  "unknown bounds must not be hidden behind an arbitrary giant sphere");

    if (!ok) return 1;
    std::cout << "render submission contract: OK\n";
    return 0;
}
