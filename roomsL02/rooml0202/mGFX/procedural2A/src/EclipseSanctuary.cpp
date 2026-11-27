#include "mgfx/procedural2A/EclipseSanctuary.h"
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
enum Material : unsigned { Deck, Mineral, Rib, Void, Amber, Pearl, Foliage, Flower, Count };

scene::TextureSource tile(unsigned kind, Id master, WorkBudget& w, Report& report) {
    PhaseScope phase(w,Phase::Surface);
    constexpr unsigned edge=128;
    detail::PreparedColorSurface surface(edge,w,report,"eclipse texture budget");
    auto& image=surface.image;
    const std::array<vec3,Count> colors{{
        {.071f,.080f,.091f},{.105f,.115f,.132f},{.145f,.165f,.18f},
        {.0035f,.005f,.012f},{.85f,.36f,.075f},{.90f,.78f,.58f},
        {.055f,.22f,.16f},{.20f,.58f,.52f}}};
    const float shift=unit(seed(master,"eclipse-tile",kind))*2*pi;
    for(unsigned y=0;y<edge;++y) {
        const float v=(float(y)+.5f)/edge;
        const float cosV=std::cos(2*pi*v);
        for(unsigned x=0;x<edge;++x) {
            const float u=(float(x)+.5f)/edge;
            float shade=.96f+.022f*std::cos(2*pi*u+shift)*cosV;
            // A one-metre repeating, low-contrast inlay stays flat in the play area.
            if(kind==Deck) shade*=.97f+.03f*std::cos(2*pi*u)*cosV;
            for(unsigned c=0;c<3;++c) image.pixels[(y*edge+x)*4+c]=
                static_cast<std::uint8_t>(std::lround(255*detail::linearToSrgb(colors[kind][c]*shade)));
            image.pixels[(y*edge+x)*4+3]=255;
        }
    }
    return surface.finish(w,report,"eclipse texture budget","invalid eclipse texture");
}

void safeAppendPiece(detail::MeshStaging& staging,Mesh& target,const Mesh& source,const mat4& transform) {
    const Box b=transformed(source.bounds,transform);
    if(!finite(b.min)||!finite(b.max)||overlaps(b,play))
        fail(ErrorCode::Placement,"eclipse geometry intersects play keepout");
    staging.appendPiece(target,source,transform);
}
// XY plane, front facing +Z. Annuli and discs are opaque, not alpha billboards.
void ring(Mesh& m, vec3 center, float inner, float outer, unsigned segments, vec4 color) {
    const auto base=static_cast<std::uint32_t>(m.vertices.size());
    for(unsigned i=0;i<=segments;++i) {
        float a=2*pi*float(i)/float(segments), c=std::cos(a), s=std::sin(a);
        for(float radius:{inner,outer})
            m.vertices.push_back({center+vec3(c*radius,s*radius,0),{0,0,1},{c*.5f+.5f,s*.5f+.5f},color,{1,0,0,1}});
    }
    for(unsigned i=0;i<segments;++i) {
        unsigned a=base+2*i; for(auto j:{a,a+1,a+3,a,a+3,a+2})m.indices.push_back(j);
    }
}
void quad(Mesh& m, vec3 center, float halfWidth, float halfHeight, vec4 color) {
    auto base=static_cast<std::uint32_t>(m.vertices.size());
    for(auto uv:{vec2(0,0),vec2(1,0),vec2(1,1),vec2(0,1)})
        m.vertices.push_back({center+vec3((2*uv.x-1)*halfWidth,(2*uv.y-1)*halfHeight,0),
                              {0,0,1},uv,color,{1,0,0,1}});
    for(auto i:{0u,1u,2u,0u,2u,3u})m.indices.push_back(base+i);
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
void identities(CompiledEnvironment& out,const EclipseSanctuaryRecipe& r,const Limits& l) {
    Canonical recipe("proc2a-eclipse-recipe");recipe.u64(r.masterSeed);recipe.u8(static_cast<unsigned>(r.quality));recipe.number(r.floorY);
    out.report.recipeSha256=recipe.finish();out.report.recipeHash=shortHash(out.report.recipeSha256);
    Canonical modules("proc2a-eclipse-modules");modules.text("core");modules.u32(1);modules.text("botany");modules.u32(1);
    out.report.modulesSha256=modules.finish();out.report.moduleHash=shortHash(out.report.modulesSha256);
    Canonical budget("proc2a-eclipse-budget");
    for(auto n:{l.uniqueTriangles,l.expandedTriangles,l.instances,l.materials,l.textureBytes,l.transientBytes,l.nodes,l.edges,l.work})budget.u64(n);
    for(auto n:{l.textureEdge,l.animationChannels,l.dynamicInstances,l.drawCommands})budget.u32(n);
    out.report.budgetSha256=budget.finish();
    Canonical layout("proc2a-eclipse-layout");layout.box(out.layout.bounds);layout.u64(out.layout.keepouts.size());
    for(const auto& b:out.layout.keepouts)layout.box(b);
    layout.u64(out.layout.groundKeepouts.size());for(const auto& b:out.layout.groundKeepouts)layout.box(b);
    layout.u64(out.layout.anchors.size());for(const auto& a:out.layout.anchors){layout.u64(a.id);layout.vector(a.root);layout.box(a.reservation);}
    out.report.layoutSha256=layout.finish();out.report.layoutHash=shortHash(out.report.layoutSha256);
    Canonical output("proc2a-eclipse-output");detail::appendPreparedSceneV1(output,out.statics);detail::appendPreparedSceneV1(output,out.dynamics);
    out.report.outputSha256=output.finish();out.report.outputHash=shortHash(out.report.outputSha256);
    Canonical animation("proc2a-eclipse-animation");animation.u64(0);out.report.animationSha256=animation.finish();
}
} // namespace

