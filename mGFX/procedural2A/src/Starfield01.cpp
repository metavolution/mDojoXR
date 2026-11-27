#include "mgfx/procedural2A/Starfield01.h"
#include "mgfx/procedural2A/Geometry.h"
#include "mgfx/scene/AssetValidation.h"
#include "mgfx/scene/TexturePayload.h"
#include "Canonical.h"
#include "MeshStaging.h"
#include "PreparedSceneIdentity.h"
#include "PreparedColorSurface.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <new>
#include <utility>

namespace mgfx::proc2a {
namespace {
constexpr Box play{{-3,0,-6},{3,3.5f,3}};
enum Material : unsigned { Deck, Hull, Rib, Amber, Machinery, Edge, Count };
scene::TextureSource tile(unsigned kind,Id master,WorkBudget& w,Report& report) {
    PhaseScope phase(w,Phase::Surface);
    constexpr unsigned edge=128;
    detail::PreparedColorSurface surface(edge,w,report,"courier texture budget");
    auto& image=surface.image;
    const std::array<vec3,Count> colors{{{.12f,.17f,.21f},{.075f,.105f,.14f},
        {.20f,.25f,.29f},{.84f,.35f,.055f},{.095f,.13f,.16f},{.31f,.36f,.38f}}};
    constexpr float pi=3.14159265358979323846f;
    const float shift=unit(seed(master,"courier-tile",kind))*2*pi;
    const bool panel=kind==Deck||kind==Hull||kind==Machinery;
    const float columns=kind==Machinery?2.f:1.f;
    const float rows=kind==Deck?2.f:1.f;
    for(unsigned y=0;y<edge;++y) {
        const float y01=(float(y)+.5f)/edge;
        const float v=2*pi*y01;
        const float cosV=std::cos(v);
        const float py=panel?std::fmod(y01*rows,1.f):0.f;
        const float dy=panel?std::min(py,1.f-py):0.f;
        for(unsigned x=0;x<edge;++x) {
            const float x01=(float(x)+.5f)/edge;
            const float u=2*pi*x01;
            float shade;
            if(panel) {
                // Repeatable wide seams and inset grooves make actual modular
                // plates, while low-frequency brush marks remain stable under mips.
                const float px=std::fmod(x01*columns,1.f);
                const float dx=std::min(px,1.f-px);
                const float edge=std::min(dx,dy);
                const float seam=std::clamp((.075f-edge)/.035f,0.f,1.f);
                const float inset=std::clamp((.035f-std::abs(edge-.16f))/.025f,0.f,1.f);
                const float brush=.025f*std::cos(3*v+.18f*std::sin(u+shift));
                shade=.96f-.24f*seam-.10f*inset+brush+.025f*std::cos(u+shift)*cosV;
            } else if(kind==Amber)shade=.92f+.04f*cosV;
            else shade=.93f+.035f*std::cos(u+shift)*cosV;
            for(unsigned c=0;c<3;++c) image.pixels[(y*edge+x)*4+c]=
                static_cast<std::uint8_t>(std::lround(255*detail::linearToSrgb(colors[kind][c]*shade)));
            image.pixels[(y*edge+x)*4+3]=255;
        }
    }
    return surface.finish(w,report,"courier texture budget","invalid courier texture");
}
void safeAppend(detail::MeshStaging& staging,Mesh& target,const Mesh& source,const mat4& transform) {
    const Box b=transformed(source.bounds,transform);
    if(!finite(b.min)||!finite(b.max)||overlaps(b,play))fail(ErrorCode::Placement,"courier geometry intersects play keepout");
    staging.appendPiece(target,source,transform);
}
scene::MeshData convert(Mesh&& mesh,std::string_view name) {
    scene::MeshData out;out.name=name;
    out.sourceHasNormals=out.sourceHasUv0=out.sourceHasTangents=out.sourceHasColors=true;
    out.vertices.reserve(mesh.vertices.size());
    const vec3 lightDirection=glm::normalize(vec3(-.4f,.7f,.5f));
    for(const auto& v:mesh.vertices) {
        scene::Vertex p;p.position=v.position;p.normal=v.normal;p.uv=v.uv;p.tangent=v.tangent;
        // Directional colour is baked into vertices, requiring no room lights.
        const float shade=.68f+.22f*std::max(0.f,v.normal.y)+.10f*std::max(0.f,glm::dot(v.normal,lightDirection));
        p.color=v.color*vec4(vec3(shade),1);out.vertices.push_back(p);
    }
    // Geometry checks/counts are complete; transfer the staging index storage.
    out.indices=std::move(mesh.indices);
    return out;
}
// Six independent faces retain proper flat normals and metric texture charts.
void quad(Mesh& m,vec3 a,vec3 b,vec3 c,vec3 d) {
    const vec3 u=glm::normalize(b-a), normal=glm::normalize(glm::cross(b-a,c-a));
    const float width=glm::length(b-a),height=glm::length(d-a);
    const auto base=static_cast<std::uint32_t>(m.vertices.size());
    m.vertices.push_back({a,normal,{0,0},vec4(1),vec4(u,1)});
    m.vertices.push_back({b,normal,{width,0},vec4(1),vec4(u,1)});
    m.vertices.push_back({c,normal,{width,height},vec4(1),vec4(u,1)});
    m.vertices.push_back({d,normal,{0,height},vec4(1),vec4(u,1)});
    for(auto i:{0u,1u,2u,0u,2u,3u})m.indices.push_back(base+i);
}
Mesh prow() {
    const vec3 a(-7.5f,0,-11),b(7.5f,0,-11),c(3,0,-16),d(-3,0,-16), down(0,-.12f,0);
    Mesh m;quad(m,a,b,c,d);quad(m,d+down,c+down,b+down,a+down);
    quad(m,b,a,a+down,b+down);quad(m,c,b,b+down,c+down);
    quad(m,d,c,c+down,d+down);quad(m,a,d,d+down,a+down);finish(m);return m;
}
Id shortHash(std::string_view s) {
    Id n=0;for(unsigned i=0;i<16;++i){char c=s[i];n=(n<<4)|Id(c<='9'?c-'0':c-'a'+10);}return n;
}
void identities(Starfield01Environment& env,const Starfield01Recipe& r,const Limits& l) {
    auto& out=env.hull;
    Canonical recipe("proc2a-courier-recipe");recipe.u64(r.masterSeed);recipe.u8(static_cast<unsigned>(r.quality));recipe.number(r.floorY);
    out.report.recipeSha256=recipe.finish();out.report.recipeHash=shortHash(out.report.recipeSha256);
    Canonical modules("proc2a-courier-modules");modules.text("core");modules.u32(1);modules.text("animation");modules.u32(1);
    out.report.modulesSha256=modules.finish();out.report.moduleHash=shortHash(out.report.modulesSha256);
    Canonical budget("proc2a-courier-budget");
    for(auto n:{l.uniqueTriangles,l.expandedTriangles,l.instances,l.materials,l.textureBytes,l.transientBytes,l.nodes,l.edges,l.work})budget.u64(n);
    for(auto n:{l.textureEdge,l.animationChannels,l.dynamicInstances,l.drawCommands})budget.u32(n);
    out.report.budgetSha256=budget.finish();
    Canonical layout("proc2a-courier-layout");layout.box(out.layout.bounds);layout.u64(out.layout.keepouts.size());
    for(const auto& b:out.layout.keepouts)layout.box(b);
    layout.u64(out.layout.groundKeepouts.size());for(const auto& b:out.layout.groundKeepouts)layout.box(b);
    layout.u64(out.layout.anchors.size());for(const auto& a:out.layout.anchors){layout.u64(a.id);layout.vector(a.root);layout.box(a.reservation);}
    out.report.layoutSha256=layout.finish();out.report.layoutHash=shortHash(out.report.layoutSha256);
    Canonical output("proc2a-courier-output");detail::appendPreparedSceneV1(output,out.statics);detail::appendPreparedSceneV1(output,out.dynamics);
    for(const auto& layer:env.starLayers)detail::appendPreparedSceneV1(output,layer);
    out.report.outputSha256=output.finish();out.report.outputHash=shortHash(out.report.outputSha256);
    Canonical animation("proc2a-courier-animation");animation.u32(starStreamLayerCount);animation.u32(starStreamCopyCount);
    animation.number(starStreamSegmentLength);for(float v:starStreamSpeeds)animation.number(v);
    for(float v:starStreamCopyCenters)animation.number(v);animation.u32(starStreamStarsPerLayer);
    out.report.animationSha256=animation.finish();
}
} // namespace

std::expected<Starfield01Environment,Error> compileStarfield01(
    const Starfield01Recipe& r,const Limits& limits,const bool* cancelled) {
    try {
#if !MGFX_PROC2A_ANIMATION
        fail(ErrorCode::MissingCapability,"SpaceWalk requires animation module");
#else
        if(static_cast<unsigned>(r.quality)>static_cast<unsigned>(Quality::High) ||
           !std::isfinite(r.floorY)||r.floorY< -10.f||r.floorY>10.f)
            fail(ErrorCode::InvalidRecipe,"invalid courier recipe");
        constexpr std::uint64_t maxUnique=12000,maxExpanded=24000,maxVertices=24000;
        constexpr unsigned instances=Count+starStreamLayerCount*starStreamCopyCount;
        constexpr unsigned materialCount=Count+starStreamLayerCount;
        if(limits.uniqueTriangles<maxUnique||limits.expandedTriangles<maxExpanded||
           limits.instances<instances||limits.materials<materialCount||limits.drawCommands<instances||
           limits.dynamicInstances<starStreamLayerCount*starStreamCopyCount||limits.animationChannels<starStreamLayerCount||
           limits.textureEdge<128||limits.textureBytes<Count*87380ull)
            fail(ErrorCode::Budget,"courier scene preflight budget");
        const auto start=std::chrono::steady_clock::now();
        WorkBudget w{limits};w.cancelled=cancelled;w.spend();
        // Includes staging, scene conversion, validation, and digest traversal.
        w.allocate(maxVertices*2*(sizeof(Vertex)+sizeof(scene::Vertex))+
                   maxExpanded*3*2*sizeof(std::uint32_t)+32768);
        w.spend(400000);
        Starfield01Environment env;auto& out=env.hull;out.statics.sourceFormat="PROCEDURAL";
        const vec3 elevation(0,r.floorY,0);
        const Box worldPlay{play.min+elevation,play.max+elevation};out.layout.keepouts.push_back(worldPlay);
        std::array<Mesh,Count> meshes;detail::MeshStaging staging;w.enterPhase(Phase::Geometry);
        auto place=[&](unsigned material,vec3 size,vec3 center) {
            safeAppend(staging,meshes[material],box(size),glm::translate(mat4(1),center));
        };
        // Flat 15 x 26 m deck, with a five-metre tapered forward extension.
        place(Deck,{15,.12f,21},{0,-.06f,-.5f});safeAppend(staging,meshes[Deck],prow(),mat4(1));
        // Dark engine housings extend beyond the deck; broad fins and inset
        // seams make the industrial silhouette readable without dynamic lights.
        for(float side:{-1.f,1.f}) {
            place(Hull,{2.1f,1.1f,20},{side*8.25f,-.35f,-2});
            place(Machinery,{1.35f,.65f,5.0f},{side*8.35f,.40f,-9});
            place(Machinery,{1.35f,.65f,5.0f},{side*8.35f,.40f,5});
            place(Edge,{.16f,.18f,19},{side*7.35f,.09f,-1.5f});
            place(Amber,{.11f,.04f,17},{side*6.55f,.025f,-1});
            for(float z:{-9.f,-5.f,-1.f,3.f,7.f}) {
                place(Rib,{.65f,.50f,.35f},{side*7.05f,.25f,z});
                // Fin bases rest on whichever housing lies beneath them.
                const bool raisedHousing=z== -9.f||z==3.f||z==7.f;
                place(Edge,{1.65f,.12f,.25f},{side*8.25f,raisedHousing?.785f:.26f,z});
            }
        }
        // Raised rear bridge stays completely outside the swept central volume.
        place(Hull,{11.5f,1.35f,2.5f},{0,.675f,8.2f});
        place(Machinery,{7.5f,1.65f,1.25f},{0,2.175f,8.65f});
        place(Rib,{.28f,2.2f,1.1f},{-4.8f,2.0f,8.5f});
        place(Rib,{.28f,2.2f,1.1f},{4.8f,2.0f,8.5f});
        place(Amber,{6.6f,.10f,.10f},{0,1.40f,6.90f});
        place(Edge,{11.5f,.13f,.24f},{0,1.40f,7.0f});
        // Forward framing beyond the play volume reinforces the pointed bow.
        place(Rib,{5.5f,.35f,.32f},{0,.175f,-13.8f});
        place(Amber,{4.8f,.04f,.11f},{0,.025f,-12.4f});
        std::uint64_t hullTriangles=0,vertices=0;bool first=true;
        for(auto& mesh:meshes) {
            w.spend();for(auto& v:mesh.vertices)v.position+=elevation;
            finish(mesh);validate(mesh);vertices+=mesh.vertices.size();hullTriangles+=mesh.indices.size()/3;
            for(std::size_t i=0;i<mesh.indices.size();i+=3) {
                const vec3 a=mesh.vertices[mesh.indices[i]].position,b=mesh.vertices[mesh.indices[i+1]].position,c=mesh.vertices[mesh.indices[i+2]].position;
                const Box bounds{glm::min(a,glm::min(b,c)),glm::max(a,glm::max(b,c))};
                if(overlaps(bounds,worldPlay))fail(ErrorCode::Placement,"courier triangle intersects play keepout");
            }
            if(first){out.layout.bounds=mesh.bounds;first=false;}
            else {out.layout.bounds.min=glm::min(out.layout.bounds.min,mesh.bounds.min);out.layout.bounds.max=glm::max(out.layout.bounds.max,mesh.bounds.max);}
        }
        w.enterPhase(Phase::Compile);
        for(unsigned i=0;i<Count;++i) {
            const std::string name="courier-surface-"+std::to_string(i);
            scene::MaterialDef material;material.name=name;material.unlit=true;material.metallicFactor=0;material.roughnessFactor=1;
            material.baseColor=static_cast<scene::TextureIndex>(out.statics.textures.size());
            scene::SceneObject object;object.name=name;object.mesh=static_cast<scene::MeshIndex>(out.statics.meshes.size());
            object.material=static_cast<scene::MaterialIndex>(out.statics.materials.size());object.castShadows=false;
            out.statics.textures.push_back(tile(i,r.masterSeed,w,out.report));out.statics.materials.push_back(std::move(material));
            out.statics.meshes.push_back(convert(std::move(meshes[i]),name));out.statics.objects.push_back(std::move(object));
        }
        if(scene::validateScene(out.statics).hasErrors())fail(ErrorCode::Geometry,"invalid courier hull scene");
        env.starLayers=generateStarStream({r.masterSeed,starStreamStarsPerLayer,r.floorY+1.6f},w);
        std::uint64_t starTriangles=0;
        for(const auto& layer:env.starLayers)for(const auto& mesh:layer.meshes) {
            vertices+=mesh.vertices.size();starTriangles+=mesh.indices.size()/3;
        }
        const std::uint64_t unique=hullTriangles+starTriangles,expanded=hullTriangles+starTriangles*starStreamCopyCount;
        if(vertices>maxVertices||unique>maxUnique||expanded>maxExpanded)fail(ErrorCode::Budget,"courier fixed geometry bound exceeded");
        out.report.uniqueTriangles=unique;out.report.expandedTriangles=expanded;out.report.instances=instances;
        out.report.materials=materialCount;out.report.dynamicInstances=starStreamLayerCount*starStreamCopyCount;
        out.report.work=w.work;out.report.transientBytes=w.allocationBytes;out.report.nodes=w.nodes;out.report.edges=w.edges;
        identities(env,r,limits);w.spend();out.report.work=w.work;w.enterPhase(w.activePhase);out.report.phaseMs=w.phaseMs;
        out.report.compileMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        return env;
#endif
    } catch(const Failure& e){return std::unexpected(e.error);}
      catch(const std::bad_alloc&){return std::unexpected(Error{ErrorCode::Budget,"courier allocation failed"});}
}
} // namespace mgfx::proc2a
