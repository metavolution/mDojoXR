#include "mgfx/procedural2A/Patterns.h"
#include <algorithm>
#include <cmath>
namespace mgfx::proc2a {
PatternGraph mycelium(Id s,std::uint32_t steps,WorkBudget&w) {
    PhaseScope timing(w,Phase::Pattern);
    if(steps<4||steps>256)fail(ErrorCode::InvalidRecipe,"mycelium step limit");
    w.allocate((steps*8ull+1)*(2*sizeof(GraphNode)+2*sizeof(GraphEdge)+4*sizeof(unsigned)));
    PatternGraph g;g.nodes.push_back({seed(s,"root"),{.5f,.1f,0},.012f,0});w.graph(1,0);
    std::vector<unsigned> tips{0};
    for(unsigned step=0;step<steps;++step) {
        std::vector<unsigned> next;
        for(auto tip:tips) {
            w.spend();auto n=g.nodes[tip];
            const unsigned count=step%9==0&&tips.size()<6?2:1;
            for(unsigned child=0;child<count;++child) {
                Id id=seed(n.id,"hypha",step*2+child);
                // Nutrient-gradient attraction plus bounded meander. This is
                // a network model, with explicit anastomosis rather than tree relabeling.
                vec3 nutrient(.5f,.95f,0);vec3 d=nutrient-n.position;
                d+=vec3((unit(id)-.5f)*1.3f,(unit(mix(id))-.4f)*.2f,0);
                if(glm::length(d)<1e-5f)continue;
                vec3 p=glm::clamp(n.position+glm::normalize(d)*.035f,vec3(.02f,.02f,0),vec3(.98f,.98f,0));
                unsigned merge=~0u;
                for(unsigned i=0;i<g.nodes.size();++i){w.spend();if(i!=tip&&glm::distance(p,g.nodes[i].position)<.018f&&glm::distance(n.position,g.nodes[i].position)>.025f){merge=i;break;}}
                if(merge!=~0u) {
                    bool duplicate=false;for(auto e:g.edges)if((e.a==tip&&e.b==merge)||(e.a==merge&&e.b==tip))duplicate=true;
                    if(!duplicate){w.graph(0,1);g.edges.push_back({tip,merge,0});}
                } else if(glm::distance(p,n.position)>1e-5f) {
                    w.graph(1,1);auto i=static_cast<unsigned>(g.nodes.size());
                    g.nodes.push_back({id,p,.008f,n.distance+glm::distance(p,n.position)});g.edges.push_back({tip,i,0});next.push_back(i);
                }
            }
        }
        tips=std::move(next);if(tips.empty())break;
    }
    return g;
}
} // namespace mgfx::proc2a
