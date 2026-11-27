// RenderSchemaValidator.cpp — text-scan check that GLSL agrees with C++.
//
// MENTAL MODEL
// ─────────────────────────────────────────────────────────────────────────────
// `RenderSchema.h` locks the C++ side with `static_assert` on every UBO
// size and offset — that guarantees structs are bit-exact std140. It does NOT
// guarantee the GLSL shaders agree. This validator closes that gap at engine
// init by scanning shader source files as text and verifying:
//
//   1. Binding-tuple drift   — every declared (set, binding) matches RenderSchema.h
//   2. Array-size drift      — lights[] dimension matches kMaxActiveLights
//   3. Push-constant drift   — every shader stage declares the block the host pushes
//   4. Stale .spv            — mtime(.spv) ≥ mtime(.glsl) per source file
//   5. Kernel-consumption    — feature-gated identifier strings are present so
//                              engine toggles can't silently become no-ops
//
// Each shader gets its own named function below. Adding validation for a new
// shader = write one function, call it at the bottom of validateShaderContract.
// No existing blocks change.
//
// STATIC REGEX CACHING
// Per-call regex compilation is ~μs-level overhead at startup — negligible in
// practice. Still, patterns that are the same every call are compiled once
// as function-static objects (C++11: local-static init is thread-safe).
// Patterns that depend on caller-supplied values (set/binding numbers) are
// built dynamically; they're called O(20) times total at startup so the cost
// is irrelevant.
//
#include "mgfx/pbr/RenderSchemaValidator.h"
#include "mgfx/pbr/RenderSchema.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <fstream>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace mgfx::pbr {

namespace {

namespace fs = std::filesystem;
using Failures = std::vector<ShaderValidationFailure>;

// ─── Low-level helpers ────────────────────────────────────────────────────

// All source observations flow through this per-call context. The include
// search matches glslc's sibling, shader-root, then include-root order.
class SourceInspection {
public:
    SourceInspection(const fs::path& shaderDir, ShaderContractReport& report)
        : m_shaderRoot(fs::absolute(shaderDir).lexically_normal()),
          m_includeRoot((m_shaderRoot.parent_path() / "include").lexically_normal()),
          m_report(report) {}

    bool exists(const fs::path& path) {
        const auto absolute = fs::absolute(path).lexically_normal();
        const auto shaderRelative = within(absolute, m_shaderRoot);
        const auto includeRelative = within(absolute, m_includeRoot);
        if (shaderRelative.empty() && includeRelative.empty()) {
            m_report.failures.push_back({path.string(), "unsafe-source-path",
                "source path escapes the shader and include roots"});
            return false;
        }
        const auto& root = !shaderRelative.empty() ? m_shaderRoot : m_includeRoot;
        const auto& relative = !shaderRelative.empty() ? shaderRelative : includeRelative;
        std::error_code error;
        const auto canonicalRoot = fs::weakly_canonical(root, error);
        if (error) {
            m_report.failures.push_back({path.string(), "source-path-error", error.message()});
            return false;
        }
        const auto canonicalPath = fs::weakly_canonical(absolute, error);
        if (error || within(canonicalPath, canonicalRoot).empty()) {
            m_report.failures.push_back({path.string(), "unsafe-source-path",
                error ? error.message() : "source path resolves outside its root"});
            return false;
        }
        const bool present = fs::exists(absolute, error);
        if (error) {
            m_report.failures.push_back({path.string(), "source-path-error", error.message()});
            return false;
        }
        auto& paths = !shaderRelative.empty()
            ? (present ? m_report.shaderSourcePaths : m_report.absentShaderSourcePaths)
            : (present ? m_report.includeSourcePaths : m_report.absentIncludeSourcePaths);
        paths.push_back(relative.generic_string());
        return present;
    }

    std::string readFile(const fs::path& path) {
        // The caller may already have checked existence; recording both is
        // harmless and normalized to a set in the returned report.
        if (!exists(path)) return {};
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            m_report.failures.push_back({path.string(), "unreadable-shader-source",
                "could not read shader contract source"});
            return {};
        }
        std::ostringstream ss;
        ss << in.rdbuf();
        if (in.bad()) {
            m_report.failures.push_back({path.string(), "unreadable-shader-source",
                "error while reading shader contract source"});
        }
        return ss.str();
    }

    std::string readShaderWithIncludes(const fs::path& path) {
        std::vector<fs::path> stack;
        return expand(path, stack);
    }

    void sortPaths() {
        for (auto* paths : {&m_report.shaderSourcePaths, &m_report.includeSourcePaths,
                            &m_report.absentShaderSourcePaths, &m_report.absentIncludeSourcePaths}) {
            std::sort(paths->begin(), paths->end());
            paths->erase(std::unique(paths->begin(), paths->end()), paths->end());
        }
    }

private:
    static fs::path within(const fs::path& path, const fs::path& root) {
        const auto relative = path.lexically_relative(root);
        if (relative.empty() || relative == "." || relative.is_absolute()) return {};
        for (const auto& part : relative) if (part == "..") return {};
        return relative;
    }

