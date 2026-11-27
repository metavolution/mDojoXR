#include "mgfx/procedural2A/TidalArchive.h"
#include "mgfx/procedural2A/Geometry.h"
#include "mgfx/scene/AssetValidation.h"
#include "mgfx/scene/TexturePayload.h"
#include "Canonical.h"
#include "PreparedSceneIdentity.h"
#include "PreparedColorSurface.h"
#include "MeshStaging.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <new>
#include <utility>

namespace mgfx::proc2a {
namespace {
constexpr float pi=3.14159265358979323846f;
constexpr Box play{{-3,0,-6},{3,3.5f,3}};
enum Material : unsigned { Limestone, Ceramic, Mineral, Brass, Foliage, Flower, Pod, Inlay, Count };

scene::TextureSource tile(unsigned kind, Id master, WorkBudget& w, Report& report) {
    PhaseScope phase(w,Phase::Surface);
    constexpr unsigned edge=128;
    detail::PreparedColorSurface surface(edge,w,report,"tidal texture budget");
    auto& image=surface.image;
    const std::array<vec3,Count> colors{{
        {.69f,.67f,.57f},{.83f,.79f,.66f},{.028f,.42f,.38f},
        {.48f,.30f,.105f},{.045f,.22f,.12f},{.88f,.57f,.48f},
        {.62f,.55f,.40f},{.18f,.27f,.23f}}};
    const float shift=unit(seed(master,"tidal-tile",kind))*2*pi;
    const bool generic=kind!=Limestone && kind!=Ceramic && kind!=Brass && kind!=Mineral;
    for(unsigned y=0;y<edge;++y) {
        const float v=(float(y)+.5f)/edge;
        const float V=2*pi*v;
        // Compute only the row term used by this material's shade equation.
        const float cosV=generic?std::cos(V):0.f;
        const float cosVShift=kind==Ceramic?std::cos(V+shift):0.f;
        const float cos3VShift=kind==Brass?std::cos(3*V+shift):0.f;
        const float sinVShift=kind==Mineral?std::sin(V+shift):0.f;
        for(unsigned x=0;x<edge;++x) {
            const float u=(float(x)+.5f)/edge;
            // Only broad, periodic forms: each remains quiet after mip filtering.
            const float U=2*pi*u;
            float shade;
            if(kind==Limestone) // soft horizontal sediment, including the flat deck
                shade=.96f+.028f*std::cos(V+.30f*std::sin(U+shift));
            else if(kind==Ceramic) // shallow, overlapping shell scallops
                shade=.96f+.026f*std::cos(2*U+.42f*cosVShift);
            else if(kind==Brass) // broad brushed marks, not subpixel scratches
                shade=.94f+.035f*std::cos(V+.12f*std::sin(U))+.010f*cos3VShift;
            else if(kind==Mineral) // opaque turquoise veining, with no water shading
                shade=.94f+.040f*std::sin(U+V+.32f*sinVShift);
            else
                shade=.96f+.018f*std::cos(U+shift)*cosV;
            for(unsigned c=0;c<3;++c) image.pixels[(y*edge+x)*4+c]=
                static_cast<std::uint8_t>(std::lround(255*detail::linearToSrgb(colors[kind][c]*shade)));
            image.pixels[(y*edge+x)*4+3]=255;
        }
    }
    return surface.finish(w,report,"tidal texture budget","invalid tidal texture");
}

void safeAppendPiece(detail::MeshStaging& staging,Mesh& target,const Mesh& source,const mat4& transform) {
    const Box b=transformed(source.bounds,transform);
    if(!finite(b.min)||!finite(b.max)||overlaps(b,play))
        fail(ErrorCode::Placement,"tidal geometry intersects play keepout");
    staging.appendPiece(target,source,transform);
}
scene::MeshData convert(Mesh&& mesh,std::string_view name) {
    scene::MeshData out;out.name=name;
    out.sourceHasNormals=out.sourceHasUv0=out.sourceHasTangents=out.sourceHasColors=true;
    out.vertices.reserve(mesh.vertices.size());
    for(const auto& v:mesh.vertices) {
        scene::Vertex p;p.position=v.position;p.normal=v.normal;p.uv=v.uv;p.tangent=v.tangent;
        const float shade=.82f+.18f*std::max(0.f,v.normal.y);
        p.color=v.color*vec4(vec3(shade),1);out.vertices.push_back(p);
    }
    // Geometry checks/counts are complete; transfer the staging index storage.
    out.indices=std::move(mesh.indices);
    return out;
}
Id shortHash(std::string_view s) {
    Id n=0;for(unsigned i=0;i<16;++i){char c=s[i];n=(n<<4)|Id(c<='9'?c-'0':c-'a'+10);}return n;
}
void identities(CompiledEnvironment& out,const TidalArchiveRecipe& r,const Limits& l) {
    Canonical recipe("proc2a-tidal-recipe");recipe.u64(r.masterSeed);recipe.u8(static_cast<unsigned>(r.quality));recipe.number(r.floorY);
    out.report.recipeSha256=recipe.finish();out.report.recipeHash=shortHash(out.report.recipeSha256);
    Canonical modules("proc2a-tidal-modules");modules.text("core");modules.u32(1);modules.text("botany");modules.u32(1);
    out.report.modulesSha256=modules.finish();out.report.moduleHash=shortHash(out.report.modulesSha256);
    Canonical budget("proc2a-tidal-budget");
    for(auto n:{l.uniqueTriangles,l.expandedTriangles,l.instances,l.materials,l.textureBytes,l.transientBytes,l.nodes,l.edges,l.work})budget.u64(n);
    for(auto n:{l.textureEdge,l.animationChannels,l.dynamicInstances,l.drawCommands})budget.u32(n);
    out.report.budgetSha256=budget.finish();
    Canonical layout("proc2a-tidal-layout");layout.box(out.layout.bounds);layout.u64(out.layout.keepouts.size());
    for(const auto& b:out.layout.keepouts)layout.box(b);
    layout.u64(out.layout.groundKeepouts.size());for(const auto& b:out.layout.groundKeepouts)layout.box(b);
    layout.u64(out.layout.anchors.size());for(const auto& a:out.layout.anchors){layout.u64(a.id);layout.vector(a.root);layout.box(a.reservation);}
    out.report.layoutSha256=layout.finish();out.report.layoutHash=shortHash(out.report.layoutSha256);
    Canonical output("proc2a-tidal-output");detail::appendPreparedSceneV1(output,out.statics);detail::appendPreparedSceneV1(output,out.dynamics);
    out.report.outputSha256=output.finish();out.report.outputHash=shortHash(out.report.outputSha256);
    Canonical animation("proc2a-tidal-animation");animation.u64(0);out.report.animationSha256=animation.finish();
}
} // namespace

std::expected<CompiledEnvironment,Error> compileTidalArchive(
    const TidalArchiveRecipe& r,const Limits& limits,const bool* cancelled) {
    try {
#if !MGFX_PROC2A_BOTANY
        fail(ErrorCode::MissingCapability,"tidal archive requires botany module");
#else
        if(static_cast<unsigned>(r.quality)>static_cast<unsigned>(Quality::High))
            fail(ErrorCode::InvalidRecipe,"invalid tidal quality");
        if(!std::isfinite(r.floorY)||r.floorY< -10.f||r.floorY>10.f)
            fail(ErrorCode::InvalidRecipe,"invalid tidal floor elevation");
        constexpr std::uint64_t maxTriangles=8000, maxVertices=16000;
        if(limits.uniqueTriangles<maxTriangles||limits.expandedTriangles<maxTriangles||
           limits.instances<Count||limits.materials<Count||limits.drawCommands<Count||
           limits.textureEdge<128||limits.textureBytes<Count*87380ull)
            fail(ErrorCode::Budget,"tidal scene preflight budget");
        const auto start=std::chrono::steady_clock::now();
        WorkBudget w{limits};w.cancelled=cancelled;w.spend();
        // Covers growth, mesh conversion, validation and canonical traversal.
        // Primitive generators charge their own cumulative scratch separately.
        w.allocate(maxVertices*2*(sizeof(Vertex)+sizeof(scene::Vertex))+
                   maxTriangles*3*2*sizeof(std::uint32_t)+32768);
        w.spend(400'000);
        CompiledEnvironment out;out.statics.sourceFormat="PROCEDURAL";
        const vec3 elevation(0,r.floorY,0);
        const Box worldPlay{play.min+elevation,play.max+elevation};
        out.layout.keepouts.push_back(worldPlay);
        std::array<Mesh,Count> meshes;
        detail::MeshStaging staging;
        auto safeAppend=[&](Mesh& target,const Mesh& source,const mat4& transform) {
            safeAppendPiece(staging,target,source,transform);
        };
        w.enterPhase(Phase::Geometry);
        auto placeBox=[&](unsigned material,vec3 size,vec3 center) {
            safeAppend(meshes[material],box(size),glm::translate(mat4(1),center));
        };
        // Seamless training floor, with its top exactly on local y=0.
        placeBox(Limestone,{15,.12f,21},{0,-.06f,-2});
        // Stone-lined opaque mineral channels frame the floor on three sides.
        {
            const auto mineralChannel=box({.52f,.035f,18});
            const auto inlayChannel=box({.10f,.045f,18});
            for(float x:{-6.8f,6.8f}) {
                safeAppend(meshes[Mineral],mineralChannel,glm::translate(mat4(1),vec3(x,.0175f,-2)));
                safeAppend(meshes[Inlay],inlayChannel,glm::translate(mat4(1),vec3(x+(x<0?-.36f:.36f),.0225f,-2)));
            }
        }
        placeBox(Mineral,{12,.035f,.48f},{0,.0175f,-10.4f});
        placeBox(Inlay,{12,.045f,.10f},{0,.0225f,-10.78f});
        // Terraced ceramic planters provide low, broad contact under the gardens.
        {
            const auto ceramicPlanter=box({2.3f,.25f,2.5f});
            const auto limestonePlanter=box({1.8f,.20f,2.f});
            for(float x:{-5.6f,5.6f}) for(float z:{-8.5f,-2.f,4.5f}) {
                safeAppend(meshes[Ceramic],ceramicPlanter,glm::translate(mat4(1),vec3(x,.125f,z)));
                safeAppend(meshes[Limestone],limestonePlanter,glm::translate(mat4(1),vec3(x,.35f,z)));
            }
        }
        // Three ribbed shell sections, each deliberately broken into short
        // sweeps so its local admission bounds cannot cover empty play space.
        {
            const auto ribFoot=box({.40f,.65f,.40f});
            for(float z:{-9.f,-2.f,5.f}) {
                for(float x:{-7.15f,7.15f})
                    safeAppend(meshes[Ceramic],ribFoot,glm::translate(mat4(1),vec3(x,.325f,z)));
                std::array<vec3,33> points{};std::array<float,33> radii{};
                for(unsigned i=0;i<points.size();++i) {
                    const float a=pi*float(i)/float(points.size()-1);
                    points[i]={7.15f*std::cos(a),.65f+6.1f*std::sin(a),z};
                    radii[i]=.065f;
                }
                for(unsigned i=0;i<32;i+=4)
                    safeAppend(meshes[Brass],sweep(std::span(points).subspan(i,5),
                               std::span(radii).subspan(i,5),6,w),mat4(1));
            }
        }
        // Opaque ceramic shell panels bridge the ribs. Small gaps at each
        // strip and rib make intentional seams, avoiding coplanar layering.
        // Each faceted patch faces the room interior; UV u follows its arc and
        // v follows the room length, so the tangent handedness is negative.
        for(const auto& span:std::array<std::array<float,2>,2>{{{{-8.88f,-2.12f}},{{-1.88f,4.88f}}}}) {
            constexpr unsigned strips=12;
            constexpr float start=.75f, end=pi-.75f, gap=.009f;
            for(unsigned i=0;i<strips;++i) {
                const float a0=start+(end-start)*float(i)/strips+gap;
                const float a1=start+(end-start)*float(i+1)/strips-gap;
                const vec3 p0(7.15f*std::cos(a0),.80f+6.1f*std::sin(a0),span[0]);
                const vec3 p1(7.15f*std::cos(a1),.80f+6.1f*std::sin(a1),span[0]);
                const vec3 tangent=glm::normalize(p1-p0);
                const vec3 normal=glm::normalize(glm::cross(vec3(0,0,1),tangent));
                const float u0=8.f*float(i)/strips, u1=8.f*float(i+1)/strips;
                const float length=span[1]-span[0];
                Mesh panel;
                panel.vertices={
                    {p0,normal,{u0,0},vec4(1),vec4(tangent,-1)},
                    {p1,normal,{u1,0},vec4(1),vec4(tangent,-1)},
                    {p1+vec3(0,0,length),normal,{u1,length},vec4(1),vec4(tangent,-1)},
                    {p0+vec3(0,0,length),normal,{u0,length},vec4(1),vec4(tangent,-1)}};
                panel.indices={0,2,1,0,3,2};
                finish(panel);safeAppend(meshes[Ceramic],panel,mat4(1));
            }
        }
        // A low-frequency logarithmic shell spiral forms a rear focal sculpture.
        // The two parallel curves read as a carved ceramic ribbon and brass edge.
        for(unsigned strand=0;strand<2;++strand) {
            std::array<vec3,97> points{};std::array<float,97> radii{};
            for(unsigned i=0;i<points.size();++i) {
                const float t=float(i)/float(points.size()-1), a=.5f+t*4.8f*pi;
                // Offset the narrow brass curve radially and toward the viewer;
                // placing it behind the ceramic tube would bury the entire trim.
                const float radius=.35f*std::pow(3.1f/.35f,t)+float(strand)*.23f;
                points[i]={radius*std::cos(a),4.25f+radius*std::sin(a),-11.35f+float(strand)*.04f};
                radii[i]=strand?.045f:.16f;
            }
            safeAppend(meshes[strand?Brass:Ceramic],sweep(points,radii,6,w),mat4(1));
        }
        // Seedpods hang from the shell, static and opaque, with visible brass stems.
        const auto pod=stone(seed(r.masterSeed,"tidal-pod"),{.65f,1.25f,.65f},r.quality,w);
        for(float x:{-4.7f,4.7f}) for(float z:{-9.f,5.f}) {
            safeAppend(meshes[Pod],pod,glm::translate(mat4(1),vec3(x,4.f,z)));
            std::array<vec3,2> p{vec3(x,4.6f,z),vec3(x,5.25f,z)};
            std::array<float,2> rad{.025f,.025f};
            safeAppend(meshes[Brass],sweep(p,rad,6,w),mat4(1));
        }
        auto fern=plant(PlantKind::Fern,seed(r.masterSeed,"tidal-fern"),r.quality,w);
        auto lotus=plant(PlantKind::Lotus,seed(r.masterSeed,"tidal-lotus"),r.quality,w);
        for(float x:{-5.6f,5.6f}) for(float z:{-8.5f,-2.f,4.5f}) {
            const mat4 t=glm::translate(mat4(1),vec3(x,.45f,z));
            const Plant& p=(z==-2.f)?lotus:fern;
            if(!p.stem.indices.empty())safeAppend(meshes[Foliage],p.stem,t);
            if(!p.leaves.indices.empty())safeAppend(meshes[Foliage],p.leaves,t);
            if(!p.flowers.indices.empty())safeAppend(meshes[Flower],p.flowers,t);
        }
        std::uint64_t vertices=0,triangles=0;
        bool first=true;
        for(auto& m:meshes) {
            w.spend();
            for(auto& v:m.vertices)v.position+=elevation;
            finish(m);validate(m);vertices+=m.vertices.size();triangles+=m.indices.size()/3;
            // Whole-group bounds can span the void between distinct pieces.
            // Per-triangle bounds preserve the open Basic training volume.
            for(std::size_t i=0;i<m.indices.size();i+=3) {
                const vec3 a=m.vertices[m.indices[i]].position,b=m.vertices[m.indices[i+1]].position,
                           c=m.vertices[m.indices[i+2]].position;
                const Box bnd{glm::min(a,glm::min(b,c)),glm::max(a,glm::max(b,c))};
                if(overlaps(bnd,worldPlay))fail(ErrorCode::Placement,"tidal triangle intersects play keepout");
            }
            if(first){out.layout.bounds=m.bounds;first=false;}
            else {out.layout.bounds.min=glm::min(out.layout.bounds.min,m.bounds.min);
                  out.layout.bounds.max=glm::max(out.layout.bounds.max,m.bounds.max);}
        }
        if(vertices>maxVertices||triangles>maxTriangles)fail(ErrorCode::Budget,"tidal fixed geometry bound exceeded");
        w.enterPhase(Phase::Compile);
        for(unsigned i=0;i<Count;++i) {
            const std::string name="tidal-surface-"+std::to_string(i);
            scene::MaterialDef material;material.name=name;material.unlit=true;material.metallicFactor=0;
            material.roughnessFactor=1;material.doubleSided=(i==Foliage||i==Flower);
            material.baseColor=static_cast<scene::TextureIndex>(out.statics.textures.size());
            scene::SceneObject object;object.name=name;object.mesh=static_cast<scene::MeshIndex>(out.statics.meshes.size());
            object.material=static_cast<scene::MaterialIndex>(out.statics.materials.size());object.castShadows=false;
            out.statics.textures.push_back(tile(i,r.masterSeed,w,out.report));
            out.statics.materials.push_back(std::move(material));
            out.statics.meshes.push_back(convert(std::move(meshes[i]),name));out.statics.objects.push_back(std::move(object));
        }
        if(scene::validateScene(out.statics).hasErrors())fail(ErrorCode::Geometry,"invalid tidal scene");
        out.report.uniqueTriangles=out.report.expandedTriangles=triangles;
        out.report.instances=Count;out.report.materials=Count;
        out.report.work=w.work;out.report.transientBytes=w.allocationBytes;out.report.nodes=w.nodes;out.report.edges=w.edges;
        identities(out,r,limits);w.spend();out.report.work=w.work;
        w.enterPhase(w.activePhase);out.report.phaseMs=w.phaseMs;
        out.report.compileMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        return out;
#endif
    } catch(const Failure& e) {return std::unexpected(e.error);}
      catch(const std::bad_alloc&) {return std::unexpected(Error{ErrorCode::Budget,"tidal allocation failed"});}
}
} // namespace mgfx::proc2a
