#include "mgfx/procedural2A/Patterns.h"
#include <cmath>
#include <array>
#include <map>
namespace mgfx::proc2a {
PatternGraph branching(Id s,std::uint32_t depth,float height,WorkBudget&w) {
    PhaseScope timing(w,Phase::Pattern);
    if(depth>9||!std::isfinite(height)||height<=0||height>16)fail(ErrorCode::InvalidRecipe,"branch bounds");
    const auto maxNodes=1u+(1u<<(depth+1))-1;
    w.allocate(maxNodes*(sizeof(GraphNode)+sizeof(GraphEdge)));
    PatternGraph g;g.nodes.reserve(maxNodes);g.edges.reserve(maxNodes-1);
    w.graph(1,0); g.nodes.push_back({seed(s,"root"),{},height*.045f,0});
    std::uint32_t begin=0,end=1;
    for(unsigned d=0;d<=depth;++d) {
        const auto next=static_cast<std::uint32_t>(g.nodes.size());
        for(auto i=begin;i<end;++i) for(unsigned child=0;child<(d==0?1u:2u);++child) {
            w.spend(); w.graph(1,1);
            const Id id=seed(g.nodes[i].id,"branch",child);
            const float angle=unit(id)*6.283185307f;
            vec3 direction(std::cos(angle)*.62f,1,std::sin(angle)*.62f);
            float length=height*.42f*std::pow(.64f,float(d));
            auto node=g.nodes[i];
            g.nodes.push_back({id,node.position+glm::normalize(direction)*length,
                std::max(.007f,node.radius*.68f),node.distance+length});
            g.edges.push_back({i,static_cast<std::uint32_t>(g.nodes.size()-1),0});
        }
        begin=next;end=static_cast<std::uint32_t>(g.nodes.size());
    }
    return g;
}
PatternGraph colonize(Id s,std::uint32_t count,std::uint32_t steps,WorkBudget&w) {
    PhaseScope timing(w,Phase::Pattern);
    if(count==0||count>1024||steps>128)fail(ErrorCode::InvalidRecipe,"colonization bounds");
    w.allocate(count*sizeof(vec3));
    std::vector<vec3> points; points.reserve(count);
    for(unsigned i=0;i<count;++i)points.emplace_back((unit(seed(s,"ax",i))-.5f)*2,
        .4f+unit(seed(s,"ay",i))*2,(unit(seed(s,"az",i))-.5f)*2);
    PatternGraph g; w.graph(1,0); g.nodes.push_back({seed(s,"root"),{},.07f,0});
    // Fixed influence cells restrict nearest search to 27 buckets. Stable IDs
    // break equal-distance ties independently of map/insertion traversal order.
    constexpr float influence=2.8f;
    auto cell=[](vec3 p){return std::array<int,3>{int(std::floor(p.x/influence)),int(std::floor(p.y/influence)),int(std::floor(p.z/influence))};};
    for(unsigned step=0;step<steps&&!points.empty();++step) {
        w.allocate(g.nodes.size()*(sizeof(vec3)+sizeof(unsigned))+points.size()*sizeof(vec3));
        w.allocate(g.nodes.size()*128); // bounded grid entries and index lists
        std::map<std::array<int,3>,std::vector<unsigned>> grid;
        for(unsigned i=0;i<g.nodes.size();++i)grid[cell(g.nodes[i].position)].push_back(i);
        std::vector<vec3> sums(g.nodes.size(),vec3(0));
        std::vector<unsigned> hits(g.nodes.size(),0);
        std::vector<vec3> remain; remain.reserve(points.size());
        for(auto p:points) {
            float best=influence*influence;unsigned nearest=~0u;const auto c=cell(p);
            for(int x=-1;x<=1;++x)for(int y=-1;y<=1;++y)for(int z=-1;z<=1;++z) {
                w.spend();const auto bucket=grid.find({c[0]+x,c[1]+y,c[2]+z});if(bucket==grid.end())continue;
                for(unsigned i:bucket->second) {
                    w.spend();vec3 delta=p-g.nodes[i].position;float d=glm::dot(delta,delta);
                    if(d<best || (d==best && nearest!=~0u && g.nodes[i].id<g.nodes[nearest].id)){best=d;nearest=i;}
                }
            }
            if(best<.16f*.16f)continue;
            remain.push_back(p);
            if(nearest!=~0u&&best>1e-12f){sums[nearest]+=(p-g.nodes[nearest].position)/std::sqrt(best);++hits[nearest];}
        }
        points=std::move(remain);bool grew=false;
        for(unsigned i=0;i<sums.size();++i)if(hits[i]) {
            vec3 dir=sums[i]/float(hits[i])+vec3(0,.08f,0);
            if(glm::length(dir)<1e-5f)continue;
            w.allocate(2*(sizeof(GraphNode)+sizeof(GraphEdge)));w.graph(1,1);auto n=g.nodes[i];
            g.nodes.push_back({seed(n.id,"growth",step),n.position+glm::normalize(dir)*.15f,std::max(.008f,n.radius*.94f),n.distance+.15f});
            g.edges.push_back({i,static_cast<unsigned>(g.nodes.size()-1),0});grew=true;
        }
        if(!grew)break;
    }
    return g;
}
} // namespace mgfx::proc2a
