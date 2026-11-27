#include "mgfx/procedural2A/ContemplativeRoom.h"
#include "mgfx/procedural2A/Geometry.h"
#include "mgfx/procedural2B/patterns/EnsoStroke.h"
#include "mgfx/procedural2B/patterns/PolarRosette.h"
#include "mgfx/procedural2B/patterns/WaveInterference.h"
#include "mgfx/scene/AssetValidation.h"
#include "Canonical.h"
#include "MeshStaging.h"
#include "PreparedColorSurface.h"
#include "PreparedSceneIdentity.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace mgfx::proc2a {
namespace {
namespace pat = procedural2B::patterns;
namespace math2b = procedural2B::math2B;
constexpr unsigned edge=128;
constexpr Box play{{-3,0,-6},{3,3.5f,3}};
enum Material : unsigned { Deck, Walls, Trim, Enso, Rosette, Wave, Count };

[[noreturn]] void patternFailure(const pat::PatternGenerationError& error) {
    fail(error.reason==pat::PatternGenerationFailure::InvalidInput
             ? ErrorCode::Geometry : ErrorCode::Budget,error.message);
}

// Rasterize only the expanded texel bounding rectangle for each 2B segment.
// Coverage is the maximum of the tapered strokes, so crossings stay opaque.
// Work is charged before each rectangle; the segment cap and 128² tile bound
// also put a hard ceiling on a single cancellation interval.
void rasterPath(const math2b::SampledPath2D& path, std::vector<float>& coverage, WorkBudget& w) {
    const auto& samples=path.samples;
    if(samples.size()<2) fail(ErrorCode::Geometry,"empty contemplative path");
    const std::size_t segments=path.closed?samples.size():samples.size()-1;
    constexpr float pixel=2.f/edge;
    for(std::size_t i=0;i<segments;++i) {
        const auto& a=samples[i];const auto& b=samples[(i+1)%samples.size()];
        const vec2 delta=b.position-a.position;
        const float denom=glm::dot(delta,delta);
        const float radius=std::max(a.halfWidth,b.halfWidth)+pixel;
        const auto lower=[&](float n) {return std::clamp(int(std::floor((n+1.f)*edge*.5f)),0,int(edge)-1);};
        const auto upper=[&](float n) {return std::clamp(int(std::ceil((n+1.f)*edge*.5f)),0,int(edge)-1);};
        const int x0=lower(std::min(a.position.x,b.position.x)-radius);
        const int x1=upper(std::max(a.position.x,b.position.x)+radius);
        const int y0=lower(std::min(a.position.y,b.position.y)-radius);
        const int y1=upper(std::max(a.position.y,b.position.y)+radius);
        w.spend(std::uint64_t(x1-x0+1)*std::uint64_t(y1-y0+1));
        for(int y=y0;y<=y1;++y) for(int x=x0;x<=x1;++x) {
            const vec2 p(-1.f+(float(x)+.5f)*pixel,-1.f+(float(y)+.5f)*pixel);
            const float t=denom>0?std::clamp(glm::dot(p-a.position,delta)/denom,0.f,1.f):0.f;
            const float distance=glm::length(p-(a.position+t*delta));
            const float width=a.halfWidth+t*(b.halfWidth-a.halfWidth);
            const float alpha=std::clamp((width+pixel*.5f-distance)/pixel,0.f,1.f);
            auto& dst=coverage[std::size_t(y)*edge+std::size_t(x)];dst=std::max(dst,alpha);
        }
    }
}

scene::TextureSource motif(Material kind,Id master,WorkBudget& w,Report& report) {
    PhaseScope phase(w,Phase::Surface);
    // 2B generators are independently bounded; precharge their declared
    // maximum before calling them, including allocations and evaluation work.
    constexpr std::uint64_t patternBytes=128*1024, patternWork=4096;
    pat::PatternGenerationLimits cap;
    cap.maxPathSamples=4096;cap.maxWorkUnits=patternWork;cap.maxWorkingBytes=patternBytes;
    w.allocate(patternBytes+edge*edge*sizeof(float));w.spend(patternWork);
    std::vector<float> coverage(edge*edge,0.f);
    const procedural2B::SeedTree root(master);
    if(kind==Enso) {
        auto result=pat::generateEnsoStroke(pat::EnsoStrokeParams{},root.child("room04a1/enso"),cap);
        if(!result) patternFailure(result.error());
        rasterPath(result->path,coverage,w);
    } else if(kind==Rosette) {
        auto result=pat::generatePolarRosette(pat::PolarRosetteParams{},root.child("room04a1/rosette"),cap);
        if(!result) patternFailure(result.error());
        for(const auto& path:result->paths) rasterPath(path,coverage,w);
    } else {
        auto result=pat::generateWaveInterference(pat::WaveInterferenceParams{},root.child("room04a1/wave"));
        if(!result) patternFailure(result.error());
        // Fixed default terms are bounded by the 2B hard limit; charge their
        // worst-case sample work ahead of evaluation and poll once per row.
        w.spend(std::uint64_t(edge)*edge*pat::kMaxWaveTerms);
        for(unsigned y=0;y<edge;++y) {
            w.spend();
            for(unsigned x=0;x<edge;++x) {
                const vec2 uv((float(x)+.5f)/edge,(float(y)+.5f)/edge);
                const auto sample=result->evaluate(result->domain.fromUv(uv));
                // Gradient-normalized bands read as soft, roughly even-width
                // nodal lines rather than high-frequency brightness noise.
                const float distance=std::abs(sample.value)/std::max(glm::length(sample.gradient),.35f);
                coverage[y*edge+x]=.70f*std::clamp((.022f-distance)/.014f,0.f,1.f);
            }
        }
    }
    detail::PreparedColorSurface surface(edge,w,report,"contemplative tile budget");
    const vec3 paper(.70f,.68f,.59f), ink(.075f,.095f,.085f);
    for(unsigned y=0;y<edge;++y) {
        w.spend();
        for(unsigned x=0;x<edge;++x) {
            const vec3 c=glm::mix(paper,ink,coverage[y*edge+x]);
            for(unsigned channel=0;channel<3;++channel)
                surface.image.pixels[(y*edge+x)*4+channel]=static_cast<std::uint8_t>(
                    std::lround(255*detail::linearToSrgb(c[channel])));
            surface.image.pixels[(y*edge+x)*4+3]=255;
        }
    }
    auto texture=surface.finish(w,report,"contemplative tile budget","invalid contemplative tile");
    texture.wrapU=texture.wrapV=scene::TextureSource::Wrap::ClampToEdge;
    return texture;
}

// A front-facing 0..1 chart, rather than the metric UVs of box(), presents
// each whole motif once and is positioned just in front of its solid wall.
Mesh panel(float x,float y,float z,float halfWidth,float halfHeight) {
    Mesh m;
    for(auto uv:{vec2(0,0),vec2(1,0),vec2(1,1),vec2(0,1)})
        m.vertices.push_back({{x+(2*uv.x-1)*halfWidth,y+(2*uv.y-1)*halfHeight,z},
                              {0,0,1},uv,vec4(1),{1,0,0,1}});
    m.indices={0,1,2,0,2,3};finish(m);return m;
}
scene::MeshData convert(Mesh&& mesh,const std::string& name) {
    scene::MeshData out;out.name=name;
    out.sourceHasNormals=out.sourceHasUv0=out.sourceHasTangents=out.sourceHasColors=true;
    out.vertices.reserve(mesh.vertices.size());
    for(const auto& v:mesh.vertices) {
        scene::Vertex p;p.position=v.position;p.normal=v.normal;p.uv=v.uv;
        p.tangent=v.tangent;p.color=v.color;out.vertices.push_back(p);
    }
    out.indices=std::move(mesh.indices);return out;
}
Id shortHash(std::string_view s) {
    Id n=0;for(unsigned i=0;i<16;++i){const char c=s[i];n=(n<<4)|Id(c<='9'?c-'0':c-'a'+10);}return n;
}
void identities(CompiledEnvironment& out,const ContemplativeRoomRecipe& r,const Limits& l) {
    Canonical recipe("proc2a-room04a1-recipe");recipe.u64(r.masterSeed);recipe.u8(static_cast<unsigned>(r.quality));recipe.number(r.floorY);
    out.report.recipeSha256=recipe.finish();out.report.recipeHash=shortHash(out.report.recipeSha256);
    Canonical modules("proc2a-room04a1-modules");modules.text("core");modules.u32(1);
    modules.text("2b-enso");modules.u32(pat::kEnsoStrokeAlgorithmVersion);
    modules.text("2b-rosette");modules.u32(pat::kPolarRosetteAlgorithmVersion);
    modules.text("2b-wave");modules.u32(pat::kWaveInterferenceAlgorithmVersion);
    out.report.modulesSha256=modules.finish();out.report.moduleHash=shortHash(out.report.modulesSha256);
    Canonical budget("proc2a-room04a1-budget");
    for(auto n:{l.uniqueTriangles,l.expandedTriangles,l.instances,l.materials,l.textureBytes,l.transientBytes,l.nodes,l.edges,l.work})budget.u64(n);
    for(auto n:{l.textureEdge,l.animationChannels,l.dynamicInstances,l.drawCommands})budget.u32(n);
    out.report.budgetSha256=budget.finish();
    Canonical layout("proc2a-room04a1-layout");layout.box(out.layout.bounds);layout.u64(out.layout.keepouts.size());
    for(const auto& b:out.layout.keepouts)layout.box(b);
    layout.u64(out.layout.groundKeepouts.size());for(const auto& b:out.layout.groundKeepouts)layout.box(b);
    layout.u64(out.layout.anchors.size());for(const auto& a:out.layout.anchors){layout.u64(a.id);layout.vector(a.root);layout.box(a.reservation);}
    out.report.layoutSha256=layout.finish();out.report.layoutHash=shortHash(out.report.layoutSha256);
    Canonical output("proc2a-room04a1-output");detail::appendPreparedSceneV1(output,out.statics);detail::appendPreparedSceneV1(output,out.dynamics);
    out.report.outputSha256=output.finish();out.report.outputHash=shortHash(out.report.outputSha256);
    Canonical animation("proc2a-room04a1-animation");animation.u64(0);out.report.animationSha256=animation.finish();
}
} // namespace