    std::string expand(const fs::path& path, std::vector<fs::path>& stack) {
        const fs::path normalized = fs::absolute(path).lexically_normal();
        // Use the resolved identity so aliases through symlinks cannot hide a
        // cycle. exists() has already checked every included candidate's root.
        std::error_code error;
        const auto identity = fs::weakly_canonical(normalized, error);
        if (error) {
            m_report.failures.push_back({normalized.string(), "source-path-error", error.message()});
            return {};
        }
        if (std::find(stack.begin(), stack.end(), identity) != stack.end()) {
            m_report.failures.push_back({normalized.string(), "cyclic-shader-include",
                "shader include cycle"});
            return {};
        }
        stack.push_back(identity);
        const std::string src = readFile(normalized);
        std::ostringstream expanded;
        std::istringstream lines(src);
        std::string line;
        static const std::regex includeRx(R"include(^\s*#\s*include\s+"([^"]+)")include");
        while (std::getline(lines, line)) {
            expanded << line << '\n';
            std::smatch match;
            if (!std::regex_search(line, match, includeRx)) continue;
            const fs::path name = match[1].str();
            if (name.is_absolute()) {
                m_report.failures.push_back({normalized.string(), "unsafe-shader-include",
                    "absolute shader include is not permitted: " + name.string()});
                continue;
            }
            bool found = false;
            for (const auto& base : {normalized.parent_path(), m_shaderRoot, m_includeRoot}) {
                const fs::path candidate = (base / name).lexically_normal();
                if (within(candidate, m_shaderRoot).empty() && within(candidate, m_includeRoot).empty())
                    continue;
                if (!exists(candidate)) continue;
                expanded << expand(candidate, stack);
                found = true;
                break;
            }
            if (!found) {
                m_report.failures.push_back({normalized.string(), "missing-shader-include",
                    "could not resolve shader include: " + name.string()});
            }
        }
        stack.pop_back();
        return expanded.str();
    }

    fs::path m_shaderRoot;
    fs::path m_includeRoot;
    ShaderContractReport& m_report;
};

// Return true when `src` contains a `layout(set=S, binding=B, …) <kw>`
// annotation. Tolerant of whitespace and component order (set/binding may
// appear in either order inside the parens).
bool hasBindingForBlock(const std::string& src,
                        std::uint32_t set,
                        std::uint32_t binding,
                        const std::string& blockKeyword) {
    std::ostringstream re;
    re << R"(layout\s*\(\s*(?:[^)]*?\bset\s*=\s*)"
       << set
       << R"(\b[^)]*?\bbinding\s*=\s*)"
       << binding
       << R"(\b|[^)]*?\bbinding\s*=\s*)"
       << binding
       << R"(\b[^)]*?\bset\s*=\s*)"
       << set
       << R"(\b)[^)]*\)\s*)"
       << blockKeyword;
    std::regex rx(re.str(), std::regex::ECMAScript);
    return std::regex_search(src, rx);
}

// Does the shader declare a `layout(push_constant) uniform { … }` block?
bool hasPushConstantBlock(const std::string& src) {
    // Static: same pattern every call.
    static const std::regex rx(R"(layout\s*\(\s*push_constant\b[^)]*\)\s*uniform\b)");
    return std::regex_search(src, rx);
}

// Does `uniform LightsBlock { … lights[N] … }` match `expected`?
// Accepts either the literal integer or a #define macro name.
bool lightArraySizeOk(const std::string& src, std::uint32_t expected) {
    // Static for the block-finding part; the #define lookup builds a small
    // dynamic regex only when the token is a macro name (uncommon path).
    static const std::regex blockRx(
        R"((?:uniform|buffer)\s+LightsBlock\b[\s\S]*?\blights\s*\[\s*(\w*)\s*\])");
    std::smatch m;
    if (!std::regex_search(src, m, blockRx)) return false;
    const std::string token = m[1].str();
    if (token.empty()) return true; // SSBO unsized array is always correct
    if (std::all_of(token.begin(), token.end(),
                    [](char c){ return std::isdigit(static_cast<unsigned char>(c)); }))
        return std::stoul(token) == expected;
    std::regex defrx(R"(#\s*define\s+)" + token + R"(\s+(\d+))");
    std::smatch sm;
    if (!std::regex_search(src, sm, defrx)) return false;
    return std::stoul(sm[1].str()) == expected;
}

bool spvIsFresh(const fs::path& src, const fs::path& spv) {
    std::error_code ec;
    auto srcT = fs::last_write_time(src, ec);  if (ec) return false;
    auto spvT = fs::last_write_time(spv, ec);  if (ec) return false;
    return spvT >= srcT;
}

// Extract the full text of a function (signature + body) by finding its
// signature with `signatureRx` then walking the body with a brace-depth
// counter. Comment- and string-aware so a `}` inside `// …` or `"…"` can't
// unbalance the count and exit early. Returns the substring from the start
// of the match through (and including) the matching outer `}`, or empty if
// the signature isn't found or the body is malformed.
//
// Replaces the previous pattern `\{([^}]*)\}` which stopped at the first
// `}` and missed anything past a nested block (`if`, `for`, etc.).
std::string extractFunctionDeclaration(const std::string& src,
                                       const std::regex& signatureRx) {
    std::smatch m;
    if (!std::regex_search(src, m, signatureRx)) return {};
    const std::size_t start = static_cast<std::size_t>(m.position(0));
    const std::size_t n = src.size();
    std::size_t i = start;

    // Skip-helpers — capture i by reference.
    auto skipLineComment = [&]() {
        while (i < n && src[i] != '\n') ++i;
    };
    auto skipBlockComment = [&]() {
        i += 2;
        while (i + 1 < n && !(src[i] == '*' && src[i+1] == '/')) ++i;
        if (i + 1 < n) i += 2; else i = n;
    };
    auto skipString = [&](char q) {
        ++i;
        while (i < n && src[i] != q) {
            if (src[i] == '\\' && i + 1 < n) { i += 2; continue; }
            ++i;
        }
        if (i < n) ++i;
    };

    // Scan forward to the opening `{` of the function body.
    while (i < n && src[i] != '{') {
        if (src[i]=='/' && i+1<n && src[i+1]=='/') { skipLineComment(); continue; }
        if (src[i]=='/' && i+1<n && src[i+1]=='*') { skipBlockComment(); continue; }
        if (src[i]=='"' || src[i]=='\'') { skipString(src[i]); continue; }
        ++i;
    }
    if (i >= n) return {};

    // Depth-counted walk: opening `{` → depth 1; closing `}` at depth 1 ends.
    int depth = 0;
    while (i < n) {
        const char c = src[i];
        if (c=='/' && i+1<n && src[i+1]=='/') { skipLineComment(); continue; }
        if (c=='/' && i+1<n && src[i+1]=='*') { skipBlockComment(); continue; }
        if (c=='"' || c=='\'') { skipString(c); continue; }
        if (c == '{') ++depth;
        else if (c == '}') { if (--depth == 0) return src.substr(start, i+1-start); }
        ++i;
    }
    return {};
}

// Add an SPV-freshness failure if `spvDir` is non-empty and the compiled
// binary is missing or older than the source.
void checkFreshSpv(const std::string& name,
                   const fs::path&    src,
                   const fs::path&    spvDir,
                   Failures&          out) {
    if (spvDir.empty()) return;
    const fs::path spv = spvDir / (name + ".spv");
    if (!fs::exists(spv)) {
        out.push_back({ name, "missing-spv",
            "compiled SPIR-V not found at " + spv.string() });
    } else if (!spvIsFresh(src, spv)) {
        out.push_back({ name, "stale-spv",
            "compiled SPIR-V at " + spv.string() + " is older than its GLSL source" });
    }
}

// ─── Keyword-pin table ───────────────────────────────────────────────────
//
// Many validation checks are just "does this token appear in the shader
// source?" A table of {token, rule-code, diagnostic} lets us add new pins
// without touching any control-flow code — just append to the table.
struct KeywordPin {
    const char* token;
    const char* rule;
    const char* detail;
};

void checkKeywordPins(const std::string& src,
                      const std::string& shaderName,
                      const KeywordPin*  pins,
                      std::size_t        count,
                      Failures&          out) {
    for (std::size_t i = 0; i < count; ++i) {
        if (src.find(pins[i].token) == std::string::npos)
            out.push_back({ shaderName, pins[i].rule, pins[i].detail });
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Per-shader validation functions
// ─────────────────────────────────────────────────────────────────────────────
//
// Each function validates one shader or a closely-related group of shaders
// and appends to `out`. The calling convention matches `validateShaderContract`
// so failures can be co-mingled into a single list.
//
// To add a new shader: write a function here, call it at the dispatch site.
//

// ─── Mesh pipeline (mesh.vert / mesh.frag / shadow.vert) ─────────────────
//
// The mesh and shadow pipelines share the same UBO set (set 0: view block,
// atmosphere, lights, shadow maps) and push-constant layout. The fragment
// stage additionally declares the material set (set 1) and the 3.7+ IBL
// samplerCubes.
void validateMeshPipeline(const fs::path& shaderDir,
                           const fs::path& spvDir,
                           const ShaderArtifactRequirements& requirements,
                           SourceInspection& sources, Failures& out) {
    const std::vector<std::string> files = { "mesh.vert", "mesh.frag", "shadow.vert" };

    for (const auto& name : files) {
        const fs::path p = shaderDir / name;
        if (!sources.exists(p)) continue;
        const std::string src = sources.readFile(p);
        const std::string expandedSrc = sources.readShaderWithIncludes(p);
        const bool isFrag = (p.extension() == ".frag");

        // ── 1. Canonical (set, binding) pairs ───────────────────────────
        struct BindCheck {
            std::uint32_t set, binding;
            const char*   keyword;
            bool          shouldExist;
        };
        const BindCheck checks[] = {
            { kViewSet,     kViewBinding,            "uniform",          true  },
            { kViewSet,     kAtmosphereBinding,      "uniform",          isFrag },
            { kViewSet,     kLightsBinding,          "readonly buffer",  isFrag },
            { kViewSet,     kShadowMapBinding,       "uniform sampler",  isFrag },
            { kViewSet,     kShadowAtlasBinding,     "uniform sampler",  isFrag },
            { kViewSet,     kOpaqueSceneMapBinding,  "uniform sampler",  isFrag && name=="mesh.frag" },
            { kViewSet,     kOpaqueDepthMapBinding,  "uniform sampler",  isFrag && name=="mesh.frag" },
            { kViewSet,     kPlanarReflectionMapBinding, "uniform sampler2D", isFrag && name=="mesh.frag" },
            { kViewSet,     kPlanarReflectionParamsBinding, "uniform PlanarReflectionParams", name!="shadow.vert" },
            { kViewSet,     kWaterReceiverVerticesBinding, "readonly buffer", name!="shadow.vert" },
            { kViewSet,     kWaterReceiverIndicesBinding, "readonly buffer", name!="shadow.vert" },
            // Phase 3.7+ — prefiltered IBL cubes, mesh.frag only.
            { kViewSet,     kEnvIrradianceBinding,   "uniform samplerCube",
                                                        isFrag && name=="mesh.frag" },
            { kViewSet,     kEnvRadianceBinding,     "uniform samplerCube",
                                                        isFrag && name=="mesh.frag" },
            { kViewSet,     kTemporalRigidBinding,   "readonly buffer",
                                                        name=="mesh.vert" },
            { kMaterialSet, kMaterialScalarsBinding, "uniform",          isFrag },
        };
        for (const auto& c : checks) {
            if (!c.shouldExist) continue;
            if (!hasBindingForBlock(expandedSrc, c.set, c.binding, c.keyword)) {
                std::ostringstream d;
                d << "missing layout(set=" << c.set
                  << ", binding=" << c.binding
                  << ") " << c.keyword
                  << " block (declared in RenderSchema.h)";
                out.push_back({ name, "missing-binding", d.str() });
            }
        }

        // ── 2. Material-texture sampler inventory (mesh.frag) ───────────
        // Five samplers are live today; six future KHR slots are Reserved.
        // Live = must be declared; Reserved = must NOT be declared until the
        // Engine descriptor layout grows to match.
        if (isFrag && name == "mesh.frag") {
            for (const auto& slot : kMaterialTextureSlots) {
                if (slot.state == MaterialTextureSlotState::Implemented) {
                    if (!hasBindingForBlock(src, kMaterialSet, slot.binding,
                                            "uniform sampler2D")) {
                        std::ostringstream d;
                        d << "missing live material sampler '" << slot.name
                          << "' at layout(set=" << kMaterialSet
                          << ", binding=" << slot.binding
                          << ") — part of the five-slot Engine layout";
                        out.push_back({ name, "missing-material-sampler", d.str() });
                    }
                } else {
                    if (hasBindingForBlock(src, kMaterialSet, slot.binding,
                                           "uniform sampler")) {
                        std::ostringstream d;
                        d << "reserved material sampler '" << slot.name
                          << "' declared at layout(set=" << kMaterialSet
                          << ", binding=" << slot.binding
                          << ") before Engine descriptor layout support exists";
                        out.push_back({ name, "reserved-material-sampler-live", d.str() });
                    }
                }
            }
        }

        // ── 3. Push-constant block ───────────────────────────────────────
        if (!hasPushConstantBlock(src)) {
            out.push_back({ name, "missing-push-constant",
                "no `layout(push_constant) uniform { ... }` block — pipeline "
                "pushes MeshPushConstantBlock and the shader will read garbage" });
        }

        // ── 4. Light-array size (mesh.frag only — shadow.vert has no LightsBlock)
        if (isFrag && name == "mesh.frag") {
            if (!lightArraySizeOk(src, kMaxActiveLights)) {
                std::ostringstream d;
                d << "lights[N] does not match kMaxActiveLights (" << kMaxActiveLights
                  << ") — divergence silently truncates or over-reads the LightsBlock UBO";
                out.push_back({ name, "light-array-mismatch", d.str() });
            }
        }

        // ── 5. Kernel-consumption pins (mesh.frag) ───────────────────────
        // Each feature toggle on the host side must have a corresponding
        // shader-side consumer. If the call or identifier is deleted the
        // toggle silently becomes a no-op; these pins catch that class of
        // regression without reading full SPIR-V.
        if (isFrag && name == "mesh.frag") {
            // Phase 3.7+ §7.4 — refraction
            if (src.find("opaqueSceneMap") == std::string::npos)
                out.push_back({ "mesh.frag", "missing-opaque-scene-sample",
                    "no `opaqueSceneMap` reference — "
                    "RenderQuality::refractionEnabled toggles a kernel "
                    "mesh.frag must implement; otherwise the captured "
                    "opaque-scene copy is silently never sampled" });

            // Phase 3.7+ — IBL gate + cube samples
            static const KeywordPin kIBLPins[] = {
                { "envIrradianceMap", "missing-env-irradiance-sample",
                    "no `envIrradianceMap` reference — "
                    "RenderQuality::envIBLEnabled toggles a kernel "
                    "mesh.frag must implement; otherwise the prefiltered "
                    "irradiance cube is silently never sampled" },
                { "envRadianceMap", "missing-env-radiance-sample",
                    "no `envRadianceMap` reference — "
                    "RenderQuality::envIBLEnabled toggles a kernel "
                    "mesh.frag must implement; otherwise the prefiltered "
                    "radiance cube is silently never sampled" },
                { "envIBLActive", "missing-env-ibl-gate",
                    "no `envIBLActive` reference — "
                    "atmos.atmosControl.z is the host's IBL on/off gate; "
                    "without it the analytical-sky ↔ IBL bit-identical "
                    "guarantee for envIBLEnabled = false is silently broken" },
                // Phase 3.7+ — split-sum and multi-scatter BRDF kernels
                { "envBRDF_LutFree", "missing-env-brdf-splitsum",
                    "no `envBRDF_LutFree` reference — "
                    "the Karis split-sum analytic BRDF is the IBL-active "
                    "ambient specular kernel; reverting to "
                    "`F0 * (1 - roughness)` silently drops the Fresnel-bias "
                    "and horizon falloff terms required by the split-sum approximation" },
                { "envBRDFTerms_LutFree", "missing-env-multiscatter-compensation",
                    "no `envBRDFTerms_LutFree` reference — "
                    "the Fdez-Aguera 2019 multi-scatter combine relies on "
                    "the bare split-sum AB pair (Ess = AB.x + AB.y); "
                    "reverting to single-scatter alone silently drops the "
                    "missing-energy `Fms·Ems` term and rough metals lose ~30% "
                    "of their ambient brightness" },
            };
            checkKeywordPins(expandedSrc, "mesh.frag", kIBLPins,
                             std::size(kIBLPins), out);

            // KHR_materials_clearcoat — clearcoat-normal kernel consumption
            // (slice clearcoat-normal-tex). The material-slot loop above
            // proves the sampler is *declared* at binding 16; these pins
            // defend the two consumption sites the spec demands. A future
            // edit could leave the sampler declared yet stop sampling it
            // (pin #1) or stop threading the resulting `Ncc` into the
            // clearcoat-lobe dot products (pin #2) — either silently
            // reverts the lobe to using the base-perturbed normal, which
            // is non-spec for KHR_materials_clearcoat.
            static const KeywordPin kClearcoatPins[] = {
                { "texture(clearcoatNormalSampler", "missing-clearcoat-normal-sample",
                    "no `texture(clearcoatNormalSampler` call — "
                    "KHR_materials_clearcoat declares clearcoatNormalTexture "
                    "at material binding 16; mesh.frag must sample it or "
                    "the slot is silently never read and clearcoatNormalScale "
                    "(packed in ccSheenAniso.w) becomes inert" },
                { "dot(Ncc,", "missing-clearcoat-normal-consumption",
                    "no `dot(Ncc,` reference — "
                    "KHR_materials_clearcoat requires the clearcoat lobe to "
                    "use its own perturbed normal `Ncc` for ccNoV/ccNoL/ccNoH; "
                    "without these dot-products the lobe silently falls back "
                    "to the base-perturbed normal `N` and loses spec compliance" },
            };
            checkKeywordPins(expandedSrc, "mesh.frag", kClearcoatPins,
                             std::size(kClearcoatPins), out);

            // KHR_materials_anisotropy — sampler consumption pin (slice
            // anisotropy-sampler-pin). The slot-declaration check (section 2)
            // proves binding 17 is declared; these pins defend the two
            // consumption sites the spec demands. A future edit could leave
            // the sampler declared yet stop sampling it (pin #1) or stop
            // applying the texel's B-channel strength modulation (pin #2) —
            // either silently makes the per-texel anisotropy override inert
            // for any glTF asset that ships KHR_materials_anisotropy with
            // anisotropyTexture.
            static const KeywordPin kAnisotropyPins[] = {
                { "texture(anisotropySampler", "missing-anisotropy-sample",
                    "no `texture(anisotropySampler` call — "
                    "KHR_materials_anisotropy declares anisotropyTexture "
                    "at material binding 17; mesh.frag must sample it or "
                    "the slot is silently never read and the per-texel "
                    "direction+strength override becomes inert" },
                { "anisoTex.b", "missing-anisotropy-strength-modulation",
                    "no `anisoTex.b` reference — "
                    "the anisotropy texture's B channel is the per-texel "
                    "strength multiplier on anisotropyStrength; without it "
                    "any authored non-1.0 B value is silently ignored, "
                    "violating KHR_materials_anisotropy §4.3" },
            };
            checkKeywordPins(expandedSrc, "mesh.frag", kAnisotropyPins,
                             std::size(kAnisotropyPins), out);

            // Specular anti-aliasing — normal-map firefly mitigation. The
            // shader intentionally folds screen-space normal variation into
            // effective roughness before GGX/IBL evaluation. Removing this
            // helper silently reopens the white-speckle/shimmer class on
            // high-frequency normal maps.
            static const KeywordPin kNormalAAPins[] = {
                { "roughnessWithNormalAA", "missing-normal-roughness-aa",
                    "no `roughnessWithNormalAA` reference — "
                    "mesh.frag must raise effective roughness for high "
                    "screen-space normal variation to reduce specular "
                    "fireflies on high-frequency normal maps" },
                { "dFdx", "missing-normal-derivative-aa",
                    "no `dFdx` reference — "
                    "normal-roughness AA must measure screen-space normal "
                    "derivatives instead of applying a flat roughness bias" },
            };
            checkKeywordPins(expandedSrc, "mesh.frag", kNormalAAPins,
                             std::size(kNormalAAPins), out);

            // PCSS shadow filtering — kernel-consumption pins (slice
            // pcss-validator-pin). ShadowFilterMode=4 (Ultra default) runs
            // the two-pass blocker-search + adaptive-PCF algorithm. A future
            // edit could remove `pcssBlockerSearch` (stranding the shadow
            // path to a simpler filter) or `currentShadowFilterMode` (hard-
            // coding a mode and bypassing the ShadowFilterMode uniform) —
            // either silently demotes Ultra-tier shadows without a build error.
            static const KeywordPin kPCSSPins[] = {
                { "pcssBlockerSearch", "missing-pcss-blocker-search",
                    "no `pcssBlockerSearch` function — "
                    "ShadowFilterMode=4 (Ultra default) requires the PCSS "
                    "two-pass blocker-search; its removal silently demotes "
                    "all Ultra-tier shadows to a cheaper filter without a "
                    "compile error or validation failure" },
                { "currentShadowFilterMode", "missing-shadow-filter-dispatch",
                    "no `currentShadowFilterMode` call — "
                    "the shadow-filter dispatch reads the ShadowFilterMode "
                    "push-constant to select PCF/PCSS at runtime; removing "
                    "it hard-codes a single filter mode and silently ignores "
                    "the quality tier requested by the host" },
            };
            checkKeywordPins(expandedSrc, "mesh.frag", kPCSSPins,
                             std::size(kPCSSPins), out);

            // Phase 3.8 — weather / wetness support
            static const KeywordPin kWeatherPins[] = {
                { "weatherParams", "missing-weather-params",
                    "no `weatherParams` reference — "
                    "ViewBlock now carries weather parameters at the tail; "
                    "mesh.frag uses it for global wetness material override" },
                { "windParams", "missing-wind-params",
                    "no `windParams` reference — "
                    "ViewBlock now carries wind parameters at the tail for procedural foliage sway" },
            };
            checkKeywordPins(expandedSrc, "mesh.frag", kWeatherPins, std::size(kWeatherPins), out);

            // Direct-forward presentation output stage (no composition pass).
            static const KeywordPin kDirectOutputPins[] = {
                { "presentParams", "missing-present-params",
                    "no `presentParams` reference — ViewBlock carries the direct output "
                    "exposure/curve/dither at the tail (mgfx::pbr::ViewBlock::presentParams)" },
                { "MGFX_MESH_DIRECT_OUTPUT", "missing-direct-output-gate",
                    "no MGFX_MESH_DIRECT_OUTPUT gate — the direct-forward variant must be "
                    "selected by define, not by a duplicated mesh shader" },
                { "presentDirect(", "missing-present-direct",
                    "no `presentDirect(` call — lib/present_direct.glsl owns the "
                    "exposure + tonemap + dither output stage" },
            };
            checkKeywordPins(expandedSrc, "mesh.frag", kDirectOutputPins,
                             std::size(kDirectOutputPins), out);

            // Early-Z rasterizer segregation: mesh.frag must never assign
            // gl_FragDepth (which forces OpExecutionMode DepthReplacing and
            // disables Early-Z + ZCULL across all opaque/translucent surfaces)
            // and must declare `layout(early_fragment_tests) in;` when
            // MGFX_MESH_ALPHA_MASK == 0.
            if (expandedSrc.find("gl_FragDepth =") != std::string::npos) {
                out.push_back({ "mesh.frag", "unexpected-frag-depth",
                    "mesh.frag must not write gl_FragDepth; implicit depth replacement "
                    "belongs exclusively to implicit_gbuffer.frag so surface pipelines preserve Early-Z" });
            }
            if (expandedSrc.find("layout(early_fragment_tests) in;") == std::string::npos ||
                expandedSrc.find("#if MGFX_MESH_ALPHA_MASK") == std::string::npos) {
                out.push_back({ "mesh.frag", "missing-early-z-segregation",
                    "mesh.frag must declare `layout(early_fragment_tests) in;` for solid/translucent "
                    "variants and gate `discard` behind `#if MGFX_MESH_ALPHA_MASK`" });
            }
        }

        // ── 6. Stale .spv ────────────────────────────────────────────────
        checkFreshSpv(name, p, spvDir, out);
    }

    const fs::path igf = shaderDir / "implicit_gbuffer.frag";
    if (sources.exists(igf)) {
        const std::string src = sources.readFile(igf);
        if (!hasBindingForBlock(src, kViewSet, kViewBinding, "uniform"))
            out.push_back({ "implicit_gbuffer.frag", "missing-view-block",
                "implicit G-buffer injection requires ViewBlock at set=0 binding=2" });
        if (!hasBindingForBlock(src, kMaterialSet, kMaterialScalarsBinding, "uniform"))
            out.push_back({ "implicit_gbuffer.frag", "missing-material-scalars",
                "implicit G-buffer injection requires MaterialScalars at set=1 binding=0" });
        if (!hasBindingForBlock(src, kMaterialSet, kAlbedoBinding, "uniform sampler") ||
            !hasBindingForBlock(src, kMaterialSet, kNormalBinding, "uniform sampler") ||
            !hasBindingForBlock(src, kMaterialSet, kMraoBinding, "uniform sampler") ||
            !hasBindingForBlock(src, kMaterialSet, kOcclusionBinding, "uniform sampler"))
            out.push_back({ "implicit_gbuffer.frag", "missing-gbuffer-samplers",
                "implicit G-buffer injection requires albedo/normal/MR/occlusion samplers at set=1 bindings 1,2,3,5" });
        if (!hasPushConstantBlock(src))
            out.push_back({ "implicit_gbuffer.frag", "missing-push-constant",
                "implicit_gbuffer.frag requires push_constant block matching MeshPushConstantBlock" });
        if (src.find("gl_FragDepth =") == std::string::npos)
            out.push_back({ "implicit_gbuffer.frag", "missing-frag-depth",
                "implicit_gbuffer.frag must project linear hit distance into gl_FragDepth" });
        if (requirements.implicitGBuffer)
            checkFreshSpv("implicit_gbuffer.frag", igf, spvDir, out);
    }

    const fs::path whf = shaderDir / "water_heightfield_surface.comp";
    if (sources.exists(whf)) {
        const std::string src = sources.readFile(whf);
        if (!hasBindingForBlock(src, 0U, 0U, "readonly buffer") ||
            !hasBindingForBlock(src, 0U, 1U, "readonly buffer") ||
            !hasBindingForBlock(src, 0U, 2U, "writeonly buffer"))
            out.push_back({ "water_heightfield_surface.comp", "missing-storage-bindings",
                "water_heightfield_surface.comp requires set=0 bindings 0,1 (readonly) and 2 (writeonly)" });
        if (!hasPushConstantBlock(src))
            out.push_back({ "water_heightfield_surface.comp", "missing-push-constant",
                "water_heightfield_surface.comp requires 48-byte PushConstants block" });
        if (src.find("writeSkirtPair") == std::string::npos)
            out.push_back({ "water_heightfield_surface.comp", "missing-skirt-extrusion",
                "water_heightfield_surface.comp must extrude 4-sided volumetric water skirts" });
        checkFreshSpv("water_heightfield_surface.comp", whf, spvDir, out);
    }
}

// ─── Sky GLSL parity (lib/atmosphere.glsl + mesh.frag fence) ─────────────
//
// Two contract pins (skyglslparity slice):
//
//   missing-sky-glsl-canonical  — `shaders/lib/atmosphere.glsl` exists and
//       contains every identifier the host `pbr::sampleAtmosphere` gradient
//       branch reads (checked inside the function declaration body, not the
//       whole file, so header-comment mentions don't count).
//
//   missing-sky-celestial-fence — neither the canonical file nor
//       mesh.frag's `sampleAnalyticalSky` body mentions any celestial
//       identifier. Codifies the scope-cut: celestial augments ship
//       host-side only until a Phase-4 procedural-sky GLSL pass needs them.
//
void validateSkyGlslParity(const fs::path& shaderDir, SourceInspection& sources, Failures& out) {
    const fs::path canonical = shaderDir / "lib" / "atmosphere.glsl";
    std::string canonicalSrc;

    if (!sources.exists(canonical)) {
        out.push_back({ "lib/atmosphere.glsl", "missing-sky-glsl-canonical",
            "canonical GLSL form of pbr::sampleAtmosphere (gradient branch) "
            "is missing — Atmosphere.h promises this file as the "
            "host↔shader parity-test target" });
    } else {
        canonicalSrc = sources.readFile(canonical);

        // Pin required identifiers inside the function declaration body only
        // (not in comment blocks outside it).
        const std::regex sigRx(R"(\bvec3\s+sampleAnalyticalSky\s*\()");
        const std::string declChunk = extractFunctionDeclaration(canonicalSrc, sigRx);
        static const char* kRequired[] = {
            "sampleAnalyticalSky", "horizonTint", "zenithTint", "groundTint", "worldRadiance",
        };
        for (const char* id : kRequired) {
            if (declChunk.find(id) == std::string::npos) {
                std::ostringstream d;
                d << "canonical sky GLSL is missing identifier `" << id
                  << "` — pbr::sampleAtmosphere reads it, the GLSL twin must too";
                out.push_back({ "lib/atmosphere.glsl", "missing-sky-glsl-canonical", d.str() });
            }
        }
    }

    // Celestial fence — celestial tokens must not appear in the gradient-only
    // sky surface (neither the canonical file nor mesh.frag's body).
    static const char* kCelestial[] = {
        "auroraStrength", "galacticBandNormal",
        "starDensity", "starBrightness", "starTwinkleRate",
    };
    auto fence = [&](const std::string& src, const char* path) {
        for (const char* tok : kCelestial) {
            if (src.find(tok) != std::string::npos) {
                std::ostringstream d;
                d << "celestial identifier `" << tok
                  << "` leaked into the gradient-only sky GLSL surface "
                     "(scope cut documented in celestial-augments-2026-04-29.md)";
                out.push_back({ path, "missing-sky-celestial-fence", d.str() });
            }
        }
    };

    if (!canonicalSrc.empty()) fence(canonicalSrc, "lib/atmosphere.glsl");

    // Scan only the body of mesh.frag's sampleAnalyticalSky — a future
    // Phase-4 GLSL port elsewhere in the file or a comment block referencing
    // the fence by name must not falsely fire.
    //
    // Additionally pin the 3-tint contract (meshfrag-atmosphere-3tint slice).
    // mesh.frag's `sampleAnalyticalSky(vec3)` wrapper must take exactly one
    // of two forms:
    //   (A) Delegate path: `#include "lib/atmosphere.glsl"` is present at
    //       file scope AND the wrapper body threads all three tints
    //       (`horizonTint`, `zenithTint`, `groundTint`) into the canonical
    //       5-arg overload.
    //   (B) Inline path: the wrapper body inlines the full 3-tint math —
    //       references all three tints AND `worldRadiance`.
    // Either form proves the legacy 2-tint horizon/zenith mix is gone. The
    // earlier `groundTint`-only check passed any body that mentioned the
    // identifier in a comment or dead branch; this is a strict tightening.
    const fs::path meshFragPath = shaderDir / "mesh.frag";
    if (sources.exists(meshFragPath)) {
        const std::string meshSrc = sources.readFile(meshFragPath);
        const std::regex sigRx(R"(\bvec3\s+sampleAnalyticalSky\s*\()");
        const std::string declChunk = extractFunctionDeclaration(meshSrc, sigRx);
        if (!declChunk.empty()) {
            fence(declChunk, "mesh.frag");

            const bool hasCanonicalInclude =
                meshSrc.find("#include \"lib/atmosphere.glsl\"") != std::string::npos;
            const bool refsHorizon = declChunk.find("horizonTint") != std::string::npos;
            const bool refsZenith  = declChunk.find("zenithTint")  != std::string::npos;
            const bool refsGround  = declChunk.find("groundTint")  != std::string::npos;
            const bool refsAllThreeTints = refsHorizon && refsZenith && refsGround;
            const bool refsWorldRadiance =
                declChunk.find("worldRadiance") != std::string::npos;

            const bool delegates       = hasCanonicalInclude && refsAllThreeTints;
            const bool inlinesFullMath = refsAllThreeTints && refsWorldRadiance;

            if (!delegates && !inlinesFullMath) {
                out.push_back({ "mesh.frag", "missing-sky-glsl-canonical",
                    "mesh.frag::sampleAnalyticalSky no longer satisfies the "
                    "3-tint contract — it neither `#include`s "
                    "`lib/atmosphere.glsl` while threading all three "
                    "{horizonTint, zenithTint, groundTint} into the canonical "
                    "overload, nor inlines the full "
                    "{horizonTint, zenithTint, groundTint, worldRadiance} math "
                    "(slice meshfrag-atmosphere-3tint)" });
            }

            // Pin: redundant-worldradiance-mul (slice
            // meshfrag-worldradiance-doublemul-fix).
            //
            // The 1-arg `sampleAnalyticalSky(vec3)` wrapper already applies
            // `worldRadiance` via the canonical 5-arg overload's
            // `* worldRadiance` return (lib/atmosphere.glsl). Any call site
            // that multiplies the wrapper output by `atmos.horizonTint.a`
            // (the std140-packed worldRadiance) or by an aliased
            // `worldRadiance` re-applies the scalar and produces a
            // worldRadiance² ambient — invisible at the default 1.0 but
            // breaking the cross-tier baseline contract for any tuned
            // value. Pin guards the analytical-fallback `else`-branch in
            // main() but applies whole-file: there is no legitimate site
            // for the doubled multiplication.
            //
            // Regex covers up to one level of paren nesting in the call
            // argument so `sampleAnalyticalSky(reflect(-V, N))` matches.
            // The wrapper body's own call to the 5-arg overload ends with
            // `, atmos.horizonTint.a)` followed by `;` — no `*` after the
            // closing paren — so it does not match.
            static const std::regex doubleMulRx(
                R"(sampleAnalyticalSky\([^()]*(?:\([^()]*\)[^()]*)*\)\s*\*\s*(?:atmos\.horizonTint\.a|worldRadiance)\b)");
            if (std::regex_search(meshSrc, doubleMulRx)) {
                out.push_back({ "mesh.frag", "redundant-worldradiance-mul",
                    "analytical-sky fallback re-applies worldRadiance — the "
                    "1-arg `sampleAnalyticalSky` wrapper already carries it "
                    "via the canonical 5-arg overload's `* worldRadiance` in "
                    "lib/atmosphere.glsl. A call site that multiplies the "
                    "wrapper output by `atmos.horizonTint.a` (or its alias "
                    "`worldRadiance`) produces worldRadiance² ambient and "
                    "diverges Basic/Standard from the IBL-active tier "
                    "(slice meshfrag-worldradiance-doublemul-fix)" });
            }
        }
    }
}

// ─── Post-process pipeline (post.frag / post.vert) ───────────────────────
//
// post.frag owns the entire post-process timeline: tonemap dispatch, bloom
// composite, vignette, SSAO/GTAO, SSR, volumetric fog, FXAA. Each feature
// toggles via a push-constant strength field; the validator pins both the
// field reference (so push-block layout drift is caught) and, for complex
// branches, the function name (so silently deleting the implementation
// while leaving the field is caught).
void validatePostPipeline(const fs::path& shaderDir,
                           const fs::path& spvDir,
                           SourceInspection& sources, Failures& out) {
    const fs::path p = shaderDir / "post.frag";
    if (!sources.exists(p)) return;
    const std::string src = sources.readFile(p);
    const std::string expandedSrc = sources.readShaderWithIncludes(p);

    // HDR input sampler.
    if (!hasBindingForBlock(src, kPostHdrSet, kPostHdrBinding, "uniform sampler")) {
        std::ostringstream d;
        d << "missing layout(set=" << kPostHdrSet << ", binding=" << kPostHdrBinding
          << ") sampler2D — post.frag must sample the HDR offscreen";
        out.push_back({ "post.frag", "missing-binding", d.str() });
    }

    // Bloom input sampler.
    if (!hasBindingForBlock(src, kPostHdrSet, kPostBloomBinding, "uniform sampler")) {
        std::ostringstream d;
        d << "missing layout(set=" << kPostHdrSet << ", binding=" << kPostBloomBinding
          << ") sampler2D — post.frag must sample bloom mip 0";
        out.push_back({ "post.frag", "missing-bloom-binding", d.str() });
    }

    // The optional resolve has its own module: specialization of post.frag
    // alone does not narrow static descriptor use to the two resolve bindings.
    const fs::path resolvePath = shaderDir / "post_fxaa_resolve.frag";
    if (!sources.exists(resolvePath)) {
        out.push_back({ "post_fxaa_resolve.frag", "missing-shader",
            "composed FXAA requires its dedicated resolve module" });
    } else {
        const std::string resolveSource = sources.readFile(resolvePath);
        if (!hasBindingForBlock(resolveSource, kPostHdrSet, kPostComposedBinding, "uniform sampler")) {
            out.push_back({ "post_fxaa_resolve.frag", "missing-composed-binding",
                "resolve must sample the transfer-unencoded composed AA signal" });
        }
        if (!hasBindingForBlock(resolveSource, kPostHdrSet, kPostSettingsBinding, "uniform PostProcessSettings")) {
            out.push_back({ "post_fxaa_resolve.frag", "missing-settings-binding",
                "resolve must use the frozen per-view FXAA settings" });
        }
        checkFreshSpv("post_fxaa_resolve.frag", resolvePath, spvDir, out);
    }

    // Depth sampler (SSAO).
    if (!hasBindingForBlock(src, kPostHdrSet, kPostDepthBinding, "uniform sampler")) {
        std::ostringstream d;
        d << "missing layout(set=" << kPostHdrSet << ", binding=" << kPostDepthBinding
          << ") sampler2D — post.frag must sample the depth attachment for SSAO";
        out.push_back({ "post.frag", "missing-depth-binding", d.str() });
    }

    // Normal G-buffer sampler (SSR).
    if (!hasBindingForBlock(src, kPostHdrSet, kPostNormalBinding, "uniform sampler")) {
        std::ostringstream d;
        d << "missing layout(set=" << kPostHdrSet << ", binding=" << kPostNormalBinding
          << ") sampler2D — post.frag must sample the normal G-buffer for SSR";
        out.push_back({ "post.frag", "missing-normal-binding", d.str() });
    }

    // 3D Froxel volumetric fog sampler (Phase G2.3).
    if (!hasBindingForBlock(src, kPostHdrSet, kPostFroxelFogBinding, "uniform sampler3D")) {
        std::ostringstream d;
        d << "missing layout(set=" << kPostHdrSet << ", binding=" << kPostFroxelFogBinding
          << ") sampler3D — post.frag must bind froxelFogMap";
        out.push_back({ "post.frag", "missing-froxel-fog-binding", d.str() });
    }

    if (!hasPushConstantBlock(src))
        out.push_back({ "post.frag", "missing-push-constant",
            "no `layout(push_constant) uniform { ... }` block — "
            "post pipeline pushes PostProcessPushConstantBlock" });

    // Keyword pins — every toggled feature the host wires through the push
    // block must have a corresponding shader-side reference. A missing token
    // means the toggle is silently inert or the layout drifted.
    static const KeywordPin kPostPins[] = {
        { "viewportOrigin", "missing-post-viewport-origin",
          "post.frag must consume the appended view-local pixel origin" },
        // ── Tonemap dispatch
        { "curveId",             "missing-curve-dispatch",
          "no `curveId` reference — TonemapCurve enum dispatch is the "
          "contract between Tonemap.h and post.frag" },
        // ── Bloom
        { "bloomStrength",       "missing-bloom-strength",
          "no `bloomStrength` reference — "
          "PostProcessPushConstantBlock layout drift would re-purpose the slot" },
        { "ssrRoughBlur",        "missing-ssr-rough-blur",
          "no `ssrRoughBlur` reference — "
          "PostProcessPushConstantBlock declares ssrRoughBlur after aoMode; "
          "the GLSL struct `Push` must match the C++ ABI exactly." },
        { "ssgiStrength",        "missing-ssgi-strength",
          "no `ssgiStrength` reference — "
          "PostProcessSettingsUBO declares ssgiStrength after ssrRoughBlur; "
          "the GLSL struct `Push` must match the C++ ABI exactly." },
        { "ssgiRadius",        "missing-ssgi-radius",
          "no `ssgiRadius` reference — "
          "PostProcessSettingsUBO declares ssgiRadius after ssgiStrength; "
          "the GLSL struct `Push` must match the C++ ABI exactly." },
        { "ssgiMaxSteps",        "missing-ssgi-max-steps",
          "no `ssgiMaxSteps` reference — "
          "PostProcessSettingsUBO declares ssgiMaxSteps after ssgiRadius; "
          "the GLSL struct `Push` must match the C++ ABI exactly." },
        { "ssgiEnabled",        "missing-ssgi-enabled",
          "no `ssgiEnabled` reference — "
          "PostProcessSettingsUBO declares ssgiEnabled after ssgiMaxSteps; "
          "the GLSL struct `Push` must match the C++ ABI exactly." },
        { "fxaaStrength",        "missing-fxaa-strength",
          "no `fxaaStrength` reference — "
          "PostProcessSettingsUBO declares fxaaStrength; " },
        { "vignetteStrength",    "missing-vignette",
          "no `vignetteStrength` reference — "
          "PostProcessPushConstantBlock declares vignette params after bloomStrength; "
          "post.frag must read them" },
        // ── SSAO depth + strength (Phase 3.5)
        { "aoStrength",          "missing-ao-strength",
          "no `aoStrength` reference — "
          "PostProcessPushConstantBlock declares aoStrength after vignetteOuter; "
          "post.frag must read it" },
        // ── GTAO kernel + mode dispatcher (Phase 3.7)
        { "gtaoFactor",          "missing-gtao-kernel",
          "no `gtaoFactor` function — "
          "RenderQuality::ambientOcclusionMode declares a GTAO branch; "
          "post.frag must implement it" },
        { "pc.aoMode",           "missing-ao-mode-dispatch",
          "no `pc.aoMode` reference — "
          "PostProcessPushConstantBlock now carries aoMode at the kAoMode* slot; "
          "post.frag must dispatch on it so the host's mode selection picks a kernel" },
        // ── SSR roughness-aware mip blur (Phase 3.7+)
        { "ssrRoughBlur",        "missing-ssr-rough-blur",
          "no `ssrRoughBlur` reference — "
          "PostProcessPushConstantBlock declares ssrRoughBlur after aoMode; "
          "post.frag must read it" },
        { "textureLod",          "missing-mip-blur-sampler",
          "no `textureLod` call — "
          "the engine binds bloom's full-mip view at binding 1; "
          "post.frag must sample with `textureLod` to reach non-zero mips for SSR blur" },
        // ── SSR strength + world-pos reconstruct (Phase 3.6)
        { "ssrStrength",         "missing-ssr-strength",
          "no `ssrStrength` reference — "
          "PostProcessPushConstantBlock declares ssrStrength after aoRadius; "
          "post.frag must read it" },
        { "invViewProjection",   "missing-inv-view-projection",
          "no `invViewProjection` reference — "
          "ViewBlock now carries invViewProjection at the tail; "
          "post.frag uses it for SSR world-pos reconstruct" },
        // ── Volumetric / atmospheric-perspective fog (Phase 3.7+)
        { "volParams",           "missing-vol-params",
          "no `volParams` reference — "
          "ViewBlock now carries volParams + volTint at the tail; "
          "post.frag uses them for height-fog + atmospheric perspective" },
        { "sunDirParam",         "missing-sun-dir-param",
          "no `sunDirParam` reference — "
          "ViewBlock now carries sunDirParam + sunColorScatter for Mie in-scattering; "
          "post.frag's applyHeightFog must consume them or the sun halo is silently dead" },
        // ── FXAA (Phase 3.7+)
        { "fxaaStrength",        "missing-fxaa-strength",
          "no `fxaaStrength` reference — "
          "PostProcessPushConstantBlock declares fxaaStrength after ssrRoughBlur; "
          "post.frag must read it" },
        { "applyFXAA",           "missing-fxaa-kernel",
          "no `applyFXAA` function — "
          "RenderQuality::antialiasingFXAA toggles a kernel "
          "post.frag must implement; otherwise the FXAA push fields are silently inert" },
        // ── Fisheye Lens Distortion (Phase 43)
        { "fisheyeStrength",     "missing-fisheye-strength",
          "no `fisheyeStrength` reference — "
          "PostProcessSettingsUBO declares fisheyeStrength; "
          "post.frag must read it" },
        { "applyFisheye",        "missing-fisheye-kernel",
          "no `applyFisheye` call — "
          "post.frag must apply fisheye distortion to the UVs" },
        // ── TV Static (Phase 44)
        { "tvStaticStrength",    "missing-tvstatic-strength",
          "no `tvStaticStrength` reference — "
          "PostProcessSettingsUBO declares tvStaticStrength; "
          "post.frag must read it" },
        { "applyTvStatic",       "missing-tvstatic-kernel",
          "no `applyTvStatic` call — "
          "post.frag must apply tv static noise" },
        // ── Chromatic Aberration (Phase 3.9)
        { "chromaticAberrationStrength", "missing-chromatic-aberration-strength",
          "no `chromaticAberrationStrength` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        { "time",                "missing-time-parameter",
          "no `time` reference — "
          "PostProcessPushConstantBlock declares it for animated noise; post.frag must read it" },
        // ── Lens Flares (Phase 4.0)
        { "lensFlareStrength",   "missing-lens-flare-strength",
          "no `lensFlareStrength` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        // ── Depth of Field (Phase 4.1)
        { "dofStrength",         "missing-dof-strength",
          "no `dofStrength` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        // ── God Rays (Phase 4.2)
        { "godRaysStrength",     "missing-god-rays-strength",
          "no `godRaysStrength` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        // ── Outlines (Phase 4.4)
        { "outlineStrength",     "missing-outline-strength",
          "no `outlineStrength` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        // ── Retro CRT (Phase 4.5)
        { "retroCrtStrength",    "missing-retro-crt-strength",
          "no `retroCrtStrength` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        // ── Phosphor Mask
        { "phosphorMaskStrength",    "missing-phosphor-mask-strength",
          "no `phosphorMaskStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "pixelSortStrength", "missing-pixelsort-strength",
          "no `pixelSortStrength` reference — "
          "PostProcessSettingsUBO declares pixelSortStrength" },
        { "pixelSortThreshold", "missing-pixelsort-threshold",
          "no `pixelSortThreshold` reference — "
          "PostProcessSettingsUBO declares pixelSortThreshold" },
        { "applyPixelSort", "missing-pixelsort-kernel",
          "no `applyPixelSort` call — "
          "post.frag must implement the pixel sort kernel" },
        // ── Sepia (Phase 69.0)
        { "sepiaStrength", "missing-sepia-strength",
          "no `sepiaStrength` reference — "
          "PostProcessSettingsUBO declares sepiaStrength" },
        { "applySepia", "missing-sepia-kernel",
          "no `applySepia` call — "
          "post.frag must implement the sepia tone kernel" },
        // ── Solarize (Phase 70.0)
        { "solarizeStrength", "missing-solarize-strength",
          "no `solarizeStrength` reference — "
          "PostProcessSettingsUBO declares solarizeStrength" },
        { "applySolarize", "missing-solarize-kernel",
          "no `applySolarize` call — "
          "post.frag must implement the solarize kernel" },
        // ── Underwater (Phase 71.0)
        { "underwaterStrength", "missing-underwater-strength",
          "no `underwaterStrength` reference — "
          "PostProcessSettingsUBO declares underwaterStrength" },
        { "applyUnderwaterUV", "missing-underwater-uv",
          "no `applyUnderwaterUV` call — "
          "post.frag must implement the underwater UV kernel" },
        { "applyUnderwaterColor", "missing-underwater-color",
          "no `applyUnderwaterColor` call — "
          "post.frag must implement the underwater color kernel" },
        // ── CCTV (Phase 72.0)
        { "cctvStrength", "missing-cctv-strength",
          "no `cctvStrength` reference — "
          "PostProcessSettingsUBO declares cctvStrength" },
        { "applyCCTV", "missing-cctv-kernel",
          "no `applyCCTV` call — "
          "post.frag must implement the CCTV kernel" },
        // ── Harmonic Logarithmic Field (Phase 74.0)
        { "harmonicFieldStrength", "missing-harmonicfield-strength",
          "no `harmonicFieldStrength` reference — PostProcessSettingsUBO declares it" },
        { "harmonicFieldScale", "missing-harmonicfield-scale",
          "no `harmonicFieldScale` reference — PostProcessSettingsUBO declares it" },
        { "harmonicFieldSpeed", "missing-harmonicfield-speed",
          "no `harmonicFieldSpeed` reference — PostProcessSettingsUBO declares it" },
        { "applyHarmonicField", "missing-harmonicfield-kernel",
          "no `applyHarmonicField` call — post.frag must compose the procedural field" },
        // ── Infrared (Phase 64.0)
        { "infraredStrength",    "missing-infrared-strength",
          "no `infraredStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        // ── Technicolor (Phase 65.0)
        { "technicolorStrength", "missing-technicolor-strength",
          "no `technicolorStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        // ── Drunk Vision (Phase 66.0)
        { "drunkVisionStrength", "missing-drunkvision-strength",
          "no `drunkVisionStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "applyDrunkVisionUV", "missing-drunkvision-kernel",
          "no `applyDrunkVisionUV` function — "
          "post.frag must implement the drunk vision kernel" },
        // ── Droste Effect (Phase 67.0)
        { "drosteStrength", "missing-droste-strength",
          "no `drosteStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "drosteZoom", "missing-droste-zoom",
          "no `drosteZoom` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "drosteFrequency", "missing-droste-frequency",
          "no `drosteFrequency` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "applyDrosteUV", "missing-droste-kernel",
          "no `applyDrosteUV` function — "
          "post.frag must implement the droste kernel" },
        // ── Kuwahara (Phase 10.0)
        { "kuwaharaStrength",    "missing-kuwahara-strength",
          "no `kuwaharaStrength` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        // ── Night Vision (Phase 12.0)
        { "nightVisionColorAndStrength", "missing-night-vision-strength",
          "no `nightVisionColorAndStrength` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        // ── Scanner Vision (Phase 14.0)
        { "scannerVisionRadius", "missing-scanner-vision-radius",
          "no `scannerVisionRadius` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        { "scannerVisionThickness", "missing-scanner-vision-thickness",
          "no `scannerVisionThickness` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        { "scannerVisionColor", "missing-scanner-vision-color",
          "no `scannerVisionColor` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        // ── SSCS (Phase 16.0)
        { "contactShadowsStrength", "missing-sscs-strength",
          "no `contactShadowsStrength` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        { "contactShadowsRayLength", "missing-sscs-ray-length",
          "no `contactShadowsRayLength` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        { "contactShadowsMaxSteps", "missing-sscs-max-steps",
          "no `contactShadowsMaxSteps` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        { "contactShadowsThickness", "missing-sscs-thickness",
          "no `contactShadowsThickness` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        { "computeSSCS", "missing-sscs-kernel",
          "no `computeSSCS` function — "
          "post.frag must implement the screen space contact shadows kernel" },
        // ── ASC CDL Color Grading (Phase 18.0)
        { "colorGradingStrength", "missing-color-grading-strength",
          "no `colorGradingStrength` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        { "applyColorGrading", "missing-color-grading-kernel",
          "no `applyColorGrading` function — "
          "post.frag must implement the ASC CDL color grading kernel" },
        // ── Halftone Effect (Phase 26.0)
        { "halftoneStrength", "missing-halftone-strength",
          "no `halftoneStrength` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        { "applyHalftone", "missing-halftone-kernel",
          "no `applyHalftone` function — "
          "post.frag must implement the halftone kernel" },
        // ── Pixelation Effect (Phase 27.0)
        { "pixelationStrength", "missing-pixelation-strength",
          "no `pixelationStrength` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        { "applyPixelation", "missing-pixelation-kernel",
          "no `applyPixelation` function — "
          "post.frag must implement the pixelation kernel" },
        // ── ASCII Art Effect (Phase 28.0)
        { "asciiArtStrength", "missing-ascii-art-strength",
          "no `asciiArtStrength` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        { "applyAsciiArt", "missing-ascii-art-kernel",
          "no `applyAsciiArt` function — "
          "post.frag must implement the ascii art kernel" },
        // ── Radial Blur Effect (Phase 30.0)
        { "radialBlurStrength", "missing-radial-blur-strength",
          "no `radialBlurStrength` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        { "radialBlurSteps", "missing-radial-blur-steps",
          "no `radialBlurSteps` reference — "
          "PostProcessPushConstantBlock declares it; post.frag must read it" },
        { "applyRadialBlur", "missing-radial-blur-kernel",
          "no `applyRadialBlur` function — "
          "post.frag must implement the radial blur kernel" },
        // ── Kaleidoscope Effect (Phase 31.0)
        { "kaleidoscopeStrength", "missing-kaleidoscope-strength",
          "no `kaleidoscopeStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "kaleidoscopeSegments", "missing-kaleidoscope-segments",
          "no `kaleidoscopeSegments` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "applyKaleidoscope", "missing-kaleidoscope-kernel",
          "no `applyKaleidoscope` function — "
          "post.frag must implement the kaleidoscope kernel" },
        // ── Crosshatch Effect (Phase 32.0)
        { "crosshatchStrength", "missing-crosshatch-strength",
          "no `crosshatchStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "crosshatchSpacing", "missing-crosshatch-spacing",
          "no `crosshatchSpacing` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "applyCrosshatch", "missing-crosshatch-kernel",
          "no `applyCrosshatch` function — "
          "post.frag must implement the crosshatch kernel" },
        // ── Heat Haze Effect (Phase 33.0)
        { "heatHazeStrength", "missing-heathaze-strength",
          "no `heatHazeStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "heatHazeSpeed", "missing-heathaze-speed",
          "no `heatHazeSpeed` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "heatHazeScale", "missing-heathaze-scale",
          "no `heatHazeScale` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "applyHeatHaze", "missing-heathaze-kernel",
          "no `applyHeatHaze` function — "
          "post.frag must implement the heat haze kernel" },
        // ── Speed Lines Effect (Phase 34.0)
        { "speedLinesStrength", "missing-speedlines-strength",
          "no `speedLinesStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "speedLinesColor", "missing-speedlines-color",
          "no `speedLinesColor` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "applySpeedLines", "missing-speedlines-kernel",
          "no `applySpeedLines` function — "
          "post.frag must implement the speed lines kernel" },
        // ── Lens Frost Effect (Phase 35.0)
        { "lensFrostStrength", "missing-lensfrost-strength",
          "no `lensFrostStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "lensFrostUVScale", "missing-lensfrost-uvscale",
          "no `lensFrostUVScale` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "applyLensFrost", "missing-lensfrost-kernel",
          "no `applyLensFrost` function — "
          "post.frag must implement the lens frost kernel" },
        // ── Film Damage Effect (Phase 36.0)
        { "filmDamageStrength", "missing-filmdamage-strength",
          "no `filmDamageStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "applyFilmDamage", "missing-filmdamage-kernel",
          "no `applyFilmDamage` function — "
          "post.frag must implement the film damage kernel" },
        // ── Hologram Effect (Phase 37.0)
        { "hologramStrength", "missing-hologram-strength",
          "no `hologramStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "hologramScanlineDensity", "missing-hologram-scanline-density",
          "no `hologramScanlineDensity` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "applyHologram", "missing-hologram-kernel",
          "no `applyHologram` function — "
          "post.frag must implement the hologram kernel" },
        // ── Color Blindness Simulation (Phase 38.0)
        { "colorBlindnessType", "missing-colorblindness-type",
          "no `colorBlindnessType` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "colorBlindnessStrength", "missing-colorblindness-strength",
          "no `colorBlindnessStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "applyColorBlindness", "missing-colorblindness-kernel",
          "no `applyColorBlindness` function — "
          "post.frag must implement the color blindness kernel" },
        // ── Blueprint Stylization Effect (Phase 39.0)
        { "blueprintStrength", "missing-blueprint-strength",
          "no `blueprintStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "blueprintGridScale", "missing-blueprint-gridscale",
          "no `blueprintGridScale` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "blueprintBackgroundColor", "missing-blueprint-backgroundcolor",
          "no `blueprintBackgroundColor` reference" },
        { "blueprintLineColor", "missing-blueprint-linecolor",
          "no `blueprintLineColor` reference" },
        { "applyBlueprint", "missing-blueprint-kernel",
          "no `applyBlueprint` function — "
          "post.frag must implement the blueprint kernel" },
        // ── Dithering Stylization Effect (Phase 40.0)
        { "ditheringStrength", "missing-dithering-strength",
          "no `ditheringStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "ditheringScale", "missing-dithering-scale",
          "no `ditheringScale` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "applyDithering", "missing-dithering-kernel",
          "no `applyDithering` function — "
          "post.frag must implement the dithering kernel" },

        // ── Selective Color Effect (Phase 41.0)
        { "selectiveColorTarget", "missing-selectivecolor-target",
          "no `selectiveColorTarget` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "selectiveColorStrength", "missing-selectivecolor-strength",
          "no `selectiveColorStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "selectiveColorTolerance", "missing-selectivecolor-tolerance",
          "no `selectiveColorTolerance` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "applySelectiveColor", "missing-selectivecolor-kernel",
          "no `applySelectiveColor` function — "
          "post.frag must implement the selective color kernel" },
        // ── Synthwave Effect (Phase 42.0)
        { "synthwaveStrength", "missing-synthwave-strength",
          "no `synthwaveStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "applySynthwave", "missing-synthwave-kernel",
          "no `applySynthwave` function — "
          "post.frag must implement the synthwave kernel" },
        // ── Fisheye Effect (Phase 43.0)
        { "fisheyeStrength", "missing-fisheye-strength",
          "no `fisheyeStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "applyFisheye", "missing-fisheye-kernel",
          "no `applyFisheye` function — "
          "post.frag must implement the fisheye kernel" },
        // ── TV Static Effect (Phase 44.0)
        { "tvStaticStrength", "missing-tvstatic-strength",
          "no `tvStaticStrength` reference — "
          "PostProcessSettingsUBO declares it; post.frag must read it" },
        { "applyTvStatic", "missing-tvstatic-kernel",
          "no `applyTvStatic` function — "
          "post.frag must implement the tv static kernel" },
        // ── Tilt-Shift Effect (Phase 45.0)
        { "tiltShiftStrength", "missing-tiltshift-strength",
          "no `tiltShiftStrength` reference" },
        { "applyTiltShift", "missing-tiltshift-kernel",
          "no `applyTiltShift` function" },
        // ── Stained Glass Effect (Phase 46.0)
        { "stainedGlassStrength", "missing-stainedglass-strength",
          "no `stainedGlassStrength` reference" },
        { "applyStainedGlass", "missing-stainedglass-kernel",
          "no `applyStainedGlass` function" },
        // ── Matrix Digital Rain Effect (Phase 47.0)
        { "matrixRainStrength", "missing-matrixrain-strength",
          "no `matrixRainStrength` reference" },
        { "matrixRainSpeed", "missing-matrixrain-speed",
          "no `matrixRainSpeed` reference" },
        { "matrixRainDensity", "missing-matrixrain-density",
          "no `matrixRainDensity` reference" },
        { "applyMatrixRain", "missing-matrixrain-kernel",
          "no `applyMatrixRain` function" },
        // ── Pointillism (Phase 48.0)
        { "pointillismStrength", "missing-pointillism-strength",
          "no `pointillismStrength` reference" },
        { "pointillismScale", "missing-pointillism-scale",
          "no `pointillismScale` reference" },
        { "pointillismJitter", "missing-pointillism-jitter",
          "no `pointillismJitter` reference" },
        { "applyPointillism", "missing-pointillism-kernel",
          "no `applyPointillism` function" },
        { "gameboyStrength", "missing-gameboy-strength",
          "no `gameboyStrength` reference" },
        { "applyGameboyEffect", "missing-gameboy-kernel",
          "no `applyGameboyEffect` function" },
        { "celShadingStrength", "missing-celshading-strength",
          "no `celShadingStrength` reference" },
        { "celShadingLevels", "missing-celshading-levels",
          "no `celShadingLevels` reference" },
        { "applyCelShading", "missing-celshading-kernel",
          "no `applyCelShading` function" },
        { "watercolorStrength", "missing-watercolor-strength",
          "no `watercolorStrength` reference" },
        { "watercolorEdgeBleed", "missing-watercolor-edge-bleed",
          "no `watercolorEdgeBleed` reference" },
        { "applyWatercolor", "missing-watercolor-kernel",
          "no `applyWatercolor` function" },
        { "popArtStrength", "missing-popart-strength",
          "no `popArtStrength` reference" },
        { "applyPopArt", "missing-popart-kernel",
          "no `applyPopArt` function" },
        { "pencilSketchStrength", "missing-pencilsketch-strength",
          "no `pencilSketchStrength` reference" },
        { "pencilSketchResolution", "missing-pencilsketch-resolution",
          "no `pencilSketchResolution` reference" },
        { "applyPencilSketch", "missing-pencilsketch-kernel",
          "no `applyPencilSketch` function" },
        { "filmBurnStrength", "missing-filmburn-strength",
          "no `filmBurnStrength` reference" },
        { "filmBurnSpeed", "missing-filmburn-speed",
          "no `filmBurnSpeed` reference" },
        { "applyFilmBurn", "missing-filmburn-kernel",
          "no `applyFilmBurn` function" },
        { "swirlStrength", "missing-swirl-strength",
          "no `swirlStrength` reference" },
        { "swirlRadius", "missing-swirl-radius",
          "no `swirlRadius` reference" },
        { "swirlAngle", "missing-swirl-angle",
          "no `swirlAngle` reference" },
        { "applySwirl", "missing-swirl-kernel",
          "no `applySwirl` function" },
        { "colorInvertStrength", "missing-colorinvert-strength",
          "no `colorInvertStrength` reference" },
        { "applyColorInvert", "missing-colorinvert-kernel",
          "no `applyColorInvert` function" },
        { "duotoneStrength", "missing-duotone-strength",
          "no `duotoneStrength` reference" },
        { "duotoneColorHigh", "missing-duotone-colorhigh",
          "no `duotoneColorHigh` reference" },
        { "duotoneColorLow", "missing-duotone-colorlow",
          "no `duotoneColorLow` reference" },
        { "applyDuotone", "missing-duotone-kernel",
          "no `applyDuotone` function" },
        { "embossStrength", "missing-emboss-strength",
          "no `embossStrength` reference" },
        { "applyEmboss", "missing-emboss-kernel",
          "no `applyEmboss` function" },
        { "sobelStrength", "missing-sobel-strength",
          "no `sobelStrength` reference" },
        { "applySobel", "missing-sobel-kernel",
          "no `applySobel` function" },
        { "ortonStrength", "missing-orton-strength",
          "no `ortonStrength` reference" },
        { "applyOrtonEffect", "missing-orton-kernel",
          "no `applyOrtonEffect` function" },
        { "bleachBypassStrength", "missing-bleachbypass-strength",
          "no `bleachBypassStrength` reference" },
        { "applyBleachBypass", "missing-bleachbypass-kernel",
          "no `applyBleachBypass` function" },

        // ── Disabled-depth-consumer gate (Phase 4.opt) & shared scene coordinate
        { "postDepthConsumersEnabled", "missing-post-depth-gate",
          "no `postDepthConsumersEnabled` function — "
          "post.frag must gate its shared depth fetch so Basic-tier post "
          "does not spend a depth tap when AO, SSR, and volumetric fog are all off" },
        { "resolvePostSceneUV", "missing-post-scene-coordinate",
          "no `resolvePostSceneUV` function — post sampling and world-position "
          "reconstruction must share a bounded scene coordinate" },
        { "isPostBackgroundDepth", "missing-post-background-depth",
          "no `isPostBackgroundDepth` function — sky and center-depth "
          "consumers must share the background classification" },
    };
    checkKeywordPins(expandedSrc, "post.frag", kPostPins, std::size(kPostPins), out);

    static const std::regex gatedDepthFetchRx(
        R"(postDepthConsumersEnabled\s*\(\s*\)\s*\?\s*texture\s*\(\s*depthMap\s*,\s*(?:vUV|sceneUV)\s*\)\s*\.\s*r\s*:\s*1\.0)");
    static const std::regex sceneDepthFetchRx(
        R"(texture\s*\(\s*depthMap\s*,\s*sceneUV\s*\)\s*\.\s*r)");
    if (!std::regex_search(src, gatedDepthFetchRx) && !std::regex_search(src, sceneDepthFetchRx)) {
        out.push_back({ "post.frag", "ungated-depth-fetch",
            "post.frag must sample depthMap at resolved sceneUV or through "
            "`postDepthConsumersEnabled() ? texture(depthMap, vUV).r : 1.0`" });
    }

    checkFreshSpv("post.frag", p, spvDir, out);

    const fs::path pv = shaderDir / "post.vert";
    if (sources.exists(pv)) checkFreshSpv("post.vert", pv, spvDir, out);
}

// ─── Bloom mip chain (bloom.frag) ─────────────────────────────────────────
//
// A single shader binary handles extract / downsample / upsample via a `passId`
// dispatch. The validator locks the descriptor shape and the dispatch token.
void validateBloomPipeline(const fs::path& shaderDir,
                            const fs::path& spvDir,
                            SourceInspection& sources, Failures& out) {
    const fs::path p = shaderDir / "bloom.frag";
    if (!sources.exists(p)) return;
    const std::string src = sources.readFile(p);

    if (!hasBindingForBlock(src, kBloomSrcSet, kBloomSrcBinding, "uniform sampler")) {
        std::ostringstream d;
        d << "missing layout(set=" << kBloomSrcSet << ", binding=" << kBloomSrcBinding
          << ") sampler2D — bloom.frag must sample the source mip";
        out.push_back({ "bloom.frag", "missing-binding", d.str() });
    }
    if (!hasPushConstantBlock(src))
        out.push_back({ "bloom.frag", "missing-push-constant",
            "no `layout(push_constant) uniform { ... }` block — "
            "bloom pipeline pushes BloomPushConstantBlock" });
    if (src.find("passId") == std::string::npos)
        out.push_back({ "bloom.frag", "missing-pass-dispatch",
            "no `passId` reference — "
            "kBloomPass* enum dispatch is the contract between RenderSchema.h and bloom.frag" });

    checkFreshSpv("bloom.frag", p, spvDir, out);
}

// ─── Quest-only shader variants (shaders/mobile/*) ───────────────────────
//
// post_quest.frag / bloom_quest.frag are drop-in replacements selected under
// __ANDROID__. They share descriptor layouts and push-constant prefixes with
// post.frag / bloom.frag, so the host never branches on layout. The validator
// pins that shared contract and forbids reintroducing post effects that Quest
// must never run.
void validateQuestVariants(const fs::path& shaderDir,
                           const fs::path& spvDir,
                           const ShaderArtifactRequirements& requirements,
                           SourceInspection& sources, Failures& out) {
    const fs::path pp = shaderDir / "mobile" / "post_quest.frag";
    if (sources.exists(pp)) {
        const std::string src = sources.readFile(pp);
        const char* name = "mobile/post_quest.frag";
        struct B { std::uint32_t binding; const char* kw; const char* what; };
        static const B kBind[] = {
            { 0, "uniform sampler", "HDR scene sampler" },
            { 1, "uniform sampler", "bloom sampler" },
            { 4, "uniform ViewBlock", "ViewBlock UBO" },
            { 5, "readonly buffer ExposureBlock", "exposure SSBO" },
            { 6, "uniform PostProcessSettings", "PostProcessSettings UBO" },
            { 7, "uniform AtmosphereBlock", "atmosphere UBO" },
        };
        for (const B& b : kBind) {
            if (!hasBindingForBlock(src, 0, b.binding, b.kw)) {
                std::ostringstream d;
                d << "missing layout(set=0, binding=" << b.binding << ") "
                  << b.what << " — must match post.frag so the shared descriptor set binds";
                out.push_back({ name, "quest-missing-binding", d.str() });
            }
        }
        static const std::regex pushRx(
            R"(push_constant[^{]*\{\s*float\s+exposure\s*;\s*int\s+curveId\s*;\s*float\s+bloomStrength\s*;)");
        if (!std::regex_search(src, pushRx))
            out.push_back({ name, "quest-push-prefix",
                "push block must begin `float exposure; int curveId; float bloomStrength;` "
                "(prefix of PostProcessPushConstantBlock)" });
        static const std::regex cidRx(R"(constant_id\s*=\s*1\s*\)\s*const\s+bool\s+enable_fxaa)");
        if (!std::regex_search(src, cidRx))
            out.push_back({ name, "quest-spec-constant",
                "`layout(constant_id = 1) const bool enable_fxaa` is required (same id as post.frag)" });
        static const char* kForbidden[] = {
            "vignette", "chromatic", "thermal", "motionBlur",
            "scanline", "glitch", "nightVision", "crtWarp" };
        for (const char* tok : kForbidden) {
            if (src.find(tok) != std::string::npos) {
                // Only flag code, not the header comments documenting removals.
                std::istringstream is(src);
                std::string line;
                while (std::getline(is, line)) {
                    const auto c = line.find("//");
                    const std::string code = line.substr(0, c);
                    if (code.find(tok) != std::string::npos) {
                        out.push_back({ name, "quest-forbidden-effect",
                            std::string("code references `") + tok +
                            "` — Quest variants must never run post-processing effects" });
                        break;
                    }
                }
            }
        }
        if (requirements.androidPostShaders) checkFreshSpv(name, pp, spvDir, out);
    }

    const fs::path bp = shaderDir / "mobile" / "bloom_quest.frag";
    if (sources.exists(bp)) {
        const std::string src = sources.readFile(bp);
        const char* name = "mobile/bloom_quest.frag";
        if (!hasBindingForBlock(src, kBloomSrcSet, kBloomSrcBinding, "uniform sampler"))
            out.push_back({ name, "quest-missing-binding",
                "missing source-mip sampler at the same set/binding as bloom.frag" });
        if (!hasPushConstantBlock(src))
            out.push_back({ name, "missing-push-constant",
                "no push_constant block — must match BloomPushConstantBlock" });
        if (src.find("passId") == std::string::npos)
            out.push_back({ name, "missing-pass-dispatch",
                "no `passId` dispatch — must honour kBloomPass* like bloom.frag" });
        if (requirements.androidPostShaders) checkFreshSpv(name, bp, spvDir, out);
    }
}

// ─── Shadow auxiliary (alpha-tested depth pass) ──────────────────────────
void validateShadowAux(const fs::path& shaderDir,
                        const fs::path& spvDir,
                        SourceInspection& sources, Failures& out) {
    const fs::path sf = shaderDir / "shadow.frag";
    if (sources.exists(sf)) {
        const std::string src = sources.readFile(sf);
        if (!hasBindingForBlock(src, kMaterialSet, kMaterialScalarsBinding, "uniform"))
            out.push_back({ "shadow.frag", "missing-material-scalars",
                "alpha-tested shadows require MaterialScalars at set=1 binding=0" });
        if (!hasBindingForBlock(src, kMaterialSet, kAlbedoBinding, "uniform sampler"))
            out.push_back({ "shadow.frag", "missing-albedo-sampler",
                "alpha-tested shadows require albedoSampler at set=1 binding=1" });
        if (src.find("alphaCutoff") == std::string::npos ||
            src.find("discard") == std::string::npos) {
            out.push_back({ "shadow.frag", "missing-alpha-discard",
                "shadow.frag must consume alphaCutoff and discard masked texels" });
        }
        checkFreshSpv("shadow.frag", sf, spvDir, out);
    }

    const fs::path sv = shaderDir / "shadow.vert";
    if (sources.exists(sv)) {
        const std::string src = sources.readFile(sv);
        if (src.find("inUV") == std::string::npos ||
            src.find("inColor") == std::string::npos ||
            src.find("inInstBaseColorTint") == std::string::npos) {
            out.push_back({ "shadow.vert", "missing-alpha-varying-inputs",
                "alpha-tested shadows require UV, vertex colour, and instance tint inputs" });
        }
        checkFreshSpv("shadow.vert", sv, spvDir, out);
    }

    const fs::path sof = shaderDir / "shadow_opaque.frag";
    if (sources.exists(sof)) {
        const std::string src = sources.readFile(sof);
        if (src.find("layout(set") != std::string::npos ||
            src.find("sampler") != std::string::npos ||
            src.find("discard") != std::string::npos) {
            out.push_back({ "shadow_opaque.frag", "unexpected-material-path",
                "opaque shadow fast path must stay material-free and must not discard" });
        }
        checkFreshSpv("shadow_opaque.frag", sof, spvDir, out);
    }

    const fs::path sov = shaderDir / "shadow_opaque.vert";
    if (sources.exists(sov)) {
        const std::string src = sources.readFile(sov);
        if (src.find("inPosition") == std::string::npos ||
            src.find("inInstModel0") == std::string::npos ||
            src.find("shadowMatrixSpace") == std::string::npos) {
            out.push_back({ "shadow_opaque.vert", "missing-opaque-transform-inputs",
                "opaque shadow fast path requires position, instance model, and matrix-space selection" });
        }
        if (!hasBindingForBlock(src, kViewSet, kViewBinding, "uniform"))
            out.push_back({ "shadow_opaque.vert", "missing-view-block",
                "opaque shadow fast path must use the shared ViewBlock at set=0 binding=2" });
        if (!hasPushConstantBlock(src))
            out.push_back({ "shadow_opaque.vert", "missing-push-constant",
                "opaque shadow fast path must consume MeshPushConstantBlock" });
        if (src.find("inUV") != std::string::npos ||
            src.find("inColor") != std::string::npos ||
            src.find("inInstBaseColorTint") != std::string::npos ||
            src.find("layout(set = 1") != std::string::npos ||
            src.find("layout(set=1") != std::string::npos ||
            src.find("sampler") != std::string::npos) {
            out.push_back({ "shadow_opaque.vert", "unexpected-material-path",
                "opaque shadow vertex fast path must stay material-free and position-only" });
        }
        checkFreshSpv("shadow_opaque.vert", sov, spvDir, out);
    }

    // CompactInstanceData is a distinct instance ABI. Lock both compact shadow
    // shaders to the shared transform helper so visible geometry and shadow
    // silhouettes cannot silently acquire different kinetic deformation math.
    for (const auto& [name, masked] : std::array<std::pair<const char*, bool>, 2>{{
             {"shadow_compact_opaque.vert", false},
             {"shadow_compact.vert", true},
         }}) {
        const fs::path compactShadow = shaderDir / name;
        if (!sources.exists(compactShadow)) continue;
        const std::string src = sources.readFile(compactShadow);
        if (src.find("inInstPosRadius") == std::string::npos ||
            src.find("mgfxCompactInstanceModel") == std::string::npos ||
            src.find("shadowMatrixSpace") == std::string::npos) {
            out.push_back({ name, "missing-compact-shadow-transform",
                "compact shadow shaders must consume CompactInstanceData through the shared transform helper" });
        }
        if (!hasBindingForBlock(src, kViewSet, kViewBinding, "uniform")) {
            out.push_back({ name, "missing-view-block",
                "compact shadow shaders must use the shared ViewBlock at set=0 binding=2" });
        }
        if (!hasPushConstantBlock(src)) {
            out.push_back({ name, "missing-push-constant",
                "compact shadow shaders must consume MeshPushConstantBlock" });
        }
        if (masked && (src.find("inUV") == std::string::npos ||
                       src.find("inInstBaseColorTint") == std::string::npos)) {
            out.push_back({ name, "missing-alpha-varying-inputs",
                "masked compact shadows require UV and compact instance tint inputs" });
        }
        if (!masked && (src.find("inUV") != std::string::npos ||
                        src.find("inInstBaseColorTint") != std::string::npos)) {
            out.push_back({ name, "unexpected-material-path",
                "opaque compact shadow fast path must remain material-free" });
        }
        checkFreshSpv(name, compactShadow, spvDir, out);
    }
}

// ─── Text pipeline scaffold (text.vert / text.frag) ───────────────────────
//
// Glyph-atlas pass. Descriptor shape and push-constant presence are locked
// so the drawText slice can add implementation without re-litigating layout.
void validateTextPipeline(const fs::path& shaderDir,
                           const fs::path& spvDir,
                           SourceInspection& sources, Failures& out) {
    const fs::path tf = shaderDir / "text.frag";
    if (sources.exists(tf)) {
        const std::string src = sources.readFile(tf);
        if (!hasBindingForBlock(src, 0u, 0u, "uniform sampler"))
            out.push_back({ "text.frag", "missing-binding",
                "text.frag must sample a glyph atlas at set=0 binding=0" });
        if (!hasPushConstantBlock(src))
            out.push_back({ "text.frag", "missing-push-constant",
                "text.frag needs a push_constant block (gammaPow)" });
        checkFreshSpv("text.frag", tf, spvDir, out);
    }
    const fs::path tv = shaderDir / "text.vert";
    if (sources.exists(tv)) checkFreshSpv("text.vert", tv, spvDir, out);
}

}  // namespace

// ─────────────────────────────────────────────────────────────────────────────
// Public API
// ─────────────────────────────────────────────────────────────────────────────

ShaderContractReport inspectShaderContract(
    const fs::path& shaderSourceDir, const fs::path& spvDir,
    const ShaderArtifactRequirements& requirements)
{
    ShaderContractReport report;
    if (!fs::is_directory(shaderSourceDir)) {
        report.failures.push_back({ shaderSourceDir.string(), "missing-dir",
            "shader source directory does not exist" });
        return report;
    }
    SourceInspection sources(shaderSourceDir, report);
    auto& out = report.failures;
    validateMeshPipeline (shaderSourceDir, spvDir, requirements, sources, out);
    validateSkyGlslParity(shaderSourceDir, sources, out);
    validatePostPipeline (shaderSourceDir, spvDir, sources, out);
    validateBloomPipeline(shaderSourceDir, spvDir, sources, out);
    validateQuestVariants(shaderSourceDir, spvDir, requirements, sources, out);
    validateShadowAux    (shaderSourceDir, spvDir, sources, out);
    validateTextPipeline (shaderSourceDir, spvDir, sources, out);
    sources.sortPaths();
    return report;
}

std::vector<ShaderValidationFailure> validateShaderContract(
    const fs::path& shaderSourceDir, const fs::path& spvDir,
    const ShaderArtifactRequirements& requirements) {
    return inspectShaderContract(shaderSourceDir, spvDir, requirements).failures;
}

std::vector<ShaderValidationFailure> validateShaderContract(
    const fs::path& shaderSourceDir, const fs::path& spvDir) {
    return validateShaderContract(shaderSourceDir, spvDir, ShaderArtifactRequirements{});
}

ShaderContractReport inspectShaderContractOrThrow(
        const fs::path& shaderSourceDir, const fs::path& spvDir,
        const ShaderArtifactRequirements& requirements) {
    auto report = inspectShaderContract(shaderSourceDir, spvDir, requirements);
    const auto& failures = report.failures;
    if (failures.empty()) return report;

    std::ostringstream m;
    m << "RenderSchemaValidator: " << failures.size()
      << " shader-contract failure" << (failures.size() == 1 ? "" : "s") << ":\n";
    for (const auto& f : failures)
        m << "  [" << f.rule << "] " << f.shaderRelPath << " — " << f.detail << "\n";
    throw std::runtime_error(m.str());
}

void validateShaderContractOrThrow(const fs::path& shaderSourceDir,
                                    const fs::path& spvDir,
                                    const ShaderArtifactRequirements& requirements) {
    (void)inspectShaderContractOrThrow(shaderSourceDir, spvDir, requirements);
}

void validateShaderContractOrThrow(const fs::path& shaderSourceDir,
                                    const fs::path& spvDir) {
    validateShaderContractOrThrow(shaderSourceDir, spvDir, ShaderArtifactRequirements{});
}

}  // namespace mgfx::pbr
