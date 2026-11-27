#include "mgfx/procedural2A/Types.h"
#include "mgfx/procedural2A/Garden.h"
#include "mgfx/procedural2A/Geometry.h"
#include "mgfx/procedural2A/Patterns.h"
#include "RecipeValidation.h"
#include "GardenStones.h"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>

namespace mgfx::proc2a {
namespace {
void addPrototype(GeneratedWorld&g,Id id,Surface s,Mesh mesh,WorkBudget&w) {
    PhaseScope timing(w,Phase::Geometry);
    validate(mesh);w.spend(mesh.vertices.size()+mesh.indices.size());
    if(g.report.uniqueTriangles+mesh.indices.size()/3>w.limits.uniqueTriangles)fail(ErrorCode::Budget,"prototype triangle budget");
    g.report.uniqueTriangles+=mesh.indices.size()/3;
    w.allocate(2*sizeof(Prototype));
    g.prototypes.push_back({id,s,std::move(mesh)});
}
void place(GeneratedWorld&g,Id id,Id proto,mat4 x,WorkBudget&w,bool dynamic=false) {
    auto p=std::find_if(g.prototypes.begin(),g.prototypes.end(),[&](const auto&p){return p.id==proto;});
    if(p==g.prototypes.end())fail(ErrorCode::Geometry,"unknown prototype");
    if(g.placements.size()>=w.limits.instances||g.report.expandedTriangles+p->mesh.indices.size()/3>w.limits.expandedTriangles)
        fail(ErrorCode::Budget,"instance or expanded triangle budget");
    if(proto!=30)for(const auto&b:g.layout.keepouts)
        if(overlaps(transformed(p->mesh.bounds,x),b))fail(ErrorCode::Placement,"renderable object overlaps training keepout");
    w.allocate(2*sizeof(Placement));
    g.report.expandedTriangles+=p->mesh.indices.size()/3;
    g.placements.push_back({id,proto,x,vec4(1),dynamic});
}
}
std::expected<GeneratedWorld,Error> generate(const Recipe&r,const Limits&limits,const bool*cancelled) {
    try {
        const auto start=std::chrono::steady_clock::now();validate(r,limits);
        WorkBudget w{limits,0,0,0,cancelled};w.spend();
        w.allocate(64*1024+2*(r.keepouts.size()+r.groundKeepouts.size())*sizeof(Box));
        GeneratedWorld g;g.recipe=r;g.layout.keepouts=r.keepouts;g.layout.groundKeepouts=r.groundKeepouts;
        g.layout.bounds={{-r.halfWidth,r.floorY,r.centerZ-r.halfDepth},{r.halfWidth,r.floorY+r.height,r.centerZ+r.halfDepth}};g.report.recipeHash=recipeIdentity(r);
        for(const auto&c:capabilities())g.report.moduleHash=seed(g.report.moduleHash,c.id,c.available,c.version);
        auto proto=[&](Id id,Surface s,Mesh mesh){addPrototype(g,id,s,std::move(mesh),w);};
        auto cube=[&](Id id,Surface s,vec3 size){PhaseScope timing(w,Phase::Geometry);w.allocate(32*sizeof(Vertex)+64*sizeof(std::uint32_t));proto(id,s,box(size));};
        auto at=[&](Id id,Id p,vec3 pos){place(g,id,p,glm::translate(mat4(1),pos),w);};
        const float f=r.floorY,cz=r.centerZ;
        if(r.world!=WorldKind::Forest) {
            cube(1,Surface::Metal,{.20f,r.height,.24f});
            cube(2,Surface::Wood,{r.halfWidth*2,.18f,.28f});
            cube(3,Surface::Stone,{.18f,r.height,r.halfDepth*2});
            cube(4,Surface::Metal,{r.halfWidth*2,.16f,r.halfDepth*2});
            for(int side:{-1,1}) {
                at(seed(0,"wall",side+1),3,{float(side)*r.halfWidth,f+r.height*.5f,cz});
                for(unsigned bay=0;bay<5;++bay) {
                    float z=cz-r.halfDepth+float(bay)*(r.halfDepth*.5f);
                    at(seed(0,"pillar",unsigned(side+1)*8+bay),1,{float(side)*(r.halfWidth-.28f),f+r.height*.5f,z});
                }
            }
            for(unsigned bay=0;bay<5;++bay)at(seed(0,"beam",bay),2,{0,f+r.height-.25f,cz-r.halfDepth+float(bay)*r.halfDepth*.5f});
            at(seed(0,"ceiling"),4,{0,f+r.height+.08f,cz});
            // Rear wall has a physical central opening in hangar composition.
            cube(5,Surface::Stone,{r.world==WorldKind::Hangar?r.halfWidth*.65f:r.halfWidth*2,r.height,.16f});
            if(r.world==WorldKind::Hangar)for(int side:{-1,1})at(seed(0,"rear",side+1),5,{float(side)*r.halfWidth*.68f,f+r.height*.5f,cz-r.halfDepth});
            else at(seed(0,"rear"),5,{0,f+r.height*.5f,cz-r.halfDepth});
            const float ornaments=std::clamp(r.density*r.ornamentDensity,0.f,2.f);
            bool panelBuilt=false;
            for(int side:{-1,1})for(unsigned bay=0;bay<3;++bay) {
                Id id=seed(r.masterSeed,"panel",unsigned(side+1)*8+bay);
                if(!r.coreOnly && unit(seed(id,"density"))>=ornaments*.5f)continue;
                ++g.report.requestedFeatures;
                if(!panelBuilt) {
                    w.allocate(32*sizeof(Vertex)+64*sizeof(std::uint32_t));
                    auto panel=box({.03f,2.3f,3});
                    if(r.pattern!=Pattern::Hex && r.pattern!=Pattern::Cells) {
                        // Finite chart on the visible X faces: Y and Z in metres
                        // define one whole graph, rather than a tiling texture.
                        for(auto&v:panel.vertices)if(std::abs(v.normal.x)>.9f)
                            v.uv={v.position.y/2.3f+.5f,v.position.z/3+.5f};
                    }
                    proto(6,Surface::Hex,std::move(panel));panelBuilt=true;
                }
                at(id,6,{float(side)*(r.halfWidth-.13f),f+2.4f,cz-6+float(bay)*5});
                ++g.report.admittedFeatures;
            }
            if(r.representation!=Representation::Texture) {
                PatternGraph graph;
                switch(r.pattern) {
#if MGFX_PROC2A_HEX
                case Pattern::Hex: graph=hexGraph({2.4f,2.1f},.24f,w);break;
#endif
#if MGFX_PROC2A_BRANCH
                case Pattern::Branch: graph=branching(seed(r.masterSeed,"wall-pattern"),3,2.1f,w);break;
#endif
#if MGFX_PROC2A_CIRCUIT
                case Pattern::Circuit: {auto result=route({},w);if(!result)fail(result.error().code,result.error().message);graph=std::move(*result);break;}
#endif
#if MGFX_PROC2A_MYCELIUM
                case Pattern::Mycelium: graph=mycelium(seed(r.masterSeed,"wall-pattern"),48,w);break;
#endif
                default:fail(ErrorCode::MissingCapability,"pattern generator unavailable");
                }
                if(r.representation!=Representation::Texture) {
                    proto(7,Surface::Light,graphMesh(graph,r.representation,r.quality==Quality::Low?4:6,w));
                    mat4 x=glm::translate(mat4(1),vec3(r.world==WorldKind::Hangar?-r.halfWidth*.68f-1.f:0.f,f+1,cz-r.halfDepth+.12f));place(g,seed(0,"pattern"),7,x,w);
                }
            }
        }
        if(r.world!=WorldKind::Forest && !r.groundKeepouts.empty()) {
            // Fill only the peripheral ground not owned by the host deck. Grid
            // splits coincide with exclusion boundaries, so no coplanar overlap.
            std::vector<float> xs{-r.halfWidth,r.halfWidth},zs{cz-r.halfDepth,cz+r.halfDepth};
            for(const auto&b:r.groundKeepouts) {
                for(float x:{b.min.x,b.max.x})if(x>-r.halfWidth&&x<r.halfWidth)xs.push_back(x);
                for(float z:{b.min.z,b.max.z})if(z>cz-r.halfDepth&&z<cz+r.halfDepth)zs.push_back(z);
            }
            auto sorted=[](auto&v){std::sort(v.begin(),v.end());v.erase(std::unique(v.begin(),v.end()),v.end());};sorted(xs);sorted(zs);
            for(unsigned x=0;x+1<xs.size();++x)for(unsigned z=0;z+1<zs.size();++z) {
                bool excluded=false;for(const auto&b:r.groundKeepouts)
                    if(xs[x]<b.max.x&&xs[x+1]>b.min.x&&zs[z]<b.max.z&&zs[z+1]>b.min.z)excluded=true;
                if(excluded)continue;
                const Id id=1000+x*256+z;
                cube(id,Surface::Stone,{xs[x+1]-xs[x],.08f,zs[z+1]-zs[z]});
                at(seed(r.masterSeed,"peripheral-ground",id),id,{(xs[x]+xs[x+1])*.5f,f-.04f,(zs[z]+zs[z+1])*.5f});
            }
        }
        // Separate constant/breathing light geometry in both control and D1.
        cube(20,Surface::Light,{.045f,1.8f,.045f});
        for(unsigned i=0;i<4;++i) {
            Id id=seed(r.masterSeed,"light",i);
            vec3 pos((i%2?1.f:-1.f)*(r.halfWidth-.35f),f+2.5f,cz+(i/2?-5.f:5.f));
            place(g,id,20,glm::translate(mat4(1),pos),w,true);
        }
        if(r.breathe)g.animation.push_back({seed(r.masterSeed,"breath"),11,unit(seed(r.masterSeed,"phase"))*6.283185307,.65f,1});
        if(r.starfield) {
#if MGFX_PROC2A_STARFIELD
            proto(30,Surface::Light,starfield(seed(r.masterSeed,"stars"),r.quality==Quality::Low?96:256,w));
            at(seed(0,"star-dome"),30,{0,f+1,cz});
#endif
        }
        // Stable maximal reservations are determined before density filtering.
        // Separate domain seeds prevent appearance changes from moving roots.
        auto ensurePlant=[&](unsigned species) {
            if(std::any_of(g.prototypes.begin(),g.prototypes.end(),[&](const auto&p){return p.id>=100+species*3&&p.id<=102+species*3;}))return;
#if MGFX_PROC2A_BOTANY
            auto p=plant(static_cast<PlantKind>(species),seed(r.masterSeed,"plant-prototype",species),r.quality,w);
            if(!p.stem.indices.empty())proto(100+species*3,Surface::Wood,std::move(p.stem));
            if(!p.leaves.indices.empty())proto(101+species*3,Surface::Leaf,std::move(p.leaves));
            if(!p.flowers.indices.empty())proto(102+species*3,Surface::Flower,std::move(p.flowers));
#endif
        };
        bool supportsBuilt=false;
        auto ensureSupports=[&] {
            if(supportsBuilt)return;
            cube(10,Surface::Stone,{1.55f,.22f,1.55f});
            cube(11,Surface::Sand,{1.38f,.035f,1.38f});
            // One finite sand chart per garden bed; motif wavelength is metric.
            for(auto&v:g.prototypes.back().mesh.vertices)if(std::abs(v.normal.y)>.9f)v.uv/=1.38f;
            proto(12,Surface::Stone,stone(seed(r.masterSeed,"garden-stone"),{.65f,.45f,.52f},r.quality,w));supportsBuilt=true;
        };
        bool saturated=false;
        if(r.world==WorldKind::Forest) {
#if MGFX_PROC2A_FOREST
            ensureSupports();for(unsigned species=0;species<4;++species)ensurePlant(species);
            composeForest(g,w);
#endif
        } else if(!r.coreOnly)for(unsigned i=0;i<16;++i) {
            const Id id=seed(r.masterSeed,"garden-anchor",i);
            vec3 root((i%2?1.f:-1.f)*(r.halfWidth-1.2f),f+.25f,cz-7+float(i/2)*2);
            Box reservation{root+vec3(-.9f,-.25f,-.9f),root+vec3(.9f,2.7f,.9f)};
            bool clear=true;for(const auto&b:r.keepouts)if(overlaps(reservation,b))clear=false;
            for(const auto&a:g.layout.anchors)if(overlaps(reservation,a.reservation))clear=false;
            if(!clear)continue;
            w.allocate(2*sizeof(Anchor));g.layout.anchors.push_back({id,root,reservation});
            const float density=std::clamp(r.density*r.botanyDensity,0.f,2.f);
            if(unit(seed(id,"density"))>=density*.5f)continue;
            ++g.report.requestedFeatures;
            const unsigned species=i%4;const bool botanical=r.botany;
            ensureSupports();if(botanical)ensurePlant(species);
            std::uint64_t triangles=0,instances=3;
            for(auto&p:g.prototypes)if(p.id==10||p.id==11||p.id==12||(botanical&&p.id>=100+species*3&&p.id<=102+species*3)){
                triangles+=p.mesh.indices.size()/3;if(p.id>=100)++instances;
            }
            if(saturated||g.report.expandedTriangles+triangles>limits.expandedTriangles||g.placements.size()+instances>limits.instances) {saturated=true;continue;}
            ++g.report.admittedFeatures;
            at(seed(id,"planter"),10,root-vec3(0,.14f,0));at(seed(id,"sand"),11,root-vec3(0,.015f,0));
            at(seed(id,"rock"),12,root+vec3(.42f,.23f,-.35f));
            if(botanical)for(auto&p:g.prototypes)if(p.id>=100+species*3&&p.id<=102+species*3) {
                mat4 transform=glm::rotate(glm::translate(mat4(1),root),unit(seed(id,"orientation"))*6.2831853f,vec3(0,1,0));
                place(g,seed(id,"plant-part",p.id),p.id,transform,w,p.surface==Surface::Flower);
            }
        }
        for(const auto&a:g.layout.anchors){g.report.layoutHash=mix(g.report.layoutHash^a.id);
            for(float v:{a.root.x,a.root.y,a.root.z})g.report.layoutHash=mix(g.report.layoutHash^std::bit_cast<std::uint32_t>(v==0?0.f:v));}
        g.report.saturated=g.report.saturated||saturated;g.report.instances=g.placements.size();
        g.report.nodes=w.nodes;g.report.edges=w.edges;g.report.work=w.work;
        // Only demanded prototypes contribute to the published unique count.
        std::erase_if(g.prototypes,[&](const auto&p){return std::none_of(g.placements.begin(),g.placements.end(),[&](const auto&i){return i.prototype==p.id;});});
        g.report.uniqueTriangles=0;for(const auto&p:g.prototypes)g.report.uniqueTriangles+=p.mesh.indices.size()/3;
        // Optional composers must obey the same final publication boundary as
        // the built-in layout, even when they insert their own terrain/package.
        if(g.report.instances>limits.instances||g.report.uniqueTriangles>limits.uniqueTriangles||
           g.report.expandedTriangles>limits.expandedTriangles)
            fail(ErrorCode::Budget,"compiled world geometry budget");
        g.report.transientBytes=w.allocationBytes;
        w.enterPhase(w.activePhase);g.report.phaseMs=w.phaseMs;
        g.report.generationMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        return g;
    }catch(const Failure&e){return std::unexpected(e.error);}
}

std::expected<GeneratedWorld,Error> generateGarden(
    const Recipe& r, std::span<const GardenSlot> slots, const Limits& limits,
    const bool* cancelled) {
    try {
        detail::validateRecipeStructure(r,limits);
        if(slots.empty() || slots.size()>32 || r.world!=WorldKind::Garden ||
           r.coreOnly || !r.botany || r.breathe || r.starfield || r.reactionDiffusion ||
           r.density!=1 || r.botanyDensity!=1)
            fail(ErrorCode::InvalidRecipe,"garden requires 1..32 static botanical slots");
        if(!MGFX_PROC2A_BOTANY)fail(ErrorCode::MissingCapability,"botany module required");
        if(!MGFX_PROC2A_BRANCH && std::any_of(slots.begin(),slots.end(),
            [](const GardenSlot& slot){return slot.species==PlantKind::Bonsai;}))
            fail(ErrorCode::MissingCapability,"bonsai requires branch module");
        const auto start=std::chrono::steady_clock::now();
        WorkBudget w{limits,0,0,0,cancelled};w.spend();
        w.allocate(64*1024+2*(r.keepouts.size()+r.groundKeepouts.size())*sizeof(Box));
        GeneratedWorld g;g.recipe=r;g.layout.keepouts=r.keepouts;
        g.layout.groundKeepouts=r.groundKeepouts;
        g.layout.bounds={{-r.halfWidth,r.floorY,r.centerZ-r.halfDepth},
                         {r.halfWidth,r.floorY+r.height,r.centerZ+r.halfDepth}};
        g.report.recipeHash=recipeIdentity(r);
        for(const auto& c:capabilities())g.report.moduleHash=seed(g.report.moduleHash,c.id,c.available,c.version);
        const auto contains=[](const Box& outer,const Box& inner) {
            return glm::all(glm::lessThanEqual(outer.min,inner.min)) &&
                   glm::all(glm::greaterThanEqual(outer.max,inner.max));
        };
        for(const auto& slot:slots) {
            w.spend();
            if(!slot.id || !finite(slot.root) || !finite(slot.reservation.min) ||
               !finite(slot.reservation.max) ||
               glm::any(glm::greaterThanEqual(slot.reservation.min,slot.reservation.max)) ||
               glm::any(glm::lessThan(slot.root,slot.reservation.min)) ||
               glm::any(glm::greaterThan(slot.root,slot.reservation.max)) ||
               !contains(g.layout.bounds,slot.reservation) ||
               static_cast<unsigned>(slot.species)>static_cast<unsigned>(PlantKind::FlowerCluster) ||
               static_cast<unsigned>(slot.stoneStyle)>static_cast<unsigned>(GardenStoneStyle::Varied))
                fail(ErrorCode::Placement,"invalid garden reservation");
            for(const auto& a:g.layout.anchors)
                if(a.id==slot.id || overlaps(a.reservation,slot.reservation))
                    fail(ErrorCode::Placement,"duplicate or overlapping garden slots");
            for(const auto& b:r.keepouts)if(overlaps(b,slot.reservation))
                fail(ErrorCode::Placement,"garden reservation overlaps play volume");
            w.allocate(2*sizeof(Anchor));
            g.layout.anchors.push_back({slot.id,slot.root,slot.reservation});
        }
        const auto prototype=[&](Id id,Surface surface,Mesh mesh) {
            addPrototype(g,id,surface,std::move(mesh),w);
        };
        // Same dimensions, seeds and surface families as the accepted 2A beds.
        w.allocate(64*sizeof(Vertex)+128*sizeof(std::uint32_t));
        prototype(10,Surface::Stone,box({1.55f,.22f,1.55f}));
        auto sand=box({1.38f,.035f,1.38f});
        for(auto& v:sand.vertices)if(std::abs(v.normal.y)>.9f)v.uv/=1.38f;
        prototype(11,Surface::Sand,std::move(sand));
        prototype(12,Surface::Stone,stone(seed(r.masterSeed,"garden-stone"),{.65f,.45f,.52f},r.quality,w));
        for(const auto& slot:slots) {
            const unsigned species=static_cast<unsigned>(slot.species);
            const Id base=100+species*3;
            if(std::none_of(g.prototypes.begin(),g.prototypes.end(),[&](const auto& p){return p.id>=base&&p.id<=base+2;})) {
#if MGFX_PROC2A_BOTANY
                auto p=plant(slot.species,seed(r.masterSeed,"plant-prototype",species),r.quality,w);
                if(!p.stem.indices.empty())prototype(base,Surface::Wood,std::move(p.stem));
                if(!p.leaves.indices.empty())prototype(base+1,Surface::Leaf,std::move(p.leaves));
                if(!p.flowers.indices.empty())prototype(base+2,Surface::Flower,std::move(p.flowers));
#endif
            }
            ++g.report.requestedFeatures;
            const float yaw=unit(seed(slot.id,"orientation"))*6.2831853f;
            for(const auto& p:g.prototypes) {
                if(p.id!=10&&p.id!=11&&p.id!=12&&!(p.id>=base&&p.id<=base+2))continue;
                vec3 offset(0);
                if(p.id==10)offset={0,-.14f,0};
                if(p.id==11)offset={0,-.015f,0};
                if(p.id==12)offset={.42f,.23f,-.35f};
                mat4 transform=glm::translate(mat4(1),slot.root+offset);
                if(p.id>=base)transform=glm::rotate(transform,yaw,vec3(0,1,0));
                detail::GardenStoneGroup group;
                group.count=1;group.transforms[0]=transform;
                if(p.id==12 && slot.stoneStyle==GardenStoneStyle::Varied) {
                    const auto stem=std::find_if(g.prototypes.begin(),g.prototypes.end(),
                        [&](const auto& prototype){return prototype.id==base;});
                    if(stem==g.prototypes.end())fail(ErrorCode::Geometry,"garden plant stem missing");
                    group=detail::gardenStones(slot.id,p.mesh,stem->mesh,yaw,w);
                    for(unsigned i=0;i<group.count;++i)
                        group.transforms[i]=glm::translate(mat4(1),slot.root)*group.transforms[i];
                }
                for(unsigned instance=0;instance<group.count;++instance) {
                    transform=group.transforms[instance];
                    // An AABB rotated as a box can be much larger than the actual
                    // plant. Bound the drawable vertices after transformation.
                    w.spend(p.mesh.indices.size());
                    Box drawableBounds{};
                    bool first=true;
                    struct CachedPoint { std::uint32_t index{}; vec3 point{}; bool valid=false; };
                    // Adjacent triangles reuse indices; the cache belongs only to this transform.
                    std::array<CachedPoint,4> points{};
                    for(const auto index:p.mesh.indices) {
                        auto& cached=points[index&3u];
                        if(!cached.valid || cached.index!=index) {
                            cached.index=index;
                            cached.point=vec3(transform*vec4(p.mesh.vertices[index].position,1));
                            cached.valid=true;
                        }
                        const vec3 point=cached.point;
                        if(!finite(point))fail(ErrorCode::Geometry,"nonfinite garden geometry");
                        if(first){drawableBounds={point,point};first=false;}
                        else {drawableBounds.min=glm::min(drawableBounds.min,point);
                              drawableBounds.max=glm::max(drawableBounds.max,point);}
                    }
                    if(first || !contains(slot.reservation,drawableBounds))
                        fail(ErrorCode::Placement,"garden geometry exceeds its reserved bay");
                    const Id placementId=p.id==12 && slot.stoneStyle==GardenStoneStyle::Varied
                        ?seed(slot.id,"garden-varied-stone",instance)
                        :seed(slot.id,"garden-part",p.id);
                    w.spend(g.placements.size()+1);
                    if(!placementId || std::any_of(g.placements.begin(),g.placements.end(),
                        [&](const auto& placement){return placement.id==placementId;}))
                        fail(ErrorCode::Placement,"duplicate garden placement ID");
                    place(g,placementId,p.id,transform,w);
                }
            }
            ++g.report.admittedFeatures;
        }
        for(const auto& slot:slots) {
            g.report.layoutHash=mix(g.report.layoutHash^slot.id);
            g.report.layoutHash=mix(g.report.layoutHash^static_cast<Id>(slot.species));
            if(slot.stoneStyle==GardenStoneStyle::Varied)
                g.report.layoutHash=seed(g.report.layoutHash,"garden-varied-stones-v1");
            for(float v:{slot.root.x,slot.root.y,slot.root.z,
                         slot.reservation.min.x,slot.reservation.min.y,slot.reservation.min.z,
                         slot.reservation.max.x,slot.reservation.max.y,slot.reservation.max.z})
                g.report.layoutHash=mix(g.report.layoutHash^std::bit_cast<std::uint32_t>(v==0?0.f:v));
        }
        g.report.instances=g.placements.size();g.report.work=w.work;
        g.report.nodes=w.nodes;g.report.edges=w.edges;g.report.transientBytes=w.allocationBytes;
        w.enterPhase(w.activePhase);g.report.phaseMs=w.phaseMs;
        g.report.generationMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        return g;
    }catch(const Failure& e){return std::unexpected(e.error);}
}
} // namespace mgfx::proc2a