std::expected<CompiledEnvironment,Error> compileContemplativeRoom(
    const ContemplativeRoomRecipe& r,const Limits& limits,const bool* cancelled) {
    try {
        if(static_cast<unsigned>(r.quality)>static_cast<unsigned>(Quality::High) ||
           !std::isfinite(r.floorY)||r.floorY< -10.f||r.floorY>10.f)
            fail(ErrorCode::InvalidRecipe,"invalid contemplative room recipe");
        constexpr std::uint64_t maxTriangles=512,maxVertices=1024;
        if(limits.uniqueTriangles<maxTriangles||limits.expandedTriangles<maxTriangles||
           limits.instances<Count||limits.materials<Count||limits.drawCommands<Count||
           limits.textureEdge<edge||limits.textureBytes<3*87380ull)
            fail(ErrorCode::Budget,"contemplative room preflight budget");
        const auto start=std::chrono::steady_clock::now();
        WorkBudget w{limits};w.cancelled=cancelled;w.spend();
        w.allocate(maxVertices*2*(sizeof(Vertex)+sizeof(scene::Vertex))+
                   maxTriangles*3*2*sizeof(std::uint32_t)+32768);
        // Covers this fixed room's mesh conversion, validation and canonical
        // identity traversal in addition to its small geometry construction.
        w.spend(20000);
        CompiledEnvironment out;out.statics.sourceFormat="PROCEDURAL";
        const vec3 elevation(0,r.floorY,0);
        const Box worldPlay{play.min+elevation,play.max+elevation};
        out.layout.keepouts.push_back(worldPlay);
        std::array<Mesh,Count> meshes;detail::MeshStaging staging;
        w.enterPhase(Phase::Geometry);
        auto add=[&](Material material,Mesh piece,const mat4& transform=mat4(1)) {
            const Box bounds=transformed(piece.bounds,transform);
            if(!finite(bounds.min)||!finite(bounds.max)||overlaps(bounds,play))
                fail(ErrorCode::Placement,"contemplative room intersects play keepout");
            staging.appendPiece(meshes[material],piece,transform);
        };
        auto block=[&](Material material,vec3 size,vec3 center) {
            add(material,box(size),glm::translate(mat4(1),center));
        };
        block(Deck,{15,.12f,21},{0,-.06f,-2});
        block(Walls,{15,6,.18f},{0,3,-12.4f});
        for(float x:{-7.4f,7.4f})block(Walls,{.2f,6,21},{x,3,-2});
        block(Walls,{15,.18f,21},{0,6.09f,-2});
        // The rear triptych faces the gameplay lane. Solid framing sits behind
        // the panels, and the panels themselves occupy distinct planes.
        for(float x:{-4.8f,0.f,4.8f}) {
            block(Trim,{4.1f,4.1f,.12f},{x,3.15f,-12.24f});
            const Material material=x<0?Enso:x>0?Wave:Rosette;
            add(material,panel(x,3.15f,-12.16f,1.94f,1.94f));
        }
        for(float x:{-7.1f,7.1f}) for(float z:{-10.f,-3.f,4.f})
            block(Trim,{.24f,5.9f,.24f},{x,2.95f,z});
        std::uint64_t vertices=0,triangles=0;bool first=true;
        for(auto& m:meshes) {
            w.spend();for(auto& v:m.vertices)v.position+=elevation;
            finish(m);validate(m);vertices+=m.vertices.size();triangles+=m.indices.size()/3;
            if(first){out.layout.bounds=m.bounds;first=false;}
            else {out.layout.bounds.min=glm::min(out.layout.bounds.min,m.bounds.min);
                  out.layout.bounds.max=glm::max(out.layout.bounds.max,m.bounds.max);}
        }
        if(vertices>maxVertices||triangles>maxTriangles)fail(ErrorCode::Budget,"contemplative geometry bound exceeded");
        const std::array<vec3,3> colors{{{.23f,.26f,.23f},{.32f,.34f,.30f},{.09f,.12f,.11f}}};
        w.enterPhase(Phase::Compile);
        for(unsigned i=0;i<Count;++i) {
            const std::string name="room04a1-surface-"+std::to_string(i);
            scene::MaterialDef material;material.name=name;material.unlit=true;
            material.metallicFactor=0;material.roughnessFactor=1;
            if(i<Enso) material.baseColorFactor=vec4(colors[i],1);
            else {
                material.baseColor=static_cast<scene::TextureIndex>(out.statics.textures.size());
                out.statics.textures.push_back(motif(static_cast<Material>(i),r.masterSeed,w,out.report));
            }
            scene::SceneObject object;object.name=name;object.mesh=static_cast<scene::MeshIndex>(out.statics.meshes.size());
            object.material=static_cast<scene::MaterialIndex>(out.statics.materials.size());object.castShadows=false;
            out.statics.materials.push_back(std::move(material));
            out.statics.meshes.push_back(convert(std::move(meshes[i]),name));out.statics.objects.push_back(std::move(object));
        }
        if(scene::validateScene(out.statics).hasErrors())fail(ErrorCode::Geometry,"invalid contemplative scene");
        out.report.uniqueTriangles=out.report.expandedTriangles=triangles;
        out.report.instances=Count;out.report.materials=Count;
        out.report.transientBytes=w.allocationBytes;out.report.nodes=w.nodes;out.report.edges=w.edges;
        identities(out,r,limits);w.spend();out.report.work=w.work;
        w.enterPhase(w.activePhase);out.report.phaseMs=w.phaseMs;
        out.report.compileMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        return out;
    } catch(const Failure& e) {return std::unexpected(e.error);}
      catch(const std::bad_alloc&) {return std::unexpected(Error{ErrorCode::Budget,"contemplative room allocation failed"});}
}
} // namespace mgfx::proc2a
