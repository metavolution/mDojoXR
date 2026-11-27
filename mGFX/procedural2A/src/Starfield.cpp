#include "mgfx/procedural2A/Geometry.h"
#include <cmath>
namespace mgfx::proc2a {
Mesh starfield(Id s,std::uint32_t count,WorkBudget&w) {
    PhaseScope timing(w,Phase::Geometry);
    if(count>2048)fail(ErrorCode::Budget,"star count");
    w.allocate(count*(8*sizeof(Vertex)+12*sizeof(std::uint32_t)));
    Mesh mesh;mesh.vertices.reserve(count*4);mesh.indices.reserve(count*6);
    // Distant finite sphere, radius 80m: documented tiny finite parallax.
    // Host camera far plane must include it; no per-star lights/alpha/bloom.
    for(unsigned i=0;i<count;++i) {
        w.spend(4);float z=2*unit(seed(s,"z",i))-1,angle=unit(seed(s,"angle",i))*6.2831853f;
        float r=std::sqrt(std::max(0.f,1-z*z));vec3 direction(r*std::cos(angle),z,r*std::sin(angle));
        vec3 center=direction*80.f,normal=-direction;
        vec3 u=glm::normalize(glm::cross(direction,std::abs(z)<.9f?vec3(0,1,0):vec3(1,0,0)));
        vec3 v=glm::cross(normal,u);float size=.024f+.06f*unit(seed(s,"size",i));
        Mesh star;for(auto uv:{vec2(-1,-1),vec2(1,-1),vec2(1,1),vec2(-1,1)})
            star.vertices.push_back({center+(u*uv.x+v*uv.y)*size,normal,uv,vec4(vec3(.7f+.3f*unit(seed(s,"bright",i))),1),vec4(u,1)});
        star.indices={0,1,2,0,2,3};append(mesh,star);
    }
    return mesh;
}
} // namespace mgfx::proc2a
