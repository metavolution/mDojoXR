#include "mgfx/procedural2A/Geometry.h"
#include <algorithm>
#include <array>
#include <cmath>
namespace mgfx::proc2a {
namespace {
bool horizontalOverlap(const Box&a,const Box&b) {
    return a.min.x<b.max.x&&a.max.x>b.min.x&&a.min.z<b.max.z&&a.max.z>b.min.z;
}
float groundHeight(const Recipe&r,vec3 p) {
    float ramp=1;
    for(const auto&b:r.groundKeepouts) {
        const auto d=glm::max(glm::max(b.min-p,p-b.max),vec3(0));
        ramp=std::min(ramp,std::clamp(std::sqrt(d.x*d.x+d.z*d.z),0.f,1.f));
    }
    const float wave=std::sin(p.x*.25f)*std::cos(p.z*.21f);
    return r.floorY+ramp*.28f*wave*wave;
}
Mesh terrain(const Recipe&r,WorkBudget&w) {
    PhaseScope timing(w,Phase::Geometry);
    // Clip grid edges at host-owned floor boundaries. Whole cells are classified
    // before emitting geometry, so no hidden duplicate plane crosses the deck.
    std::vector<float> xs,zs;
    for(unsigned i=0;i<=24;++i)xs.push_back(-r.halfWidth+2*r.halfWidth*float(i)/24);
    for(unsigned i=0;i<=32;++i)zs.push_back(r.centerZ-r.halfDepth+2*r.halfDepth*float(i)/32);
    for(const auto&b:r.groundKeepouts) {
        for(float x:{b.min.x,b.max.x})if(x>-r.halfWidth&&x<r.halfWidth)xs.push_back(x);
        for(float z:{b.min.z,b.max.z})if(z>r.centerZ-r.halfDepth&&z<r.centerZ+r.halfDepth)zs.push_back(z);
    }
    auto order=[](auto&v){std::sort(v.begin(),v.end());v.erase(std::unique(v.begin(),v.end()),v.end());};order(xs);order(zs);
    const auto cellCount=(xs.size()-1)*(zs.size()-1);
    w.allocate(cellCount*(4*sizeof(Vertex)+6*sizeof(std::uint32_t)));
    Mesh out;out.vertices.reserve(cellCount*4);out.indices.reserve(cellCount*6);
    for(unsigned z=0;z+1<zs.size();++z)for(unsigned x=0;x+1<xs.size();++x) {
        w.spend();Box cell{{xs[x],r.floorY,zs[z]},{xs[x+1],r.floorY+.3f,zs[z+1]}};
        bool clear=true;
        for(const auto&b:r.groundKeepouts)if(horizontalOverlap(cell,b))clear=false;
        for(const auto&b:r.keepouts)if(overlaps(cell,b))clear=false;
        if(!clear)continue;
        const auto base=static_cast<unsigned>(out.vertices.size());
        for(auto p:{vec3(xs[x],0,zs[z]),vec3(xs[x],0,zs[z+1]),vec3(xs[x+1],0,zs[z+1]),vec3(xs[x+1],0,zs[z])}) {
            p.y=groundHeight(r,p);
            const float dx=(groundHeight(r,p+vec3(.01f,0,0))-groundHeight(r,p-vec3(.01f,0,0)))/.02f;
            const float dz=(groundHeight(r,p+vec3(0,0,.01f))-groundHeight(r,p-vec3(0,0,.01f)))/.02f;
            auto n=glm::normalize(vec3(-dx,1,-dz)),t=glm::normalize(vec3(1,dx,0));
            out.vertices.push_back({p,n,{p.x,p.z},vec4(.65f,.8f,.53f,1),vec4(t,-1)});
        }
        for(unsigned i:{0u,1u,2u,0u,2u,3u})out.indices.push_back(base+i);
    }
    finish(out);return out;
}
}
void composeForest(GeneratedWorld&g,WorkBudget&w) {
    const auto&r=g.recipe;
    auto ground=terrain(r,w);
    if(!ground.indices.empty()) {
        // Terrain is mandatory and shares the environment's instance allowance
        // with the light slice already composed by World. Optional package
        // saturation below cannot repair an over-budget mandatory scene.
        if(g.placements.size()>=w.limits.instances)
            fail(ErrorCode::Budget,"forest terrain instance budget");
        validate(ground);const auto triangles=ground.indices.size()/3;
        if(g.report.uniqueTriangles+triangles>w.limits.uniqueTriangles||g.report.expandedTriangles+triangles>w.limits.expandedTriangles)
            fail(ErrorCode::Budget,"forest terrain triangle budget");
        w.allocate(2*(sizeof(Prototype)+sizeof(Placement)));
        g.prototypes.push_back({40,Surface::Stone,std::move(ground)});
        g.placements.push_back({seed(r.masterSeed,"terrain"),40,mat4(1),vec4(1),false});
        g.report.uniqueTriangles+=triangles;g.report.expandedTriangles+=triangles;
    }
    // Complete immutable plant packages retain semantic IDs and prefix admission.
    // A tree can never publish its stem while silently dropping its foliage.
    bool saturated=false;
    auto package=[&](Id id,std::span<const Id> prototypes,vec3 root,float scale) {
        ++g.report.requestedFeatures;
        std::uint64_t triangles=0;
        for(Id prototype:prototypes) {
            auto p=std::find_if(g.prototypes.begin(),g.prototypes.end(),[&](const auto&p){return p.id==prototype;});
            if(p==g.prototypes.end())fail(ErrorCode::MissingCapability,"forest prototype missing");
            triangles+=p->mesh.indices.size()/3;
        }
        if(saturated||g.placements.size()+prototypes.size()>w.limits.instances||g.report.expandedTriangles+triangles>w.limits.expandedTriangles){saturated=true;g.report.saturated=true;return false;}
        auto transform=glm::scale(glm::translate(mat4(1),root),vec3(scale));
        for(Id prototype:prototypes) {
            const auto&p=*std::find_if(g.prototypes.begin(),g.prototypes.end(),[&](const auto&p){return p.id==prototype;});
            for(const auto&b:r.keepouts)if(overlaps(transformed(p.mesh.bounds,transform),b))fail(ErrorCode::Placement,"forest mesh intrudes into play envelope");
        }
        w.allocate(2*prototypes.size()*sizeof(Placement));
        for(Id prototype:prototypes)g.placements.push_back({seed(id,"part",prototype),prototype,transform,vec4(1),prototype==111});
        g.report.expandedTriangles+=triangles;++g.report.admittedFeatures;return true;
    };
    struct Habitat {Id id;vec3 root;float canopy;bool admitted=false;};
    std::vector<Habitat> habitats;w.allocate(24*(sizeof(Habitat)+2*sizeof(Anchor)));
    // Maximal macro reservations are independent of density and tier.
    for(unsigned i=0;i<24;++i) {
        Id id=seed(r.masterSeed,"forest-tree",i);float angle=float(i)*2.39996323f;
        float radius=5.5f+unit(seed(id,"radius"))*3.5f;
        vec3 root(std::sin(angle)*radius,0,std::cos(angle)*radius+r.centerZ);root.y=groundHeight(r,root);
        Box bounds{root+vec3(-2.2f,0,-2.2f),root+vec3(2.2f,4.8f,2.2f)};bool clear=true;
        for(const auto&b:r.keepouts)if(overlaps(bounds,b))clear=false;
        for(const auto&a:g.layout.anchors)if(overlaps(bounds,a.reservation))clear=false;
        if(bounds.min.x<-r.halfWidth||bounds.max.x>r.halfWidth||bounds.min.z<r.centerZ-r.halfDepth||bounds.max.z>r.centerZ+r.halfDepth)clear=false;
        if(!clear)continue;
        g.layout.anchors.push_back({id,root,bounds});habitats.push_back({id,root,2.2f,false});
    }
    constexpr std::array<Id,2> tree{100,101};constexpr std::array<Id,1> rock{12};
    for(auto&h:habitats) {
        if(unit(seed(h.id,"density"))>=r.density*.5f)continue;
        h.admitted=package(h.id,tree,h.root,2.3f);
        const auto stoneRoot=h.root+vec3(.75f,.18f,.7f);
        if(h.admitted)package(seed(h.id,"boulder"),rock,stoneRoot,1.4f);
    }
    // Bounded habitat grid: macro canopy and moisture first, understory second.
    std::array<float,16*16> shade{},moisture{};
    for(unsigned z=0;z<16;++z)for(unsigned x=0;x<16;++x) {
        auto p=vec3(-r.halfWidth+2*r.halfWidth*(float(x)+.5f)/16,0,r.centerZ-r.halfDepth+2*r.halfDepth*(float(z)+.5f)/16);
        float canopy=0;for(const auto&h:habitats)if(h.admitted){w.spend();const auto d=vec2(p.x-h.root.x,p.z-h.root.z);canopy=std::max(canopy,std::max(0.f,1-glm::length(d)/h.canopy));}
        shade[z*16+x]=canopy;moisture[z*16+x]=.5f+.25f*std::sin(p.x*.4f)*std::cos(p.z*.3f);
    }
    w.allocate(96*2*sizeof(Anchor));
    for(unsigned i=0;i<96;++i) {
        w.spend();Id id=seed(r.masterSeed,"understory",i);
        vec3 root((unit(seed(id,"x"))-.5f)*r.halfWidth*2,0,(unit(seed(id,"z"))-.5f)*r.halfDepth*2+r.centerZ);
        root.y=groundHeight(r,root);
        Box bounds{root+vec3(-.7f,0,-.7f),root+vec3(.7f,.8f,.7f)};bool clear=true;
        for(const auto&b:r.keepouts)if(overlaps(bounds,b))clear=false;
        for(const auto&a:g.layout.anchors)if(overlaps(bounds,a.reservation))clear=false;
        if(!clear)continue;
        // Reserve before filtering. New plants cannot move existing roots.
        g.layout.anchors.push_back({id,root,bounds});
        const unsigned x=std::min(15u,unsigned((root.x+r.halfWidth)/(r.halfWidth*2)*16));
        const unsigned z=std::min(15u,unsigned((root.z-r.centerZ+r.halfDepth)/(r.halfDepth*2)*16));
        const float density=std::clamp(r.density*r.botanyDensity*(.25f+.25f*moisture[z*16+x]),0.f,1.f);
        if(unit(seed(id,"density"))>=density)continue;
        // Stable species from a fixed trait seed; habitat changes tint only.
        const bool fern=unit(seed(id,"species"))<.6f;
        constexpr std::array<Id,2> frond{106,107};constexpr std::array<Id,3> flower{109,110,111};
        const auto before=g.placements.size();
        if(package(id,fern?std::span<const Id>(frond):std::span<const Id>(flower),root,.8f))
            for(auto j=before;j<g.placements.size();++j)g.placements[j].tint=vec4(vec3(1-.12f*shade[z*16+x]),1);
    }
}
} // namespace mgfx::proc2a
