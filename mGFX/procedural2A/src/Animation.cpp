#include "mgfx/procedural2A/Types.h"
#include <cmath>
namespace mgfx::proc2a {
AnimationFrame evaluate(const AnimationChannel& c,double t) noexcept {
    if(!std::isfinite(t)||!std::isfinite(c.period)||c.period<=0||!std::isfinite(c.phase)||
       !std::isfinite(c.min)||!std::isfinite(c.max)||c.min<0||c.max>1||c.max<c.min) return {};
    const double a=std::remainder(t,c.period)/c.period*6.283185307179586+c.phase;
    const float v=c.min+(c.max-c.min)*static_cast<float>(.5+.5*std::sin(a));
    return {vec4(.78f+.22f*v,.88f+.12f*v,1,1),v};
}
} // namespace mgfx::proc2a
