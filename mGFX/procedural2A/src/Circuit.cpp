#include "mgfx/procedural2A/Patterns.h"
#include <algorithm>
#include <array>
#include <queue>
#include <tuple>
namespace mgfx::proc2a {
std::expected<PatternGraph,Error> route(const CircuitRequest&r,WorkBudget&w) {
    PhaseScope timing(w,Phase::Pattern);
    try {
    if(r.width<2||r.height<2||r.width>128||r.height>128||!std::isfinite(r.spacing)||r.spacing<=0||
       !std::isfinite(r.bendRadius)||r.bendRadius<0||r.bendRadius>r.spacing*.45f||
       r.start>=r.width*r.height||r.goal>=r.width*r.height||r.start==r.goal||
       (!r.blocked.empty()&&r.blocked.size()!=r.width*r.height))return std::unexpected(Error{ErrorCode::InvalidRecipe,"invalid circuit grid/ports"});
    const unsigned n=r.width*r.height;
    w.allocate(n*4ull*2*sizeof(unsigned));
    auto blocked=[&](unsigned i){return !r.blocked.empty()&&r.blocked[i];};
    if(blocked(r.start)||blocked(r.goal))return std::unexpected(Error{ErrorCode::Placement,"blocked circuit port"});
    // State includes previous heading, so bend costs remain valid A* costs.
    constexpr unsigned inf=~0u/4;
    std::vector<unsigned> dist(n*4,inf),prev(n*4,inf);
    using Item=std::tuple<unsigned,unsigned,unsigned>; // f, g, stable state ID
    std::priority_queue<Item,std::vector<Item>,std::greater<Item>> open;
    auto h=[&](unsigned c){return 10u*(unsigned(std::abs(int(c%r.width)-int(r.goal%r.width)))+unsigned(std::abs(int(c/r.width)-int(r.goal/r.width))));};
    w.allocate(8*sizeof(Item));
    for(unsigned d=0;d<4;++d){auto k=r.start*4+d;dist[k]=0;open.emplace(h(r.start),0,k);}
    unsigned result=inf,expansions=0;
    constexpr std::array<int,4> dx{1,0,-1,0},dy{0,1,0,-1};
    while(!open.empty()&&expansions<r.maxExpansions) {
        auto [f,cost,k]=open.top();open.pop();if(cost!=dist[k])continue;
        w.spend();++expansions;auto c=k/4;
        if(c==r.goal){result=k;break;}
        for(unsigned d=0;d<4;++d){int x=int(c%r.width)+dx[d],y=int(c/r.width)+dy[d];
            if(x<0||y<0||x>=int(r.width)||y>=int(r.height))continue;
            unsigned next=unsigned(y)*r.width+unsigned(x);if(blocked(next))continue;
            unsigned nk=next*4+d,nc=cost+10+(d==k%4?0:4);
            if(nc<dist[nk]){w.allocate(2*sizeof(Item));dist[nk]=nc;prev[nk]=k;open.emplace(nc+h(next),nc,nk);}
        }
    }
    if(result==inf)return std::unexpected(Error{ErrorCode::Placement,"circuit route unavailable within expansion cap"});
    std::vector<unsigned> path;
    for(unsigned k=result;k!=inf;k=prev[k]){w.allocate(2*sizeof(unsigned));path.push_back(k/4);}
    std::reverse(path.begin(),path.end());
    PatternGraph g;
    w.allocate(path.size()*4*(sizeof(GraphNode)+sizeof(GraphEdge)));g.nodes.reserve(path.size()*4);g.edges.reserve(path.size()*4);
    auto position=[&](unsigned cell){return vec3(float(cell%r.width)*r.spacing,float(cell/r.width)*r.spacing,0);};
    auto emit=[&](vec3 p) {
        // Raster clearance remains authoritative after smoothing. Samples stay
        // within the union of incident free cells; blocked already includes width.
        int x=int(std::lround(p.x/r.spacing)),y=int(std::lround(p.y/r.spacing));
        if(x<0||y<0||x>=int(r.width)||y>=int(r.height)||blocked(unsigned(y)*r.width+unsigned(x)))
            fail(ErrorCode::Placement,"smoothed circuit violates routing clearance");
        float distance=g.nodes.empty()?0:glm::distance(g.nodes.back().position,p);
        if(!g.nodes.empty()&&distance<1e-6f)return;
        w.spend();w.graph(1,g.nodes.empty()?0:1);
        unsigned i=static_cast<unsigned>(g.nodes.size());
        g.nodes.push_back({seed(0,"circuit-route-point",i),p,.012f,i?g.nodes.back().distance+distance:0});
        if(i)g.edges.push_back({i-1,i,0});
    };
    emit(position(path.front()));
    for(unsigned i=1;i+1<path.size();++i) {
        const auto p=position(path[i]);const auto before=glm::normalize(p-position(path[i-1]));
        const auto after=glm::normalize(position(path[i+1])-p);
        if(r.bendRadius==0||glm::dot(before,after)>.999f){emit(p);continue;}
        const auto a=p-before*r.bendRadius,b=p+after*r.bendRadius;
        for(unsigned step=0;step<=3;++step){float t=float(step)/3;emit((1-t)*(1-t)*a+2*(1-t)*t*p+t*t*b);}
    }
    emit(position(path.back()));
    return g;
    } catch(const Failure&e) { return std::unexpected(e.error); }
}
} // namespace mgfx::proc2a
