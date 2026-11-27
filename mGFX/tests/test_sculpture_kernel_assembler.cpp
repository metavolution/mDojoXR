#include "../../3dEpiSculpTMorph/SculptureKernelAssembler.h"
#include "../../3dEpiSculpTMorph/SculptureKernelSpecializer.h"
#include "../../3dEpiSculpTMorph/SculptureProgramVariantKey.h"
#include "../../3dEpiSculpTMorph/SculptureFractalCatalog.h"
#include <unordered_map>
#include <algorithm>
#include <cassert>
#include <chrono>
#include <fstream>
#include <stdexcept>

using namespace epi_sculpt;
int main(int argc, char** argv) {
    assert(argc == 3); // existing example pack and generated syntax-check unit
    const auto scratch = std::filesystem::current_path() /
        (".component-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    assert(std::filesystem::create_directory(scratch));
    std::filesystem::create_directory(scratch / "inner");
    const auto file = scratch / "inner/identity.cl";
    SculptureProgramParams params;
    params.inner = params.innerB = InnerMap::Identity;
    const auto assemble = [&] { return SculptureKernelAssembler::assemblePrefix(params, scratch); };
    const auto write = [&](const std::string& text) {
        std::ofstream stream(file, std::ios::binary | std::ios::trunc);
        stream << text;
        stream.close();
        assert(stream);
    };
    const auto fallback = assemble();
    assert(fallback.find("#define EPI_INNER_A_CODE return z;\n") != std::string::npos);
    const auto macro = [](const std::string& text, std::string_view name) {
        const auto start = text.find(std::string("#define ") + std::string(name) + " ");
        assert(start != std::string::npos);
        const auto body = start + 9 + name.size();
        return text.substr(body, text.find('\n', body) - body);
    };
    // Inner/seed mappings retain catalog bodies; reduction/color defaults stay in OpenCL.
    using Catalog = SculptureFractalCatalog;
    assert(macro(fallback, "EPI_INNER_A_CODE") == Catalog::getInnerClCode(0));
    assert(macro(fallback, "EPI_INNER_B_CODE") == Catalog::getInnerClCode(0));
    assert(macro(fallback, "EPI_SEED_A_CODE") == Catalog::getSeedClCode(static_cast<unsigned>(params.seedType)));
    assert(macro(fallback, "EPI_SEED_B_CODE") == Catalog::getSeedClCode(static_cast<unsigned>(params.seedTypeB)));
    assert(fallback.find("EPI_REDUCTION_") == std::string::npos);
    assert(fallback.find("EPI_COLOR_EFFECT_") == std::string::npos);
    write("return z * 0.25f;");
    const auto shared = assemble();
    assert(macro(shared, "EPI_INNER_A_CODE") == macro(shared, "EPI_INNER_B_CODE"));
    params.innerB = InnerMap::Square;
    const auto separate = assemble();
    assert(macro(separate, "EPI_INNER_A_CODE") == "return z * 0.25f;");
    assert(macro(separate, "EPI_INNER_B_CODE") == Catalog::getInnerClCode(1));
    params.innerB = InnerMap::Identity;
    std::filesystem::remove(file);
    const auto keyFor = [&](std::string prefix) {
        return SculptureProgramVariantKey{
            static_cast<std::uint32_t>(params.inner), static_cast<std::uint32_t>(params.innerB),
            static_cast<std::uint32_t>(params.seedType), static_cast<std::uint32_t>(params.seedTypeB),
            static_cast<std::uint32_t>(params.reduction), static_cast<std::uint32_t>(params.colorEffect),
            std::move(prefix)};
    };
    std::unordered_map<SculptureProgramVariantKey, int, SculptureProgramVariantKeyHash> variants;
    const auto originalKey = keyFor(fallback);
    variants.emplace(originalKey, 1);
    assert(variants.at(keyFor(assemble())) == 1);
    write("return z * 0.5f;");
    const auto editedKey = keyFor(assemble());
    assert(!variants.contains(editedKey));
    variants.emplace(editedKey, 2);
    assert(variants.at(keyFor(assemble())) == 2);
    // Key owns its text; future edits cannot mutate previously cached identity.
    write("return z * 0.75f;");
    assert(!variants.contains(keyFor(assemble())));
    assert(variants.at(editedKey) == 2);
    struct CollisionHash {
        std::size_t operator()(const SculptureProgramVariantKey&) const noexcept { return 0; }
    };
    std::unordered_map<SculptureProgramVariantKey, int, CollisionHash> collisions;
    collisions.emplace(originalKey, 1);
    collisions.emplace(editedKey, 2);
    assert(collisions.size() == 2 && collisions.at(editedKey) == 2);
    auto buildKey = originalKey;
    buildKey.source = "kernel A";
    buildKey.buildOptions = "-cl-std=CL1.2";
    buildKey.sourceFingerprint = 101;
    variants.emplace(buildKey, 3);
    auto altered = buildKey;
    altered.source = "kernel B";
    assert(!variants.contains(altered));
    altered = buildKey; altered.buildOptions += " -DOTHER=1";
    assert(!variants.contains(altered));
    altered = buildKey; ++altered.sourceFingerprint;
    assert(!variants.contains(altered));
    assert(variants.at(buildKey) == 3);
    write("// comment\r\nfloat/**/a = 1.0f; // trailing\r\nreturn z * a;\r\n");
    const auto prefix = assemble();
    assert(std::count(prefix.begin(), prefix.end(), '\n') == 4);
    assert(prefix.find("float a") != std::string::npos);
    assert(prefix.find("return z * a;") != std::string::npos);
    assert(prefix.find("trailing") == std::string::npos);
    write("const char* s = \"// not a comment /* # */\"; return z;");
    assert(assemble().find("\"// not a comment /* # */\"") != std::string::npos);
    write("// continued comment \\\nnot_code\nreturn z;\n");
    assert(assemble().find("not_code") == std::string::npos);
    write("ret\\\r\nurn z;\r\n");
    assert(assemble().find("return z;") != std::string::npos);
    for (const auto* invalid : {"// empty", "/* unfinished", "#include <x>",
                               "return \"unfinished;", "return \"line\nbreak\";"}) {
        write(invalid);
        bool rejected = false;
        try { (void)assemble(); }
        catch (const std::runtime_error& error) {
            rejected = std::string(error.what()).find(file.string()) != std::string::npos;
        }
        assert(rejected);
    }
    std::filesystem::remove(file);
    assert(assemble() == fallback); // Missing override alone restores catalog.
    assert(variants.at(keyFor(assemble())) == 1); // Removal reuses original variant.
    std::filesystem::create_directory(scratch / "reduction");
    const auto reductionFile = scratch / "reduction" /
        (std::string(Catalog::getReductionName(static_cast<unsigned>(params.reduction))) + ".cl");
    { std::ofstream stream(reductionFile); stream << "// distinctive reduction\nreturn p * 0.125f;\n"; }
    const auto reductionPrefix = assemble();
    assert(macro(reductionPrefix, "EPI_REDUCTION_OVERRIDE_ID") == "0u");
    assert(macro(reductionPrefix, "EPI_REDUCTION_CODE").find("return p * 0.125f;") != std::string::npos);
    assert(!variants.contains(keyFor(reductionPrefix)));
    params.reduction = ReductionMode::Clamp;
    assert(assemble().find("EPI_REDUCTION_") == std::string::npos);
    params.reduction = ReductionMode::Torus;
    // Emit real production reduction headers with/without the assembled body.
    for (const auto& [suffix, text] : {std::pair{".reduction-default.cl", fallback},
                                      std::pair{".reduction-override.cl", reductionPrefix}}) {
        std::ofstream unit(std::string(argv[2]) + suffix);
        unit << text << "\n#include \"EpiReduction.clh\"\n"
             << "__kernel void probe(__global float4* out, float4 p, uint id, uint mask) {\n"
             << "out[0] = (float4)(epi_reduce_domain(p.xyz, id, mask), 0.0f);\n"
             << "out[1] = epi_reduce_domain4(p, id, mask); }\n";
        unit.close(); assert(unit);
    }
    std::filesystem::remove(reductionFile);
    assert(assemble() == fallback);
    // Explicit compact color post-effects: content is part of program identity.
    std::filesystem::create_directory(scratch / "color");
    const auto standardFile = scratch / "color/standard_hsv.cl";
    { std::ofstream stream(standardFile); stream << "return rgb;"; }
    bool rejectedStandard = false;
    try { (void)assemble(); }
    catch (const std::runtime_error& error) {
        rejectedStandard = std::string(error.what()).find(standardFile.string()) != std::string::npos;
    }
    assert(rejectedStandard);
    std::filesystem::remove(standardFile);
    params.colorEffect = ColorEffectType::DistanceHSV;
    const auto colorDefault = assemble();
    const auto colorFile = scratch / "color/distance_hsv.cl";
    { std::ofstream stream(colorFile); stream << "// permutation post-effect\nreturn rgb.zyx;\n"; }
    const auto colorOverride = assemble();
    assert(macro(colorOverride, "EPI_COLOR_EFFECT_OVERRIDE_ID") == "1u");
    assert(SculptureKernelAssembler::requiresStrictColorMath(colorOverride));
    assert(!SculptureKernelAssembler::requiresStrictColorMath(colorDefault));
    KernelSpecializationConfig strictColor{};
    strictColor.fastRelaxedMath = !SculptureKernelAssembler::requiresStrictColorMath(colorOverride);
    assert(SculptureKernelSpecializer::generateBuildOptions(params, strictColor).find("fast-relaxed") == std::string::npos);
    strictColor.fastRelaxedMath = !SculptureKernelAssembler::requiresStrictColorMath(colorDefault);
    assert(SculptureKernelSpecializer::generateBuildOptions(params, strictColor).find("fast-relaxed") != std::string::npos);
    assert(macro(colorOverride, "EPI_COLOR_EFFECT_CODE").find("return rgb.zyx;") != std::string::npos);
    assert(!(keyFor(colorDefault) == keyFor(colorOverride)));
    { std::ofstream stream(colorFile); stream << "return rgb * 0.5f;"; }
    assert(!(keyFor(assemble()) == keyFor(colorOverride)));
    params.colorEffect = ColorEffectType::ChannelSwap;
    assert(assemble().find("EPI_COLOR_EFFECT_") == std::string::npos);
    params.colorEffect = ColorEffectType::DistanceHSV;
    for (const auto& [suffix, text] : {std::pair{".color-default.cl", colorDefault},
                                      std::pair{".color-override.cl", colorOverride}}) {
        std::ofstream colorUnit(std::string(argv[2]) + suffix);
        colorUnit << text << "\n#include \"EpiMath.clh\"\n#include \"EpiColorComponent.clh\"\n"
                  << "__kernel void color_probe(__global float4* out, uint id, float t) {\n"
                  << "out[0] = (float4)(epi_compact_palette_evaluate(id, .2f, .3f, .4f, t, 0.f, 0.f, 0.f), 1.f); }\n";
        colorUnit.close(); assert(colorUnit);
    }
    std::filesystem::remove(colorFile);
    assert(assemble() == colorDefault);
    params.colorEffect = ColorEffectType::StandardHSV;
    assert(assemble() == fallback);
    std::filesystem::remove_all(scratch);

    // Assemble an actual readable visual component, not a hand-copied formula.
    const auto example = SculptureKernelAssembler::assemblePrefix(params, argv[1]);
    assert(example.find("const float angle") != std::string::npos);
    assert(macro(example, "EPI_REDUCTION_OVERRIDE_ID") == "0u");
    assert(macro(example, "EPI_REDUCTION_CODE").find("return chamber;") != std::string::npos);
    params.reduction = ReductionMode::Clamp;
    assert(SculptureKernelAssembler::assemblePrefix(params, argv[1]).find("EPI_REDUCTION_")
           == std::string::npos);
    params.reduction = ReductionMode::Torus;
    // Orbit Cartography uses the real opt-in color asset and production wrapper.
    params.colorEffect = ColorEffectType::DistanceHSV;
    const auto cartography = SculptureKernelAssembler::assemblePrefix(params, argv[1]);
    assert(macro(cartography, "EPI_COLOR_EFFECT_OVERRIDE_ID") == "1u");
    const auto cartographyBody = macro(cartography, "EPI_COLOR_EFFECT_CODE");
    assert(cartographyBody.find("energyCoordinate") != std::string::npos);
    assert(cartographyBody.find("return mix(rgb") != std::string::npos);
    params.colorEffect = ColorEffectType::ChannelSwap;
    assert(SculptureKernelAssembler::assemblePrefix(params, argv[1]).find("EPI_COLOR_EFFECT_")
           == std::string::npos);
    params.colorEffect = ColorEffectType::StandardHSV;
    assert(SculptureKernelAssembler::assemblePrefix(params, argv[1]) == example);
    std::ofstream cartographyUnit(std::string(argv[2]) + ".cartography.cl");
    cartographyUnit << cartography
        << "\n#include \"SculptureGpuAbi.clh\"\n#include \"EpiMath.clh\"\n"
        << "#include \"EpiColorComponent.clh\"\n"
        << "__kernel void cartography_probe(__global float4* out, uint id, float4 fields) {\n"
        << "out[0] = (float4)(epi_compact_palette_evaluate(id, fields.x, fields.y, fields.z, fields.w, 0.f, 0.f, 0.f), 1.f);\n"
        << "out[1] = (float4)(epi_color_component((float3)(.2f,.4f,.6f), fields.x, fields.y, fields.z, fields.w), 1.f); }\n";
    cartographyUnit.close(); assert(cartographyUnit);
    // Compile the real example through the topology/fractal include chain.
    // This checks the body contract and its production consumer together.
    std::ofstream crystal(std::string(argv[2]) + ".crystal.cl");
    crystal << example
            << "\n#include \"SculptureGpuAbi.clh\"\n"
            << "#include \"EpiMath.clh\"\n#include \"EpiColor.clh\"\n"
            << "#include \"EpiTopology.clh\"\n#include \"EpiFractal.clh\"\n"
            << "__kernel void crystal_probe(__global float4* out, float4 p, uint mask) {\n"
            << "out[0] = (float4)(epi_reduce_domain(p.xyz, 0u, mask), 0.0f); }\n";
    crystal.close();
    assert(crystal);
    const auto countercurrentDir = std::filesystem::path(argv[1]).parent_path() / "sculpture-countercurrent";
    const auto countercurrent = SculptureKernelAssembler::assemblePrefix(params, countercurrentDir);
    assert(macro(countercurrent, "EPI_INNER_A_CODE").find("const float twist") != std::string::npos);
    assert(macro(countercurrent, "EPI_INNER_A_CODE") == macro(countercurrent, "EPI_INNER_B_CODE"));
    params.innerB = InnerMap::Square;
    assert(macro(SculptureKernelAssembler::assemblePrefix(params, countercurrentDir), "EPI_INNER_B_CODE") == Catalog::getInnerClCode(1));
    params.innerB = InnerMap::Identity;
    std::ofstream countercurrentUnit(std::string(argv[2]) + ".countercurrent.cl");
    countercurrentUnit << countercurrent << "\nfloat2 countercurrent(float2 z) { EPI_INNER_A_CODE }\n";
    countercurrentUnit.close(); assert(countercurrentUnit);
    std::ofstream unit(argv[2]);
    unit << example << "\nfloat2 spiral_lens(float2 z) { EPI_INNER_A_CODE }\n";
    unit.close();
    assert(unit);
}
