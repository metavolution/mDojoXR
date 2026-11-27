#include "mgfx/procedural2A/SceneCompiler.h"
#include "mgfx/procedural2A/Geometry.h"
#include "mgfx/procedural2A/Patterns.h"
#include "mgfx/scene/TexturePayload.h"
#include <cmath>
#include <algorithm>
#include <iostream>
#include <limits>
#include <stdexcept>
using namespace mgfx::proc2a;
void check(bool v,const char*s){if(!v)throw std::runtime_error(s);}
int main(){try {
    Recipe r;r.coreOnly=true;r.botany=false;
#if !MGFX_PROC2A_HEX
    auto missing=compile(r,limitsFor(r.quality));
    check(!missing&&missing.error().code==ErrorCode::MissingCapability,"disabled hex must fail before generation");
    std::cout<<"Disabled required module rejects recipe\n";return 0;
#endif
    auto a=compile(r,limitsFor(r.quality));check(bool(a),a?"":a.error().message.c_str());
    auto b=compile(r,limitsFor(r.quality));check(bool(b),"repeat failed");
    check(a->report.outputHash==b->report.outputHash,"deterministic output");
    check(a->report.outputSha256.size()==64&&a->report.outputSha256==b->report.outputSha256,"canonical output identity");
    std::cout<<"core-output="<<a->report.outputSha256<<" layout="<<a->report.layoutSha256<<'\n';
    auto otherLimits=limitsFor(r.quality);--otherLimits.work;
    auto policy=compile(r,otherLimits);check(bool(policy),"alternate valid budget");
    check(policy->report.outputSha256==a->report.outputSha256&&policy->report.budgetSha256!=a->report.budgetSha256,"separate output/budget identity");
#if MGFX_PROC2A_ANIMATION
    r.breathe=true;r.name="room03a-zen-breathe-v1";auto animated=compile(r,limitsFor(r.quality));
    check(bool(animated)&&animated->report.outputSha256==a->report.outputSha256,"D1 geometry/material parity");
    check(animated->report.animationSha256!=a->report.animationSha256&&animated->report.recipeSha256!=a->report.recipeSha256,"D1 independent animation identity");
    r.breathe=false;r.name="room03a-zen-v1";
#endif
    for(auto&t:a->statics.textures)check(mgfx::scene::validateTexturePayload(*t.preparedPayload).ok,"payload");
    r.density=std::numeric_limits<float>::quiet_NaN();check(!compile(r,limitsFor(r.quality)),"NaN rejected");r.density=1;
    auto l=limitsFor(r.quality);l.uniqueTriangles=1;check(!compile(r,l),"budget rejected");
    l=limitsFor(r.quality);l.transientBytes=128;auto memory=compile(r,l);check(!memory&&memory.error().code==ErrorCode::Budget,"allocation rejected before scene publication");
    r.keepouts={{{-20,-20,-20},{20,20,20}}};auto intrusion=compile(r,limitsFor(r.quality));check(!intrusion&&intrusion.error().code==ErrorCode::Placement,"whole geometry keepout");
    r.keepouts={{{-3,0,-6},{3,3.5f,3}}};
    bool cancel=true;check(!compile(r,limitsFor(r.quality),&cancel),"cancel rejected");
    WorkBudget w{limitsFor(Quality::High)};
    validate(box({1,2,3}));validate(leaf(.4f,.2f));
    validate(stone(5,{.65f,.45f,.52f},Quality::High,w));
    std::vector<vec3> points{{0,0,0},{0,1,0},{.2f,2,0}};std::vector<float> radii{.1f,.08f,.04f};validate(sweep(points,radii,6,w));
#if MGFX_PROC2A_BRANCH
    auto g=branching(42,3,1.5f,w);validate(g,true);validate(graphMesh(g,Representation::Tube,6,w));validate(graphMesh(g,Representation::Ribbon,4,w));
    auto growth=colonize(3,24,12,w);validate(growth,true);
    r.pattern=Pattern::Branch;auto branchScene=compile(r,limitsFor(r.quality));check(bool(branchScene),branchScene?"":branchScene.error().message.c_str());
    check(branchScene->report.outputSha256!=a->report.outputSha256,"branch texture representation is visible in output");r.pattern=Pattern::Hex;
#endif
#if MGFX_PROC2A_CIRCUIT
    auto path=route({},w);check(bool(path),"circuit");validate(*path,true);
    CircuitRequest blocked;blocked.blocked.assign(24*24,true);check(!route(blocked,w),"blocked circuit");
    r.pattern=Pattern::Circuit;r.representation=Representation::Ribbon;auto circuitScene=compile(r,limitsFor(r.quality));check(bool(circuitScene),circuitScene?"":circuitScene.error().message.c_str());r.pattern=Pattern::Hex;r.representation=Representation::Texture;
#endif
#if MGFX_PROC2A_MYCELIUM
    {WorkBudget budget{limitsFor(Quality::High)};auto network=mycelium(4,32,budget);validate(network);validate(graphMesh(network,Representation::Ribbon,4,budget));}
    r.pattern=Pattern::Mycelium;{auto c=compile(r,limitsFor(r.quality));check(bool(c),c?"":c.error().message.c_str());}r.pattern=Pattern::Hex;
#endif
#if MGFX_PROC2A_CELLS
    {WorkBudget budget{limitsFor(Quality::High)};auto f=cells(1,32,8,budget);for(unsigned i=0;i<32;++i){check(std::abs(f.values[i*32]-f.values[i*32+31])<1e-5f,"periodic cell X edge");check(std::abs(f.values[i]-f.values[31*32+i])<1e-5f,"periodic cell Y edge");}}
#endif
#if MGFX_PROC2A_REACTION_DIFFUSION
    r.reactionDiffusion=true;{auto c=compile(r,limitsFor(r.quality));check(bool(c),c?"":c.error().message.c_str());}r.reactionDiffusion=false;
#endif
#if MGFX_PROC2A_STARFIELD
    {auto host=r;host.world=WorldKind::Hangar;host.starfield=true;host.halfWidth=9;host.halfDepth=14;host.height=7;host.groundKeepouts={{{-7.5f,-.1f,-12.5f},{7.5f,.1f,8.5f}}};auto c=compile(host,limitsFor(host.quality));check(bool(c),c?"":c.error().message.c_str());}
#endif
#if MGFX_PROC2A_FOREST && MGFX_PROC2A_BOTANY && MGFX_PROC2A_BRANCH
    {auto host=r;host.coreOnly=false;host.botany=true;host.world=WorldKind::Forest;host.halfWidth=12;host.halfDepth=16;host.groundKeepouts={{{-7.5f,-.1f,-12.5f},{7.5f,.1f,8.5f}}};auto c=compile(host,limitsFor(host.quality));check(bool(c),c?"":c.error().message.c_str());}
    {
        auto host=r;host.coreOnly=false;host.botany=true;host.world=WorldKind::Forest;
        host.halfWidth=12;host.halfDepth=16;
        host.groundKeepouts={{{-7.5f,-.1f,-12.5f},{7.5f,.1f,8.5f}}};
        auto cap=limitsFor(host.quality);cap.instances=4; // Mandatory lights already fill the allowance.
        auto rejected=compile(host,cap);
        check(!rejected&&rejected.error().code==ErrorCode::Budget,
              "forest mandatory terrain must not exceed the instance cap");
        cap.instances=5;
        auto boundary=compile(host,cap);
        check(bool(boundary),boundary?"":boundary.error().message.c_str());
        check(boundary->report.instances==5&&boundary->report.saturated&&boundary->report.admittedFeatures==0,
              "forest exact mandatory capacity saturates optional packages");
    }
#endif
#if MGFX_PROC2A_BOTANY && MGFX_PROC2A_BRANCH
    r.coreOnly=false;r.botany=true;
    for(auto q:{Quality::Low,Quality::Med,Quality::High}) {
        r.quality=q;auto c=compile(r,limitsFor(q));check(bool(c),c?"":c.error().message.c_str());
        std::cout<<"quality="<<int(q)<<" triangles="<<c->report.uniqueTriangles<<" expanded="<<c->report.expandedTriangles<<" instances="<<c->report.instances<<" bytes="<<c->report.textureBytes<<'\n';
    }
    for(auto q:{Quality::Low,Quality::Med,Quality::High})for(float density:{0.f,.4f,1.f,1.6f,2.f}) {
        r.quality=q;r.density=density;auto result=generate(r,limitsFor(q));check(bool(result),result?"":result.error().message.c_str());
        for(const auto&p:result->placements) {
            const auto prototype=std::find_if(result->prototypes.begin(),result->prototypes.end(),[&](const auto&v){return v.id==p.prototype;});
            check(prototype!=result->prototypes.end(),"placement prototype exists");
            for(const auto&b:r.keepouts)check(!overlaps(transformed(prototype->mesh.bounds,p.transform),b),"all referenced geometry clears keepouts");
        }
    }
    r.density=2;r.quality=Quality::High;
    auto constrained=limitsFor(r.quality);constrained.instances=40;
    auto saturated=generate(r,constrained);check(bool(saturated)&&saturated->report.saturated,"optional feature prefix saturation preserves mandatory scene");
    r.density=0;auto emptyGarden=generate(r,limitsFor(r.quality));check(bool(emptyGarden),"zero density");
    for(const auto&p:emptyGarden->prototypes)check(p.id<100||p.id>111,"no unrequested plant prototypes");
    r.quality=Quality::High;r.density=.4f;auto low=generate(r,limitsFor(r.quality));r.density=1.6f;auto high=generate(r,limitsFor(r.quality));
    check(bool(low)&&bool(high),"density generation");
    for(const auto&p:low->placements){bool found=false;for(const auto&h:high->placements)if(p.id==h.id){found=true;check(p.transform==h.transform,"stable density transforms");}check(found,"density monotonic");}
#endif
#if MGFX_PROC2A_ANIMATION
    AnimationChannel c;auto x=evaluate(c,1.25),y=evaluate(c,1.25+c.period*1000);check(std::abs(x.emission-y.emission)<1e-5f,"periodic animation");
#endif
    check(seed(1,"a",4)==seed(1,"a",4)&&seed(1,"a",4)!=seed(1,"b",4),"seed domains");
    std::cout<<"Procedural 2A contracts passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}catch(const Failure&e){std::cerr<<e.error.message<<'\n';return 1;}}
