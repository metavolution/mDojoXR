#include "mgfx/procedural2A/Patterns.h"
#include <algorithm>
#include <cmath>
namespace mgfx::proc2a {
FieldTile reactionDiffusion(Id s,std::uint32_t edge,std::uint32_t steps,WorkBudget&w) {
    PhaseScope timing(w,Phase::Pattern);
    if(edge<8||edge>256||steps>1024)fail(ErrorCode::InvalidRecipe,"reaction diffusion domain");
    if(std::uint64_t(edge)*edge*steps>w.limits.work-w.work)fail(ErrorCode::Budget,"reaction diffusion work");
    const auto count=std::size_t(edge)*edge;
    if(count*sizeof(float)*4>w.limits.transientBytes)fail(ErrorCode::Budget,"reaction diffusion scratch");
    w.allocate(count*sizeof(float)*4);
    std::vector<float> u(count,1),v(count,0),nu(count),nv(count);
    for(unsigned y=edge/3;y<2*edge/3;++y)for(unsigned x=edge/3;x<2*edge/3;++x){v[y*edge+x]=.22f+.03f*unit(seed(s,"initial",y*edge+x));u[y*edge+x]=.55f;}
    // h=1, dt=.5, Du=.16, Dv=.08: conservative explicit diffusion step;
    // bounded standard Gray-Scott reaction parameters, finite checks each step.
    for(unsigned step=0;step<steps;++step) {
        for(unsigned y=0;y<edge;++y)for(unsigned x=0;x<edge;++x) {
            w.spend();const auto i=y*edge+x;
            auto lap=[&](const std::vector<float>&f){return f[y*edge+(x+1)%edge]+f[y*edge+(x+edge-1)%edge]+f[((y+1)%edge)*edge+x]+f[((y+edge-1)%edge)*edge+x]-4*f[i];};
            float reaction=u[i]*v[i]*v[i];
            nu[i]=u[i]+.5f*(.16f*lap(u)-reaction+.035f*(1-u[i]));
            nv[i]=v[i]+.5f*(.08f*lap(v)+reaction-(.035f+.062f)*v[i]);
            if(!std::isfinite(nu[i])||!std::isfinite(nv[i])||nu[i]<0||nu[i]>1.1f||nv[i]<0||nv[i]>1.1f)fail(ErrorCode::Geometry,"unstable reaction diffusion");
        }
        u.swap(nu);v.swap(nv);
    }
    return {edge,edge,true,std::move(v)};
}
} // namespace mgfx::proc2a
