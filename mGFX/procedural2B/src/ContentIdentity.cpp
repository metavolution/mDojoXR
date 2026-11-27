#include "mgfx/procedural2B/core/ContentIdentity.h"

#include <algorithm>
#include <bit>
#include <cfloat>
#include <cmath>
#include <limits>
#include <string_view>
#include <utility>

namespace mgfx::procedural2B {
namespace {
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);

// Stream to the digest rather than materializing another copy of a large scene.
class Encoder {
public:
    Sha256Hasher hash;
    bool valid = true;
    void u8(std::uint8_t v) { hash.update(&v, 1); }
    // Preserve the canonical little-endian stream without one digest update
    // per byte. Never hash native scalar storage or struct padding.
    void u32(std::uint32_t v) {
        std::uint8_t bytes[4];
        for (unsigned i = 0; i != 4; ++i) bytes[i] = static_cast<std::uint8_t>(v >> (8 * i));
        hash.update(bytes, sizeof(bytes));
    }
    void u64(std::uint64_t v) {
        std::uint8_t bytes[8];
        for (unsigned i = 0; i != 8; ++i) bytes[i] = static_cast<std::uint8_t>(v >> (8 * i));
        hash.update(bytes, sizeof(bytes));
    }
    void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
    void flag(bool v) { u8(v ? 1 : 0); }
    void f32(float v) { if (!std::isfinite(v)) valid = false; u32(std::bit_cast<std::uint32_t>(v)); }
    void str(std::string_view s) { u64(s.size()); hash.update(s.data(), s.size()); }
    void vec2(const math::vec2& v) { f32(v.x); f32(v.y); }
    void vec3(const math::vec3& v) { f32(v.x); f32(v.y); f32(v.z); }
    void vec4(const math::vec4& v) { f32(v.x); f32(v.y); f32(v.z); f32(v.w); }
    void mat4(const math::mat4& m) { for (int c = 0; c != 4; ++c) for (int r = 0; r != 4; ++r) f32(m[c][r]); }
    template<class T, class F> void list(const T& v, F f) { u64(v.size()); for (const auto& e : v) f(e); }
    template<class M, class Predicate> void metadata(const M& m, Predicate include) {
        // The const source outlives this synchronous sort and serialization.
        // Sort borrowed text rather than allocating copies of metadata strings.
        std::vector<std::pair<std::string_view, std::string_view>> entries;
        for (const auto& entry : m) if (include(entry.first)) entries.emplace_back(entry.first, entry.second);
        std::sort(entries.begin(), entries.end());
        list(entries, [&](const auto& e) { str(e.first); str(e.second); });
    }
};

bool objectMetadata(std::string_view key) {
    return key == "mgfx:wind_sway" || key == "mgfx:no_shadows" || key == "mgfx:visible" ||
           key == "mgfx:tag" || key == "mdojo:surface" || key == "mdojo:anchor" ||
           key == "mdojo:part" || key == "mdojo:partition" || key.starts_with("mdojo:part:");
}

bool sceneMetadata(std::string_view key) {
    return key == "mdojo:generatorId" || key == "mdojo:generatorVersion" ||
           key == "mdojo:generatorConfigSha256";
}

bool qualifiedBuildManifest(std::string_view fingerprint) {
    constexpr std::string_view prefix = "sha256:";
    if (!fingerprint.starts_with(prefix) || fingerprint.size() != prefix.size() + 64) return false;
    for (const char c : fingerprint.substr(prefix.size()))
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

// Compiler macros supplement, but do not replace, a full build manifest:
// compiler options and source/dependency contents cannot all be inferred here.
void compilerNumericFacts(Encoder& e) {
#if defined(__clang__)
    e.str("clang"); e.str(__clang_version__);
#elif defined(__GNUC__)
    e.str("gcc"); e.str(__VERSION__);
#elif defined(_MSC_VER)
    e.str("msvc"); e.u32(_MSC_VER);
#else
    e.str("unknown-compiler");
#endif
#if defined(__x86_64__) || defined(_M_X64)
    e.str("x86_64");
#elif defined(__aarch64__) || defined(_M_ARM64)
    e.str("aarch64");
#elif defined(__i386__) || defined(_M_IX86)
    e.str("x86");
#elif defined(__arm__) || defined(_M_ARM)
    e.str("arm");
#else
    e.str("unknown-target");
#endif
    e.u64(static_cast<std::uint64_t>(__cplusplus));
    e.u32(sizeof(void*)); e.i32(FLT_EVAL_METHOD); e.i32(FLT_ROUNDS);
#if defined(__FAST_MATH__)
    e.flag(true);
#else
    e.flag(false);
#endif
#if defined(__FINITE_MATH_ONLY__)
    e.i32(__FINITE_MATH_ONLY__);
#else
    e.i32(-1);
#endif
#if defined(__FMA__)
    e.flag(true);
#else
    e.flag(false);
#endif
}

void material(Encoder& e, const scene::MaterialDef& m) {
    e.vec4(m.baseColorFactor); e.f32(m.metallicFactor); e.f32(m.roughnessFactor);
    e.vec3(m.emissiveFactor); e.f32(m.emissiveStrength); e.f32(m.normalScale); e.f32(m.occlusionStrength);
    e.i32(m.baseColor); e.i32(m.metallicRoughness); e.i32(m.normal); e.i32(m.occlusion); e.i32(m.emissive);
    e.i32(m.transmissionTex); e.i32(m.specularTex); e.i32(m.specularColorTex); e.i32(m.thicknessTex);
    e.i32(m.iridescenceTex); e.i32(m.iridescenceThicknessTex); e.i32(m.sheenColorTex); e.i32(m.sheenRoughnessTex);
    e.i32(m.clearcoatTex); e.i32(m.clearcoatRoughnessTex); e.i32(m.clearcoatNormalTex); e.i32(m.anisotropyTex);
    e.i32(static_cast<std::int32_t>(m.alphaMode)); e.f32(m.alphaCutoff); e.flag(m.doubleSided); e.flag(m.unlit);
    e.f32(m.ior); e.f32(m.transmission); e.f32(m.thickness); e.f32(m.clearcoat); e.f32(m.clearcoatRoughness);
    e.f32(m.iridescenceFactor); e.f32(m.iridescenceIor); e.f32(m.iridescenceThicknessMin); e.f32(m.iridescenceThicknessMax);
    e.f32(m.specularWeight); e.vec3(m.specularColorFactor); e.vec3(m.sheenColorFactor); e.f32(m.sheenRoughnessFactor);
    e.f32(m.anisotropyStrength); e.f32(m.anisotropyRotation); e.f32(m.attenuationDistance); e.vec3(m.attenuationColor);
    e.flag(m.analyticUnlitGuides);
}

void texture(Encoder& e, const scene::TextureSource& t) {
    e.flag(t.sRGB); e.i32(static_cast<std::int32_t>(t.role));
    e.i32(static_cast<std::int32_t>(t.wrapU)); e.i32(static_cast<std::int32_t>(t.wrapV));
    e.i32(static_cast<std::int32_t>(t.mag)); e.i32(static_cast<std::int32_t>(t.min));
    e.flag(static_cast<bool>(t.preparedPayload));
    if (!t.preparedPayload) { e.valid = false; return; }
    const auto& p = *t.preparedPayload;
    e.u8(static_cast<std::uint8_t>(p.format())); e.i32(static_cast<std::int32_t>(p.role()));
    e.u32(p.width()); e.u32(p.height());
    e.list(p.mips(), [&](const auto& m) { e.u32(m.level); e.u32(m.width); e.u32(m.height); e.u64(m.offset); e.u64(m.size); });
    const auto bytes = p.bytes(); e.u64(bytes.size()); e.hash.update(bytes.data(), bytes.size());
}

void mesh(Encoder& e, const scene::MeshData& m) {
    e.list(m.vertices, [&](const auto& v) {
        e.vec3(v.position); e.vec3(v.normal); e.vec2(v.uv); e.vec4(v.color); e.vec4(v.tangent);
        for (int i = 0; i != 4; ++i) e.u32(v.joints[i]);
        e.vec4(v.weights);
    });
    e.list(m.indices, [&](auto i) { e.u32(i); });
    e.list(m.chunks, [&](const auto& c) { e.u32(c.firstIndex); e.u32(c.indexCount); e.vec3(c.bounds.center); e.f32(c.bounds.radius); });
    e.list(m.preparedTriangleSourceOrdinals, [&](auto i) { e.u32(i); });
    e.flag(m.sourceHasNormals); e.flag(m.sourceHasUv0); e.flag(m.sourceHasTangents); e.flag(m.sourceHasColors);
    e.flag(m.sourceTangentsRepaired); e.flag(m.preparedHasUv0); e.flag(m.preparedHasMikkTangents);
}

void pbrOverride(Encoder& e, const math::vec4& pbr) {
    // z stores an integer palette offset, whose bits can look like NaN/Inf.
    e.f32(pbr.x); e.f32(pbr.y); e.u32(std::bit_cast<std::uint32_t>(pbr.z)); e.f32(pbr.w);
}

void object(Encoder& e, const scene::SceneObject& o) {
    e.mat4(o.transform); e.i32(o.mesh); e.i32(o.material);
    e.i32(o.sourceNodeIndex); e.i32(o.sourceMeshIndex); e.i32(o.sourcePrimitiveIndex); e.i32(o.sourceMaterialIndex);
    e.metadata(o.metadata, objectMetadata);
    e.vec4(o.baseColorTint);
    const bool richInstances = !o.instanceAttributes.empty();
    e.flag(richInstances);
    if (richInstances) {
        e.list(o.instanceAttributes, [&](const auto& instance) {
            e.mat4(instance.model); e.vec4(instance.baseColorTint);
            pbrOverride(e, instance.pbrOverride); e.vec4(instance.velocity);
        });
    } else {
        e.list(o.instanceTransforms, [&](const auto& m) { e.mat4(m); });
        e.list(o.instanceTints, [&](const auto& v) { e.vec4(v); });
        e.list(o.instancePbrOverrides, [&](const auto& v) { pbrOverride(e, v); });
    }
    e.flag(o.windSway); e.flag(o.castShadows); e.flag(o.hasSkinning); e.u32(o.jointOffset); e.u32(o.numJoints);
    e.i32(o.skinIndex); e.i32(o.nodePose.nodeIndex); e.mat4(o.nodePose.sceneFromPose);
    e.flag(o.preserveIndividualReplay);
}

void light(Encoder& e, const pbr::LightDescriptor& l) {
    e.i32(static_cast<std::int32_t>(l.kind)); e.vec3(l.positionOrDirection); e.vec3(l.color); e.f32(l.radiance);
    e.vec3(l.spotDirection); e.f32(l.innerConeRadians); e.f32(l.outerConeRadians); e.f32(l.rangeMeters);
    e.f32(l.falloffExponent); e.vec3(l.rightVector); e.vec3(l.upVector); e.f32(l.width); e.f32(l.height);
    e.flag(l.isStatic); e.flag(l.castsShadow);
}

void atmosphere(Encoder& e, const pbr::Atmosphere& a) {
    e.vec3(a.horizonTint); e.vec3(a.zenithTint); e.vec3(a.groundTint); e.f32(a.worldRadiance); e.f32(a.pulse);
    e.f32(a.vignette); e.f32(a.starDensity); e.f32(a.starBrightness); e.f32(a.starTwinkleRate);
    e.f32(a.auroraStrength); e.vec3(a.auroraTint); e.f32(a.auroraBandWidth);
    e.f32(a.galacticStrength); e.vec3(a.galacticTint); e.vec3(a.galacticBandNormal);
}

void budgetFields(Encoder& e, const ResolvedProc2BBudget& b) {
    e.u8(static_cast<std::uint8_t>(b.tier)); e.f32(b.clampedDensity); e.u32(b.maxTriangles); e.u32(b.maxDrawBatches);
    e.u32(b.trianglesPerMeshChunk); e.u32(b.splineRadialSegmentsPrimary); e.u32(b.splineRadialSegmentsTwig);
    e.u64(b.maxTextureBytes); e.u32(b.baseTileResolution); e.u32(b.heroTileResolution); e.u32(b.reactionDiffusionGridSize);
    e.u32(b.reactionDiffusionSteps); e.u32(b.maxSpaceColonizationAttractors); e.flag(b.selectiveUnlitArchitecture);
    e.flag(b.bakeSculpturalVertexLighting); e.u32(b.maxExtendedPbrMaterials); e.flag(b.emitClusteredPunctualLights);
    e.u32(b.maxPunctualLights);
}
} // namespace

ContentIdentityResult computeContentIdentity(const scene::Scene& s,
    const std::vector<LivingObjectBinding>& livingObjects, const ResolvedProc2BBudget& budget,
    const ContentIdentityPolicy& policy) {
    if (policy.worldId.empty() || policy.generatorVersion.empty() || policy.buildFingerprint.empty() || policy.numericPolicy.empty())
        return {false, {}, "identity policy requires world, generator, build and numeric identifiers"};
    auto deps = policy.dependencies;
    std::sort(deps.begin(), deps.end());
    for (std::size_t i = 0; i < deps.size(); ++i)
        if (deps[i].first.empty() || (i && deps[i - 1].first == deps[i].first))
            return {false, {}, "identity dependency keys must be non-empty and unique"};
    Encoder e;
    e.str("mgfx.procedural2B.content"); e.u32(kContentIdentitySchema);
    e.str(policy.worldId); e.u64(policy.masterSeed); e.str(policy.generatorVersion);
    e.str(policy.buildFingerprint); e.str(policy.numericPolicy);
    compilerNumericFacts(e);
    e.list(deps, [&](const auto& p) { e.str(p.first); e.str(p.second); });
    budgetFields(e, budget);
    e.list(s.textures, [&](const auto& v) { texture(e, v); });
    e.list(s.materials, [&](const auto& v) { material(e, v); });
    e.list(s.meshes, [&](const auto& v) { mesh(e, v); });
    e.list(s.objects, [&](const auto& v) { object(e, v); });
    e.list(s.lights, [&](const auto& v) { light(e, v); });
    e.list(s.animations, [&](const auto& a) {
        e.list(a.samplers, [&](const auto& v) {
            e.list(v.input, [&](float x) { e.f32(x); }); e.list(v.output, [&](float x) { e.f32(x); });
            e.i32(static_cast<std::int32_t>(v.interpolation));
        });
        e.list(a.channels, [&](const auto& v) { e.i32(v.samplerIndex); e.i32(v.targetNode); e.i32(static_cast<std::int32_t>(v.targetPath)); });
    });
    e.list(s.nodes, [&](const auto& n) {
        e.i32(n.parent); e.list(n.children, [&](auto i) { e.i32(i); }); e.vec3(n.translation);
        e.f32(n.rotation.w); e.f32(n.rotation.x); e.f32(n.rotation.y); e.f32(n.rotation.z);
        e.vec3(n.scale); e.mat4(n.matrix); e.flag(n.useMatrix); e.mat4(n.globalTransform);
    });
    e.list(s.rootNodes, [&](auto i) { e.i32(i); });
    e.list(s.skins, [&](const auto& v) {
        e.list(v.joints, [&](auto i) { e.i32(i); }); e.list(v.inverseBindMatrices, [&](const auto& m) { e.mat4(m); });
    });
    e.list(s.jointMatrices, [&](const auto& m) { e.mat4(m); });
    e.flag(s.atmosphereAuthored); atmosphere(e, s.atmosphere); e.flag(s.preferStaticChunkReplay);
    e.metadata(s.metadata, sceneMetadata);
    e.list(livingObjects, [&](const auto& b) {
        e.u64(b.objectIndex); const auto& c = b.channel; e.u32(c.phaseGroup); e.vec3(c.baseEmissive);
        e.f32(c.pulseAmplitude); e.f32(c.pulseFrequencyHz); e.f32(c.phaseOffsetRadians); e.f32(c.solitonSpeed); e.f32(c.solitonWidth);
        e.u8(static_cast<std::uint8_t>(c.mode));
        if (c.mode != LivingAnimationMode::ArcLengthPulse && c.mode != LivingAnimationMode::Breathing) e.valid = false;
        if (b.objectIndex >= s.objects.size()) e.valid = false;
    });
    if (!e.valid) return {false, {}, "content contains non-finite values, unresolved textures or invalid living bindings/modes"};
    return {true, e.hash.finalizeHex(), {}, qualifiedBuildManifest(policy.buildFingerprint)};
}
} // namespace mgfx::procedural2B
