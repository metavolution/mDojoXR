#include "mgfx/procedural2A/Types.h"
#include "RecipeValidation.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <numeric>

namespace mgfx::proc2a {
[[noreturn]] void fail(ErrorCode c,std::string_view s) { throw Failure{{c,std::string(s)}}; }
Id mix(Id x) noexcept {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}
Id seed(Id root,std::string_view domain,Id object,std::uint32_t revision) noexcept {
    // FNV-1a UTF-8 bytes followed by versioned integer domains. No std::hash.
    Id h=14695981039346656037ull;
    for (unsigned char c:domain) { h^=c; h*=1099511628211ull; }
    return mix(mix(root)^mix(h)^mix(object)^mix(revision));
}
float unit(Id x) noexcept { return static_cast<float>(x>>40)*(1.0f/16777216.0f); }
bool finite(vec3 v) noexcept { return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z); }
std::span<const Capability> capabilities() {
    static constexpr std::array table{
        Capability{"core",1,true}, Capability{"hex",1,MGFX_PROC2A_HEX},
        Capability{"branch",1,MGFX_PROC2A_BRANCH}, Capability{"circuit",1,MGFX_PROC2A_CIRCUIT},
        Capability{"botany",1,MGFX_PROC2A_BOTANY}, Capability{"animation",1,MGFX_PROC2A_ANIMATION},
        Capability{"mycelium",1,MGFX_PROC2A_MYCELIUM}, Capability{"cells",1,MGFX_PROC2A_CELLS},
        Capability{"reaction-diffusion",1,MGFX_PROC2A_REACTION_DIFFUSION},
        Capability{"forest",1,MGFX_PROC2A_FOREST}, Capability{"starfield",1,MGFX_PROC2A_STARFIELD}};
    return table;
}
Limits limitsFor(Quality q) {
    Limits l;
    if(q==Quality::Low) l={8000,24000,192,8,2*1024*1024,32*1024*1024,1024,2048,2'000'000,128,4,32,64};
    else if(q==Quality::Med) l={16000,48000,384,12,4*1024*1024,64*1024*1024,4096,8192,4'000'000,256,8,64,96};
    return l;
}
void WorkBudget::spend(std::uint64_t n) {
    if(cancelled&&*cancelled) fail(ErrorCode::Cancelled,"generation cancelled");
    if(work>limits.work||n>limits.work-work) fail(ErrorCode::Budget,"generation work limit");
    work+=n;
}
void WorkBudget::graph(std::size_t n,std::size_t e) {
    if(nodes>limits.nodes||edges>limits.edges||n>limits.nodes-nodes||e>limits.edges-edges) fail(ErrorCode::Budget,"graph budget");
    nodes+=n; edges+=e;
}
void WorkBudget::allocate(std::uint64_t bytes) {
    if(allocationBytes>limits.transientBytes||bytes>limits.transientBytes-allocationBytes)
        fail(ErrorCode::Budget,"CPU allocation allowance exceeded");
    allocationBytes+=bytes;
}
void WorkBudget::enterPhase(Phase phase) noexcept {
    const auto now=std::chrono::steady_clock::now();
    phaseMs[static_cast<std::size_t>(activePhase)]+=std::chrono::duration<double,std::milli>(now-phaseStarted).count();
    activePhase=phase;phaseStarted=now;
}
bool overlaps(const Box&a,const Box&b) noexcept {
    return a.min.x<b.max.x&&a.max.x>b.min.x&&a.min.y<b.max.y&&a.max.y>b.min.y&&a.min.z<b.max.z&&a.max.z>b.min.z;
}
Box transformed(const Box& b,const mat4& m) {
    Box r{vec3(std::numeric_limits<float>::max()),vec3(std::numeric_limits<float>::lowest())};
    for(unsigned i=0;i<8;++i) {
        vec3 p(m*vec4(i&1?b.max.x:b.min.x,i&2?b.max.y:b.min.y,i&4?b.max.z:b.min.z,1));
        r.min=glm::min(r.min,p); r.max=glm::max(r.max,p);
    }
    return r;
}
void detail::validateRecipeStructure(const Recipe&r,const Limits&l) {
    if(r.schema!=1||r.revision!=1||r.name.empty()||r.name.size()>128)
        fail(ErrorCode::InvalidRecipe,"unsupported recipe identity/version");
    auto range=[](float x,float a,float b){return std::isfinite(x)&&x>=a&&x<=b;};
    if(!range(r.density,0,2)||!range(r.botanyDensity,0,2)||!range(r.ornamentDensity,0,2)||
       !range(r.halfWidth,5,24)||!range(r.halfDepth,6,32)||!range(r.height,4,16)||
       !range(r.floorY,-10,10)||!range(r.centerZ,-16,16)||
       static_cast<unsigned>(r.quality)>2||static_cast<unsigned>(r.world)>2||
       static_cast<unsigned>(r.pattern)>4||static_cast<unsigned>(r.representation)>2)
        fail(ErrorCode::InvalidRecipe,"nonfinite or out of range recipe parameter");
    if(!l.uniqueTriangles||!l.expandedTriangles||!l.instances||!l.materials||!l.work||
       l.textureEdge<8||l.textureEdge>1024||!l.transientBytes||!l.drawCommands)
        fail(ErrorCode::InvalidRecipe,"invalid host limits");
    if(r.keepouts.size()>64||r.groundKeepouts.size()>64) fail(ErrorCode::InvalidRecipe,"too many keepouts");
    for(const auto&b:r.keepouts) if(!finite(b.min)||!finite(b.max)||glm::any(glm::greaterThanEqual(b.min,b.max)))
        fail(ErrorCode::InvalidRecipe,"invalid keepout");
    for(const auto&b:r.groundKeepouts) if(!finite(b.min)||!finite(b.max)||glm::any(glm::greaterThanEqual(b.min,b.max)))
        fail(ErrorCode::InvalidRecipe,"invalid ground keepout");
}
void validate(const Recipe&r,const Limits&l) {
    detail::validateRecipeStructure(r,l);
    if(r.world==WorldKind::Forest&&(r.coreOnly||!r.botany))fail(ErrorCode::InvalidRecipe,"forest recipe requires botanical composition");
    if(r.pattern==Pattern::Cells&&r.representation!=Representation::Texture)
        fail(ErrorCode::InvalidRecipe,"cell fields currently require texture representation");
    auto need=[](bool requested,bool present,const char* name) {if(requested&&!present)fail(ErrorCode::MissingCapability,name);};
    need(r.pattern==Pattern::Hex,MGFX_PROC2A_HEX,"hex module required");
    need(r.pattern==Pattern::Branch,MGFX_PROC2A_BRANCH,"branch module required");
    need(r.pattern==Pattern::Circuit,MGFX_PROC2A_CIRCUIT,"circuit module required");
    need(r.pattern==Pattern::Mycelium,MGFX_PROC2A_MYCELIUM,"mycelium module required");
    need(r.pattern==Pattern::Cells,MGFX_PROC2A_CELLS,"cells module required");
    need(r.botany&&!r.coreOnly,MGFX_PROC2A_BOTANY,"botany module required");
    need(r.botany&&!r.coreOnly,MGFX_PROC2A_BRANCH,"bonsai requires branch module");
    need(r.world==WorldKind::Forest,MGFX_PROC2A_BOTANY,"forest requires botany module");
    need(r.breathe,MGFX_PROC2A_ANIMATION,"animation module required");
    need(r.starfield,MGFX_PROC2A_STARFIELD,"starfield module required");
    need(r.reactionDiffusion,MGFX_PROC2A_REACTION_DIFFUSION,"reaction diffusion required");
    need(r.world==WorldKind::Forest,MGFX_PROC2A_FOREST,"forest module required");
}
void validate(const PatternGraph& g,bool tree) {
    if(g.nodes.empty()) fail(ErrorCode::Geometry,"empty pattern graph");
    std::vector<std::uint32_t> parent(g.nodes.size()); std::iota(parent.begin(),parent.end(),0);
    auto root=[&](std::uint32_t i){while(parent[i]!=i)i=parent[i];return i;};
    std::vector<Id> ids; ids.reserve(g.nodes.size());
    for(const auto& n:g.nodes) {
        if(!finite(n.position)||!std::isfinite(n.radius)||n.radius<=0||!std::isfinite(n.distance)||n.distance<0)
            fail(ErrorCode::Geometry,"invalid graph node");
        ids.push_back(n.id);
    }
    std::sort(ids.begin(),ids.end());
    if(std::adjacent_find(ids.begin(),ids.end())!=ids.end()) fail(ErrorCode::Geometry,"duplicate node ID");
    for(auto e:g.edges) {
        if(e.a>=g.nodes.size()||e.b>=g.nodes.size()||e.a==e.b||
           glm::length(g.nodes[e.a].position-g.nodes[e.b].position)<1e-6f)
            fail(ErrorCode::Geometry,"invalid graph edge");
        if(tree) { auto a=root(e.a),b=root(e.b); if(a==b)fail(ErrorCode::Geometry,"tree contains cycle"); parent[a]=b; }
    }
}
Id recipeIdentity(const Recipe&r) {
    Id h=seed(r.masterSeed,r.name,r.schema,r.revision);
    auto number=[&](float v){h=mix(h^std::bit_cast<std::uint32_t>(v==0?0.f:v));};
    for(float v:{r.density,r.botanyDensity,r.ornamentDensity,r.halfWidth,r.halfDepth,r.height,r.centerZ,r.floorY})number(v);
    for(const auto&b:r.keepouts) for(float v:{b.min.x,b.min.y,b.min.z,b.max.x,b.max.y,b.max.z})number(v);
    for(const auto&b:r.groundKeepouts)for(float v:{b.min.x,b.min.y,b.min.z,b.max.x,b.max.y,b.max.z})number(v);
    for(Id v:{Id(r.quality),Id(r.world),Id(r.pattern),Id(r.representation),Id(r.coreOnly),Id(r.botany),Id(r.breathe),Id(r.starfield),Id(r.reactionDiffusion)})h=mix(h^v);
    return h;
}
} // namespace mgfx::proc2a