std::expected<CompiledEnvironment,Error> compileEclipseSanctuary(
    const EclipseSanctuaryRecipe& r,const Limits& limits,const bool* cancelled) {
    try {
#if !MGFX_PROC2A_BOTANY
        fail(ErrorCode::MissingCapability,"eclipse sanctuary requires botany module");
#else
        if(static_cast<unsigned>(r.quality)>static_cast<unsigned>(Quality::High))
            fail(ErrorCode::InvalidRecipe,"invalid eclipse quality");
        if(!std::isfinite(r.floorY)||r.floorY< -10.f||r.floorY>10.f)
            fail(ErrorCode::InvalidRecipe,"invalid eclipse floor elevation");
        // Fixed upper bounds cover the entire composition including the two
        // plant prototypes and their baked copies. Check before allocating.
        constexpr std::uint64_t maxTriangles=8000, maxVertices=16000;
        if(limits.uniqueTriangles<maxTriangles||limits.expandedTriangles<maxTriangles||
           limits.instances<Count||limits.materials<Count||limits.drawCommands<Count||limits.textureEdge<128||
           limits.textureBytes<Count*87380ull)
            fail(ErrorCode::Budget,"eclipse scene preflight budget");
        const auto start=std::chrono::steady_clock::now();
        WorkBudget w{limits};w.cancelled=cancelled;w.spend();
        // Covers construction/growth, converted copies, validation and hashing.
        // plant(), stone() and sweep() separately charge their own scratch.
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
        // The top face is exactly y=0. Its metric UVs carry all floor detail.
        safeAppend(meshes[Deck],box({15,.12f,21}),glm::translate(mat4(1),vec3(0,-.06f,-2)));
        // Near-black architectural backing makes the eclipse legible independent
        // of the host sky. It is beyond the rear edge of the floating deck.
        quad(meshes[Void],{0,5,-20},15,10,vec4(1));
        const vec3 sun(0,6,-19.5f);
        // Three concentric opaque bands simulate a quiet luminous corona.
        ring(meshes[Pearl],sun,2.66f,2.83f,96,vec4(1));
        ring(meshes[Amber],sun,2.83f,3.07f,96,vec4(1));
        ring(meshes[Amber],sun,3.07f,3.36f,96,vec4(.37f,.34f,.30f,1));
        // A proper disc fan has no degenerate centre triangles.
        {
            auto& m=meshes[Void];const auto base=static_cast<std::uint32_t>(m.vertices.size());
            m.vertices.push_back({sun+vec3(0,0,.04f),{0,0,1},{.5f,.5f},vec4(.18f,.18f,.22f,1),{1,0,0,1}});
            for(unsigned i=0;i<=96;++i) {
                const float a=2*pi*float(i)/96.f;
                m.vertices.push_back({sun+vec3(2.66f*std::cos(a),2.66f*std::sin(a),.04f),
                                      {0,0,1},{.5f+.5f*std::cos(a),.5f+.5f*std::sin(a)},
                                      vec4(.18f,.18f,.22f,1),{1,0,0,1}});
            }
            for(unsigned i=0;i<96;++i)for(auto j:{base,base+1+i,base+2+i})m.indices.push_back(j);
        }
        // Fewer, wider and dimmer static stars reduce distant subpixel detail.
        // They sit on the backdrop plane, outside the solar silhouette.
        for(unsigned i=0;i<32;++i) {
            const float x=(unit(seed(r.masterSeed,"eclipse-star-x",i))*2-1)*14;
            const float y=-3+unit(seed(r.masterSeed,"eclipse-star-y",i))*17;
            if((x*x+(y-6)*(y-6))<12.5f)continue;
            const float size=.04f+.03f*unit(seed(r.masterSeed,"eclipse-star-size",i));
            quad(meshes[Pearl],{x,y,-19.94f},size,size,vec4(.22f,.24f,.28f,1));
        }
        // An incomplete tilted orbital ellipse sits between the corona and
        // backdrop. Its intentional gap makes the silhouette asymmetric; the
        // swept tube has capped ends and reuses the pearl surface.
        {
            std::array<vec3,49> points{};std::array<float,49> radii{};
            constexpr float tilt=.40f;
            for(unsigned i=0;i<points.size();++i) {
                const float a=.40f+4.95f*float(i)/float(points.size()-1);
                const float x=4.15f*std::cos(a),y=3.42f*std::sin(a);
                points[i]={sun.x+x*std::cos(tilt)-y*std::sin(tilt),
                           sun.y+x*std::sin(tilt)+y*std::cos(tilt),-19.70f};
                radii[i]=.026f;
            }
            auto orbit=sweep(points,radii,6,w);
            for(auto& v:orbit.vertices)v.color=vec4(.48f,.42f,.30f,1);
            safeAppend(meshes[Pearl],orbit,mat4(1));
        }
        // Curved ribs straddle the deck. Their lowest point is above the swept
        // headspace; their open ends make an observatory, not a timber room.
        for(float z:{-9.f,-2.f,5.f}) {
            std::array<vec3,25> points{};std::array<float,25> radii{};
            for(unsigned i=0;i<points.size();++i) {
                const float a=pi*float(i)/float(points.size()-1);
                points[i]={7.05f*std::cos(a),4.05f+4.0f*std::sin(a),z};radii[i]=.055f;
            }
            safeAppend(meshes[Rib],sweep(points,radii,6,w),mat4(1));
        }
        // One irregular mineral prototype is copied into a compact mesh; plants
        // use the library's fern and lotus geometry, grouped by surface.
        auto rock=stone(seed(r.masterSeed,"eclipse-mineral"),{2.15f,.85f,1.9f},r.quality,w);
        auto fern=plant(PlantKind::Fern,seed(r.masterSeed,"eclipse-fern"),r.quality,w);
        auto lotus=plant(PlantKind::Lotus,seed(r.masterSeed,"eclipse-lotus"),r.quality,w);
        for(float x:{-6.15f,6.15f}) for(float z:{-9.f,-2.f,5.f}) {
            const mat4 rockTransform=glm::translate(mat4(1),vec3(x,-.36f,z));
            safeAppend(meshes[Mineral],rock,rockTransform);
            const mat4 plantTransform=glm::translate(mat4(1),vec3(x,.08f,z));
            const Plant& p=(z==-2.f)?lotus:fern;
            if(!p.stem.indices.empty())safeAppend(meshes[Foliage],p.stem,plantTransform);
            if(!p.leaves.indices.empty())safeAppend(meshes[Foliage],p.leaves,plantTransform);
            if(!p.flowers.indices.empty())safeAppend(meshes[Flower],p.flowers,plantTransform);
        }
        // Mineral fragments float beyond the deck without intruding on play.
        for(unsigned i=0;i<6;++i) {
            const float x=(i&1)?9.1f:-9.1f,z=-10.f+float(i/2)*7.f;
            mat4 t=glm::translate(mat4(1),vec3(x,-1.0f-.23f*float(i%3),z));
            t=glm::rotate(t,.35f*float(i),vec3(0,1,0));t=glm::scale(t,vec3(.65f,.75f,.65f));
            safeAppend(meshes[Mineral],rock,t);
        }
        std::uint64_t vertices=0,triangles=0;
        bool first=true;
        for(auto& m:meshes) {
            // Bake elevation into drawable positions so bounds, identity and
            // adoption all describe the same world-space geometry.
            for(auto& v:m.vertices)v.position+=elevation;
            finish(m);validate(m);vertices+=m.vertices.size();triangles+=m.indices.size()/3;
            // A merged mesh AABB can span the play volume even when its
            // separate primitives do not. Each indexed triangle is checked
            // instead; its AABB is a conservative enclosure of the triangle.
            for(std::size_t i=0;i<m.indices.size();i+=3) {
                const vec3 a=m.vertices[m.indices[i]].position;
                const vec3 b=m.vertices[m.indices[i+1]].position;
                const vec3 c=m.vertices[m.indices[i+2]].position;
                const Box triangleBounds{glm::min(a,glm::min(b,c)),glm::max(a,glm::max(b,c))};
                if(overlaps(triangleBounds,worldPlay))
                    fail(ErrorCode::Placement,"eclipse triangle intersects play keepout");
            }
            if(first){out.layout.bounds=m.bounds;first=false;}
            else {out.layout.bounds.min=glm::min(out.layout.bounds.min,m.bounds.min);
                  out.layout.bounds.max=glm::max(out.layout.bounds.max,m.bounds.max);}
        }
        if(vertices>maxVertices||triangles>maxTriangles)fail(ErrorCode::Budget,"eclipse fixed geometry bound exceeded");
        w.enterPhase(Phase::Compile);
        for(unsigned i=0;i<Count;++i) {
            const std::string name="eclipse-surface-"+std::to_string(i);
            scene::MaterialDef material;material.name=name;material.unlit=true;material.metallicFactor=0;
            material.roughnessFactor=1;material.doubleSided=(i==Foliage||i==Flower);
            material.baseColor=static_cast<scene::TextureIndex>(out.statics.textures.size());
            scene::SceneObject object;object.name=name;object.mesh=static_cast<scene::MeshIndex>(out.statics.meshes.size());
            object.material=static_cast<scene::MaterialIndex>(out.statics.materials.size());object.castShadows=false;
            out.statics.textures.push_back(tile(i,r.masterSeed,w,out.report));
            out.statics.materials.push_back(std::move(material));
            out.statics.meshes.push_back(convert(std::move(meshes[i]),name));out.statics.objects.push_back(std::move(object));
        }
        if(scene::validateScene(out.statics).hasErrors())fail(ErrorCode::Geometry,"invalid eclipse scene");
        out.report.uniqueTriangles=out.report.expandedTriangles=triangles;
        out.report.instances=Count;out.report.materials=Count;
        out.report.work=w.work;out.report.transientBytes=w.allocationBytes;out.report.nodes=w.nodes;out.report.edges=w.edges;
        identities(out,r,limits);w.enterPhase(w.activePhase);out.report.phaseMs=w.phaseMs;
        out.report.compileMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        return out;
#endif
    } catch(const Failure& e) {return std::unexpected(e.error);}
      catch(const std::bad_alloc&) {return std::unexpected(Error{ErrorCode::Budget,"eclipse allocation failed"});}
}
} // namespace mgfx::proc2a
