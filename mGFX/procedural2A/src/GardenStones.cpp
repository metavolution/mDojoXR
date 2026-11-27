#include "GardenStones.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace mgfx::proc2a::detail {
GardenStoneGroup gardenStones(Id id,const Mesh& stone,const Mesh& stem,
                             float plantYaw,WorkBudget& w) {
    GardenStoneGroup result;
    std::array<Box,3> occupied{};
    const unsigned requested=1+static_cast<unsigned>(seed(id,"stone-count")%3);
    const mat4 plantRotation=glm::rotate(mat4(1),plantYaw,vec3(0,1,0));
    struct CachedPoint { std::uint32_t index{}; vec3 point{}; bool valid=false; };
    // The stem and rotation remain fixed across all candidate searches.
    std::array<CachedPoint,16> points{};
    for(unsigned n=0;n<requested;++n) {
        // A finite candidate search keeps variety cold and bounded. Companion
        // stones are smaller, leaving a readable dominant stone in each group.
        bool placed=false;
        for(unsigned attempt=0;attempt<24;++attempt) {
            w.spend();
            const Id candidate=seed(id,"stone-candidate",n*24+attempt);
            const float scale=n==0 && attempt<16?.45f+.65f*unit(candidate):.26f+.20f*unit(candidate);
            const vec3 size(scale,scale*(.65f+.85f*unit(seed(candidate,"height"))),
                            scale*(.7f+.4f*unit(seed(candidate,"width"))));
            mat4 transform=glm::rotate(mat4(1),unit(seed(candidate,"yaw"))*6.2831853f,vec3(0,1,0));
            transform=glm::scale(transform,size);
            const Box shape=transformed(stone.bounds,transform);
            // Keep the entire conservative footprint inside the 1.38m sand.
            const vec2 minimum(-.675f-shape.min.x,-.675f-shape.min.z);
            const vec2 maximum(.675f-shape.max.x,.675f-shape.max.z);
            if(glm::any(glm::greaterThan(minimum,maximum)))continue;
            const float angle=unit(seed(candidate,"position"))*6.2831853f;
            const vec2 center=glm::clamp(vec2(std::cos(angle),std::sin(angle))*(.82f+.08f*unit(seed(candidate,"edge-distance"))),minimum,maximum);
            const vec3 offset(center.x,.0025f-shape.min.y,center.y);
            Box bounds{shape.min+offset,shape.max+offset};
            // Preserve open space around the root and between separate rocks.
            const float rootDistance=glm::length(glm::max(glm::max(
                vec2(bounds.min.x,bounds.min.z),-vec2(bounds.max.x,bounds.max.z)),vec2(0)));
            if(rootDistance<.17f)continue;
            Box clearance{bounds.min-vec3(.025f),bounds.max+vec3(.025f)};
            bool collision=false;
            for(unsigned i=0;i<result.count;++i)if(overlaps(clearance,occupied[i])){collision=true;break;}
            // Test wood triangles rather than the whole canopy AABB, which
            // would reject every rock beneath a spreading bush or tree.
            for(std::size_t i=0;!collision && i<stem.indices.size();i+=3) {
                w.spend();
                Box triangle{};
                for(unsigned j=0;j<3;++j) {
                    const auto index=stem.indices[i+j];
                    auto& cached=points[index&15u];
                    if(!cached.valid || cached.index!=index) {
                        cached.index=index;
                        cached.point=vec3(plantRotation*vec4(stem.vertices[stem.indices[i+j]].position,1));
                        cached.valid=true;
                    }
                    const vec3 p=cached.point;
                    if(j==0)triangle={p,p};
                    else {triangle.min=glm::min(triangle.min,p);triangle.max=glm::max(triangle.max,p);}
                }
                if(overlaps(clearance,triangle))collision=true;
            }
            if(collision)continue;
            transform=glm::translate(mat4(1),offset)*transform;
            result.transforms[result.count]=transform;
            occupied[result.count]=bounds;
            ++result.count;placed=true;break;
        }
        // Crowded beds may omit a companion, but never silently lose all rocks.
        if(!placed && result.count==0)fail(ErrorCode::Placement,"no safe garden stone placement");
    }
    return result;
}
} // namespace mgfx::proc2a::detail
