#include "Canonical.h"
#include "mgfx/procedural2A/SceneCompiler.h"
#include "mgfx/scene/TexturePayload.h"

namespace mgfx::proc2a {
namespace {
void hashScene(Canonical&h,const scene::Scene&s) {
    h.u64(s.meshes.size());
    for(const auto&m:s.meshes) {
        h.text(m.name);h.u64(m.vertices.size());h.u64(m.indices.size());
        for(const auto&v:m.vertices){h.vector(v.position);h.vector(v.normal);h.vector(v.uv);h.vector(v.color);h.vector(v.tangent);for(unsigned i=0;i<4;++i)h.u32(v.joints[i]);h.vector(v.weights);}
        for(auto index:m.indices)h.u32(index);
    }
    h.u64(s.materials.size());
    for(const auto&m:s.materials) {
        h.text(m.name);h.vector(m.baseColorFactor);h.vector(m.emissiveFactor);
        for(float f:{m.metallicFactor,m.roughnessFactor,m.emissiveStrength,m.normalScale,m.occlusionStrength,
            m.alphaCutoff,m.ior,m.transmission,m.thickness,m.clearcoat,m.clearcoatRoughness,
            m.iridescenceFactor,m.iridescenceIor,m.iridescenceThicknessMin,m.iridescenceThicknessMax,
            m.specularWeight,m.sheenRoughnessFactor,m.anisotropyStrength,m.anisotropyRotation,m.attenuationDistance})h.number(f);
        h.vector(m.specularColorFactor);h.vector(m.sheenColorFactor);h.vector(m.attenuationColor);
        for(auto slot:{m.baseColor,m.metallicRoughness,m.normal,m.occlusion,m.emissive,m.transmissionTex,
            m.specularTex,m.specularColorTex,m.thicknessTex,m.iridescenceTex,m.iridescenceThicknessTex,
            m.sheenColorTex,m.sheenRoughnessTex,m.clearcoatTex,m.clearcoatRoughnessTex,m.clearcoatNormalTex,m.anisotropyTex})h.u32(static_cast<std::uint32_t>(slot));
        h.u32(static_cast<std::uint32_t>(m.alphaMode));h.u8(m.doubleSided);h.u8(m.unlit);h.u8(m.analyticUnlitGuides);
    }
    h.u64(s.textures.size());
    for(const auto&t:s.textures){h.u32(static_cast<std::uint32_t>(t.role));h.u8(t.sRGB);h.u32(static_cast<std::uint32_t>(t.wrapU));h.u32(static_cast<std::uint32_t>(t.wrapV));h.u32(static_cast<std::uint32_t>(t.min));h.u32(static_cast<std::uint32_t>(t.mag));h.text(t.preparedPayload->contentSha256());}
    h.u64(s.objects.size());
    for(const auto&o:s.objects) {
        h.text(o.name);h.u32(o.mesh);h.u32(o.material);h.matrix(o.transform);h.vector(o.baseColorTint);h.u8(o.windSway);h.u8(o.castShadows);
        h.u64(o.instanceTransforms.size());for(const auto&m:o.instanceTransforms)h.matrix(m);
        h.u64(o.instanceTints.size());for(const auto&t:o.instanceTints)h.vector(t);
        h.u64(o.instancePbrOverrides.size());for(const auto&t:o.instancePbrOverrides)h.vector(t);
    }
}
}
// Only the 2A compiler calls this, after validating the complete immutable bundle.
void identify(CompiledEnvironment&out,const Recipe&r,const Limits&l) {
    Canonical recipe("proc2a/recipe");recipe.u32(r.schema);recipe.u32(r.revision);recipe.text(r.name);recipe.u64(r.masterSeed);
    for(float f:{r.density,r.botanyDensity,r.ornamentDensity,r.halfWidth,r.halfDepth,r.height,r.centerZ,r.floorY})recipe.number(f);
    for(auto n:{unsigned(r.quality),unsigned(r.world),unsigned(r.pattern),unsigned(r.representation)})recipe.u32(n);
    for(bool b:{r.coreOnly,r.botany,r.breathe,r.starfield,r.reactionDiffusion})recipe.u8(b);
    recipe.u64(r.keepouts.size());for(const auto&b:r.keepouts)recipe.box(b);
    recipe.u64(r.groundKeepouts.size());for(const auto&b:r.groundKeepouts)recipe.box(b);
    out.report.recipeSha256=recipe.finish();
    Canonical modules("proc2a/modules");modules.u64(capabilities().size());
    for(const auto&c:capabilities()){modules.text(c.id);modules.u32(c.version);modules.u8(c.available);}
    out.report.modulesSha256=modules.finish();
    Canonical budget("proc2a/budget");
    for(auto n:{l.uniqueTriangles,l.expandedTriangles,l.instances,l.materials,l.textureBytes,l.transientBytes,l.nodes,l.edges,l.work})budget.u64(n);
    for(auto n:{l.textureEdge,l.animationChannels,l.dynamicInstances,l.drawCommands})budget.u32(n);
    out.report.budgetSha256=budget.finish();
    Canonical layout("proc2a/layout");layout.box(out.layout.bounds);
    layout.u64(out.layout.groundKeepouts.size());for(const auto&b:out.layout.groundKeepouts)layout.box(b);
    layout.u64(out.layout.keepouts.size());for(const auto&b:out.layout.keepouts)layout.box(b);
    layout.u64(out.layout.anchors.size());for(const auto&a:out.layout.anchors){layout.u64(a.id);layout.vector(a.root);layout.box(a.reservation);}
    out.report.layoutSha256=layout.finish();
    Canonical output("proc2a/scene-output");hashScene(output,out.statics);hashScene(output,out.dynamics);out.report.outputSha256=output.finish();
    Canonical animation("proc2a/animation");animation.u64(out.animation.size());
    for(const auto&c:out.animation){animation.u64(c.id);animation.number(c.period);animation.number(c.phase);animation.number(c.min);animation.number(c.max);}
    out.report.animationSha256=animation.finish();
}
} // namespace mgfx::proc2a
