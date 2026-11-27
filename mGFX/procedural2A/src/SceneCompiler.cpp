#include "mgfx/procedural2A/SceneCompiler.h"
#include "mgfx/procedural2A/Garden.h"
#include "mgfx/procedural2A/Geometry.h"
#include "mgfx/procedural2A/Patterns.h"
#include "mgfx/scene/AssetValidation.h"
#include "mgfx/scene/TexturePayload.h"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>

namespace mgfx::proc2a {
void identify(CompiledEnvironment&,const Recipe&,const Limits&);
namespace {
float srgb(float v){v=std::clamp(v,0.f,1.f);return v<=.0031308f?v*12.92f:1.055f*std::pow(v,1.f/2.4f)-.055f;}
vec3 palette(Surface s) {
    switch(s){case Surface::Metal:return {.17f,.21f,.23f};case Surface::Wood:return {.25f,.14f,.065f};
    case Surface::Stone:return {.30f,.32f,.29f};case Surface::Sand:return {.52f,.48f,.36f};
    case Surface::Leaf:return {.065f,.24f,.105f};case Surface::Flower:return {.58f,.26f,.42f};
    case Surface::Light:return {.08f,.58f,.42f};case Surface::Hex:return {.18f,.23f,.21f};}
    return vec3(.5f);
}
scene::TextureSource texture(Surface s,const Recipe&r,Report&report,WorkBudget&w) {
    PhaseScope timing(w,Phase::Surface);
    const unsigned edge=std::min(w.limits.textureEdge,r.quality==Quality::Low?64u:128u);
    const std::uint64_t bytes=std::uint64_t(edge)*edge*4;
    if(bytes*2> w.limits.textureBytes-report.textureBytes)fail(ErrorCode::Budget,"texture payload budget");
    if(report.transientBytes+bytes*3>w.limits.transientBytes)fail(ErrorCode::Budget,"texture scratch budget");
    w.allocate(bytes*4); // decode + full mip output + filtering scratch, conservative
    scene::DecodedImage image;image.width=edge;image.height=edge;image.ok=true;
    image.pixels=scene::DecodedImage::pixels_type(new std::uint8_t[bytes], scene::DecodedImage::Deleter{false});
    PatternGraph pattern;FieldTile field;
    if(s==Surface::Hex&&r.pattern!=Pattern::Hex) {
#if MGFX_PROC2A_BRANCH
        if(r.pattern==Pattern::Branch)pattern=branching(seed(r.masterSeed,"surface-branch"),3,1.2f,w);
#endif
#if MGFX_PROC2A_CIRCUIT
        if(r.pattern==Pattern::Circuit){CircuitRequest req;req.width=req.height=12;req.goal=143;auto p=route(req,w);if(!p)fail(p.error().code,p.error().message);pattern=std::move(*p);}
#endif
#if MGFX_PROC2A_MYCELIUM
        if(r.pattern==Pattern::Mycelium)pattern=mycelium(seed(r.masterSeed,"surface-mycelium"),32,w);
#endif
#if MGFX_PROC2A_CELLS
        if(r.pattern==Pattern::Cells)field=cells(seed(r.masterSeed,"surface-cells"),edge,12,w);
#endif
    }
#if MGFX_PROC2A_REACTION_DIFFUSION
    if(r.reactionDiffusion&&s==Surface::Stone)field=reactionDiffusion(seed(r.masterSeed,"lichen"),32,80,w);
#endif
    const float phase=unit(seed(r.masterSeed,"surface-phase",Id(s)))*6.283185307f;
    for(unsigned y=0;y<edge;++y)for(unsigned x=0;x<edge;++x) {
        w.spend();vec2 uv(float(x)/float(edge-1),float(y)/float(edge-1));
        float a=uv.x*6.283185307f,b=uv.y*6.283185307f;
        float variation=.90f+.07f*std::sin(a+phase)*std::cos(b*2)+.03f*std::cos(3*a+b+phase);
        if(s==Surface::Wood)variation*=.9f+.1f*std::sin(a*5+std::sin(b)*1.1f);
        if(s==Surface::Sand) {
            // Toroidal stone distance bends broad rake lines around the repeated
            // pebble anchor. Low contrast and ordinary mips suppress aliasing.
            vec2 delta=glm::abs(uv-vec2(.34f/1.38f,1.11f/1.38f));
            delta=glm::min(delta,vec2(1)-delta)*1.38f;
            const float distance=glm::length(delta);
            const float weight=1-glm::smoothstep(.25f,.65f,distance);
            const float rake=std::sin(b*12+std::sin(a)*.8f),contour=std::sin(distance*6.283185307f/.115f);
            variation*=.94f+.06f*glm::mix(rake,contour,weight);
        }
        if(s==Surface::Hex) {
            float line=0;
#if MGFX_PROC2A_HEX
            if(r.pattern==Pattern::Hex)line=glm::smoothstep(.44f,.49f,hexField(uv,4));
#endif
            if(!pattern.edges.empty())for(auto e:pattern.edges){w.spend();vec2 p(pattern.nodes[e.a].position),q(pattern.nodes[e.b].position);vec2 d=q-p;float t=std::clamp(glm::dot(uv-p,d)/glm::dot(d,d),0.f,1.f);float distance=glm::length(uv-(p+t*d));line=std::max(line,1-glm::smoothstep(.008f,.025f,distance));}
            variation*=1-.38f*line;
        }
        if(!field.values.empty()){auto fx=x*field.width/edge,fy=y*field.height/edge;variation*=.8f+.2f*field.values[fy*field.width+fx];}
        vec3 rgb=palette(s)*variation;
        for(unsigned channel=0;channel<3;++channel)image.pixels[(y*edge+x)*4+channel]=static_cast<std::uint8_t>(std::lround(srgb(rgb[channel])*255));
        image.pixels[(y*edge+x)*4+3]=255;
    }
    scene::TextureSource source;source.role=scene::TextureSource::Role::Color;source.sRGB=true;
    // Nonperiodic graph charts have explicit border clamping. Their panel UVs
    // are normalized by the world composer; no accidental repeated graph seam.
    if(s==Surface::Hex && r.pattern!=Pattern::Hex && r.pattern!=Pattern::Cells)
        source.wrapU=source.wrapV=scene::TextureSource::Wrap::ClampToEdge;
    auto payload=scene::TexturePayload::fromDecodedRgba8(image,source);
    if(!scene::validateTexturePayload(payload).ok)fail(ErrorCode::Geometry,"invalid generated texture");
    report.textureBytes+=payload.bytes().size();
    if(report.textureBytes>w.limits.textureBytes)fail(ErrorCode::Budget,"mip payload limit");
    report.textureSha256.emplace_back(payload.contentSha256());
    source.verifiedContentSha256=std::string(payload.contentSha256());
    source.preparedPayload=std::make_shared<const scene::TexturePayload>(std::move(payload));return source;
}
void hashFloat(Id&h,float v){h=mix(h^std::bit_cast<std::uint32_t>(v==0?0.f:v));}
}
namespace {
std::expected<CompiledEnvironment,Error> compileGenerated(GeneratedWorld g,const Limits&limits,const bool*cancelled) {
    try {
        const auto& r=g.recipe;
        CompiledEnvironment out;out.report=g.report;out.layout=std::move(g.layout);out.animation=std::move(g.animation);
        const auto start=std::chrono::steady_clock::now();WorkBudget w{limits,g.report.work,g.report.nodes,g.report.edges,cancelled};
        w.allocationBytes=g.report.transientBytes;
        w.enterPhase(Phase::Compile);w.phaseMs=g.report.phaseMs;
        std::map<Surface,scene::MaterialDef> materials;
        std::map<Surface,scene::TextureSource> textures;
        for(const auto&p:g.prototypes) {
            bool demanded=false;for(const auto&i:g.placements)if(i.prototype==p.id){demanded=true;break;}
            if(!demanded)continue;
            if(!materials.contains(p.surface)) {
                if(materials.size()>=limits.materials)fail(ErrorCode::Budget,"material budget");
                auto tex=texture(p.surface,r,out.report,w);textures.emplace(p.surface,tex);
                scene::MaterialDef m;m.name="proc2a-surface-"+std::to_string(unsigned(p.surface));m.unlit=true;m.metallicFactor=0;m.roughnessFactor=.85f;
                m.doubleSided=p.surface==Surface::Leaf||p.surface==Surface::Flower;
                if(p.surface==Surface::Light){m.emissiveFactor={.05f,.28f,.17f};m.emissiveStrength=1.0f;}
                materials.emplace(p.surface,m);
            }
            for(bool dynamic:{false,true}) {
                std::vector<const Placement*> instances;
                for(const auto&i:g.placements)if(i.prototype==p.id&&i.dynamic==dynamic)instances.push_back(&i);
                if(instances.empty())continue;
                scene::Scene&s=dynamic?out.dynamics:out.statics;
                scene::MeshData mesh;mesh.name="proc2a-prototype-"+std::to_string(p.id);
                w.allocate(p.mesh.vertices.size()*sizeof(scene::Vertex)+p.mesh.indices.size()*sizeof(std::uint32_t)+instances.size()*(sizeof(mat4)+sizeof(vec4)+sizeof(Placement*)));
                mesh.vertices.reserve(p.mesh.vertices.size());
                mesh.sourceHasNormals=mesh.sourceHasUv0=mesh.sourceHasTangents=mesh.sourceHasColors=true;
                for(const auto&v:p.mesh.vertices) {
                    scene::Vertex vertex;vertex.position=v.position;vertex.normal=v.normal;vertex.uv=v.uv;vertex.tangent=v.tangent;vertex.color=v.color;
                    // Prototype cavity shading has no world-space sunlight direction.
                    vertex.color*=vec4(vec3(.82f+.18f*std::max(0.f,v.normal.y)),1);
                    mesh.vertices.push_back(vertex);
                    for(float f:{v.position.x,v.position.y,v.position.z,v.normal.x,v.normal.y,v.normal.z,v.uv.x,v.uv.y})hashFloat(out.report.outputHash,f);
                }
                mesh.indices=p.mesh.indices;for(auto index:mesh.indices)out.report.outputHash=mix(out.report.outputHash^index);
                scene::SceneObject object;object.name=mesh.name;object.mesh=static_cast<int>(s.meshes.size());object.material=static_cast<int>(s.materials.size());object.castShadows=false;
                auto material=materials.at(p.surface);
                const auto existing=std::find_if(s.materials.begin(),s.materials.end(),[&](const auto&m){return m.name==material.name;});
                if(existing!=s.materials.end())object.material=static_cast<int>(existing-s.materials.begin());
                else {
                    material.baseColor=static_cast<int>(s.textures.size());
                    s.textures.push_back(textures.at(p.surface));s.materials.push_back(material);
                }
                for(auto i:instances) {
                    object.instanceTransforms.push_back(i->transform);object.instanceTints.push_back(i->tint);
                    out.report.outputHash=mix(out.report.outputHash^i->id);
                    for(unsigned c=0;c<4;++c)for(unsigned row=0;row<4;++row)hashFloat(out.report.outputHash,i->transform[c][row]);
                }
                if(dynamic)out.report.dynamicInstances+=static_cast<unsigned>(instances.size());
                s.meshes.push_back(std::move(mesh));s.objects.push_back(std::move(object));
            }
        }
        if(out.report.dynamicInstances>limits.dynamicInstances||out.animation.size()>limits.animationChannels)
            fail(ErrorCode::Budget,"animation budget");
        if(scene::validateScene(out.statics).hasErrors()||(!out.dynamics.objects.empty()&&scene::validateScene(out.dynamics).hasErrors()))
            fail(ErrorCode::Geometry,"generated scene validation failed");
        for(auto&s:out.report.textureSha256)out.report.outputHash=seed(out.report.outputHash,s);
        out.report.materials=static_cast<unsigned>(materials.size());out.report.work=w.work;out.report.nodes=w.nodes;out.report.edges=w.edges;
        out.report.transientBytes=w.allocationBytes;
        identify(out,r,limits);
        w.enterPhase(w.activePhase);out.report.phaseMs=w.phaseMs;
        out.report.compileMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        return out;
    }catch(const Failure&e){return std::unexpected(e.error);}
}
} // namespace
std::expected<CompiledEnvironment,Error> compile(const Recipe& r,const Limits& limits,const bool* cancelled) {
    auto generated=generate(r,limits,cancelled);
    if(!generated)return std::unexpected(generated.error());
    return compileGenerated(std::move(*generated),limits,cancelled);
}
std::expected<CompiledEnvironment,Error> compileGarden(
    const Recipe& r,std::span<const GardenSlot> slots,const Limits& limits,const bool* cancelled) {
    auto generated=generateGarden(r,slots,limits,cancelled);
    if(!generated)return std::unexpected(generated.error());
    return compileGenerated(std::move(*generated),limits,cancelled);
}
} // namespace mgfx::proc2a
