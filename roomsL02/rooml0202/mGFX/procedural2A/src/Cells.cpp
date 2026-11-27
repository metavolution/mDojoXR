#include "mgfx/procedural2A/Patterns.h"
#include <cmath>
namespace mgfx::proc2a {
FieldTile cells(Id s,std::uint32_t edge,std::uint32_t count,WorkBudget&w) {
    PhaseScope timing(w,Phase::Pattern);
    if(edge<2||edge>512||count<2||count>128)fail(ErrorCode::InvalidRecipe,"cell field bounds");
    if(std::uint64_t(edge)*edge*count>w.limits.work-w.work)fail(ErrorCode::Budget,"cell work budget");
    w.allocate(std::uint64_t(edge)*edge*sizeof(float)+2*count*sizeof(vec2));
    std::vector<vec2> sites;for(unsigned i=0;i<count;++i)sites.emplace_back(unit(seed(s,"x",i)),unit(seed(s,"y",i)));
    FieldTile out{edge,edge,true,std::vector<float>(std::size_t(edge)*edge)};
    // Toroidal nearest two distances: F2-F1 gives continuous cell boundaries.
    for(unsigned y=0;y<edge;++y)for(unsigned x=0;x<edge;++x) {
        vec2 p(float(x)/float(edge-1),float(y)/float(edge-1));float d1=10,d2=10;
        for(auto q:sites){w.spend();vec2 d=glm::abs(p-q);d=glm::min(d,vec2(1)-d);float v=glm::length(d);if(v<d1){d2=d1;d1=v;}else if(v<d2)d2=v;}
        out.values[y*edge+x]=glm::smoothstep(.005f,.035f,d2-d1);
    }
    return out;
}
} // namespace mgfx::proc2a
