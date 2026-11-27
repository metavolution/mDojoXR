#include "mgfx/procedural2B/core/ModuleRegistry.h"

#include <array>

namespace mgfx::procedural2B {
namespace {

constexpr std::array<ModuleDescriptor, static_cast<std::size_t>(ModuleId::Count)> kModules = {{
    {ModuleId::Core,        "proc2B_core",        "MGFX_PROC2B_CORE",
     "SeedTree, QualityBudgetMatrix, SpatialKeepoutField & SceneCompiler", 1u, MGFX_HAS_PROC2B_CORE != 0},
    {ModuleId::Math,        "proc2B_math",        "MGFX_PROC2B_MATH",
     "ScalarField2D, SdfPrimitives, ParallelTransportSpline & PatternGraph", 1u, MGFX_HAS_PROC2B_MATH != 0},
    {ModuleId::Patterns,    "proc2B_patterns",    "MGFX_PROC2B_PATTERNS",
     "7 Unified Nature/Zen/Cyber Pattern Generators", 1u, MGFX_HAS_PROC2B_PATTERNS != 0},
    {ModuleId::Surfaces,    "proc2B_surfaces",    "MGFX_PROC2B_SURFACES",
     "Toksvig Texture Baker, Sculptural GI & Living Material Compiler", 1u, MGFX_HAS_PROC2B_SURFACES != 0},
    {ModuleId::Geometry,    "proc2B_geometry",    "MGFX_PROC2B_GEOMETRY",
     "Bishop TubeSweeper, 2.5D ReliefExtruder & InstancingPacker", 1u, MGFX_HAS_PROC2B_GEOMETRY != 0},
    {ModuleId::Botany,      "proc2B_botany",      "MGFX_PROC2B_BOTANY",
     "Bonsai, Bamboo & Lotus/Fern/Moss Botanical Synthesizers", 1u, MGFX_HAS_PROC2B_BOTANY != 0},
    {ModuleId::Environment, "proc2B_environment", "MGFX_PROC2B_ENVIRONMENT",
     "Modular Architectural Grammar (Dojo, Bio-Cyber Temple, Hangar)", 1u, MGFX_HAS_PROC2B_ENVIRONMENT != 0},
    {ModuleId::Worlds,      "proc2B_worlds",      "MGFX_PROC2B_WORLDS",
     "Standalone mGFX World Recipes & Aesthetic Scorer", 1u, MGFX_HAS_PROC2B_WORLDS != 0},
}};

} // namespace

std::span<const ModuleDescriptor> moduleTable() noexcept {
    return kModules;
}

bool isModuleCompiled(ModuleId id) noexcept {
    const auto idx = static_cast<std::size_t>(id);
    if (idx >= kModules.size()) return false;
    return kModules[idx].compiledIn;
}

std::string kconfigModuleSummary() {
    std::string out = "procedural2B[";
    bool first = true;
    for (const auto& mod : kModules) {
        if (!first) out += ' ';
        first = false;
        out += mod.name;
        out += '=';
        out += (mod.compiledIn ? 'Y' : 'n');
    }
    out += ']';
    return out;
}

} // namespace mgfx::procedural2B
