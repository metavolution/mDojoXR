#include "mgfx/procedural2A/Patterns.h"
#include <cmath>
#include <array>
#include <map>
#include <set>
namespace mgfx::proc2a {
float hexField(vec2 p,float cells) noexcept {
    // Triangular lattice nearest-cell distance, periodic rectangular supercell.
    p*=vec2(cells,cells*1.73205080757f);
    vec2 a=glm::mod(p,vec2(1,1.73205080757f)) - vec2(.5f,.86602540378f);
    vec2 b=glm::mod(p+vec2(.5f,.86602540378f),vec2(1,1.73205080757f))-vec2(.5f,.86602540378f);
    vec2 q=glm::dot(a,a)<glm::dot(b,b)?a:b;
    q=glm::abs(q);
    return std::max(q.x,glm::dot(q,vec2(.5f,.86602540378f)));
}
PatternGraph hexGraph(vec2 extent,float radius,WorkBudget& w) {
    PhaseScope timing(w,Phase::Pattern);
    if(!std::isfinite(radius)||radius<=.01f||!std::isfinite(extent.x)||!std::isfinite(extent.y)||extent.x<=0||extent.y<=0)
        fail(ErrorCode::InvalidRecipe,"hex domain/radius");
    const double count=std::ceil(extent.x/(1.5*radius))*std::ceil(extent.y/(1.7320508*radius));
    if(count>w.limits.nodes/6)fail(ErrorCode::Budget,"hex domain exceeds graph budget");
    if(count>8192)fail(ErrorCode::Budget,"hex cell hard limit");
    w.allocate(static_cast<std::uint64_t>(count)*12*(sizeof(GraphNode)+sizeof(GraphEdge)));
    PatternGraph g;
    using Key=std::array<int,2>;
    std::map<Key,unsigned> nodes;std::set<std::array<unsigned,2>> edges;
    constexpr std::array<int,6> dx{2,1,-1,-2,-1,1},dy{0,1,1,0,-1,-1};
    w.allocate(static_cast<std::uint64_t>(count)*6*160); // lattice node/edge maps
    for(unsigned x=0;x<unsigned(std::ceil(extent.x/(1.5f*radius)));++x)
        for(unsigned y=0;y<unsigned(std::ceil(extent.y/(1.7320508f*radius)));++y) {
            std::array<unsigned,6> ring{};
            for(unsigned i=0;i<6;++i) {
                w.spend();Key key{int(x)*3+dx[i],int(y)*2+int(x%2)+dy[i]};
                auto found=nodes.find(key);
                if(found!=nodes.end()){ring[i]=found->second;continue;}
                w.graph(1,0);ring[i]=static_cast<unsigned>(g.nodes.size());nodes.emplace(key,ring[i]);
                const Id lattice=(Id(static_cast<std::uint32_t>(key[0]))<<32)|static_cast<std::uint32_t>(key[1]);
                g.nodes.push_back({seed(0,"hex-node",lattice),{float(key[0])*.5f*radius,float(key[1])*.86602540378f*radius,0},.012f,0});
            }
            for(unsigned i=0;i<6;++i) {
                unsigned a=ring[i],b=ring[(i+1)%6];if(a>b)std::swap(a,b);
                if(edges.insert({a,b}).second){w.graph(0,1);g.edges.push_back({a,b,0});}
            }
        }
    return g;
}
} // namespace mgfx::proc2a
