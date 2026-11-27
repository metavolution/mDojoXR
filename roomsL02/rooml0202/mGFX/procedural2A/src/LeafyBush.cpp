#include "BotanyVariants.h"
#include "MeshStaging.h"
#include <array>
#include <cmath>
#include <optional>

namespace mgfx::proc2a::detail {
Plant leafyBush(Id s, Quality quality, WorkBudget& w) {
    // Keep the original fern's arching silhouette, with more fronds, paired
    // lateral shoots and multiple leaves per shoot. Scale the whole plant 2x.
    w.allocate(4*1024*1024);
    Plant local;
    MeshStaging staging;
    const unsigned fronds=quality==Quality::Low?9:11;
    const unsigned leafPairs=quality==Quality::Low?3:5;
    // sweep: (points+2)*(sides+1) vertices and
    // (points-1)*sides*6 + 2*sides*3 indices, including both caps.
    constexpr unsigned frondVertices=(6+2)*(4+1), frondIndices=(6-1)*4*6+2*4*3;
    constexpr unsigned shootVertices=(3+2)*(4+1), shootIndices=(3-1)*4*6+2*4*3;
    // leaf(segments=2): two vertices per row and six indices per segment.
    constexpr unsigned leafVertices=(2+1)*2, leafIndices=2*6;
    constexpr unsigned shootsPerFrond=4*2;
    const unsigned leaves=fronds*(shootsPerFrond*leafPairs+1);
    local.stem.vertices.reserve(fronds*(frondVertices+shootsPerFrond*shootVertices));
    local.stem.indices.reserve(fronds*(frondIndices+shootsPerFrond*shootIndices));
    local.leaves.vertices.reserve(leaves*leafVertices);
    local.leaves.indices.reserve(leaves*leafIndices);
    const float phase=unit(seed(s,"bush-phase"))*6.2831853f;
    // Shoot dimensions depend only on their index, and tip dimensions are fixed.
    std::array<std::optional<Mesh>,4> shootBlades;
    std::optional<Mesh> tipBlade;
    const auto putLeaf=[&](vec3 root,float angle,float length,float width,Id id,std::optional<Mesh>& blade) {
        w.spend(24);
        auto transform=glm::translate(mat4(1),root);
        transform=glm::rotate(transform,angle,vec3(0,1,0));
        transform=glm::rotate(transform,(unit(id)-.5f)*.45f,vec3(1,0,0));
        if(!blade)blade.emplace(leaf(length,width,2));
        const float shade=.8f+.2f*unit(seed(id,"shade"));
        for(auto& v:blade->vertices)v.color=vec4(shade*.85f,shade,shade*.75f,1);
        staging.appendPiece(local.leaves,*blade,transform);
    };
    for(unsigned f=0;f<fronds;++f) {
        const Id frondSeed=seed(s,"bush-frond",f);
        const float angle=phase+float(f)*2.39996323f;
        const vec3 radial(std::sin(angle),0,std::cos(angle));
        const vec3 lateral(radial.z,0,-radial.x);
        std::array<vec3,6> points{};
        std::array<float,6> radii{};
        for(unsigned i=0;i<points.size();++i) {
            const float t=float(i)/5.f;
            points[i]=radial*(t*.55f)+vec3(0,std::sin(t*2.4f)*.42f,0);
            radii[i]=.014f*(1-.83f*t);
        }
        staging.appendPiece(local.stem,sweep(points,radii,4,w));
        for(unsigned i=1;i<5;++i)for(int side:{-1,1}) {
            const float t=float(i)/5.f;
            const vec3 direction=glm::normalize(radial*.4f+lateral*float(side)*.85f+vec3(0,.18f,0));
            const float length=.17f*(1-.5f*t);
            const vec3 tip=points[i]+direction*length;
            const std::array<vec3,3> shoot{points[i],glm::mix(points[i],tip,.5f)+vec3(0,.015f,0),tip};
            const std::array<float,3> shootRadii{.006f,.004f,.0018f};
            staging.appendPiece(local.stem,sweep(shoot,shootRadii,4,w));
            const Id shootSeed=seed(frondSeed,"bush-shoot",i*2+(side>0));
            // Tint is replaced per leaf, including when the source is reused.
            // Construct lazily so the first placement still charges work first.
            for(unsigned n=0;n<leafPairs;++n) {
                const float u=(float(n)+1)/float(leafPairs);
                const vec3 root=glm::mix(points[i],tip,u);
                const float yaw=angle+float(side)*(.65f+.45f*u);
                putLeaf(root,yaw,.15f*(1-.35f*t),.055f,seed(shootSeed,"leaf",n),shootBlades[i-1]);
            }
        }
        putLeaf(points.back(),angle,.14f,.06f,seed(frondSeed,"tip"),tipBlade);
    }
    // Release source ownership before allocating the final scaled meshes.
    for(auto& blade:shootBlades)blade.reset();
    tipBlade.reset();
    Plant out;
    out.stem.vertices.reserve(local.stem.vertices.size());
    out.stem.indices.reserve(local.stem.indices.size());
    out.leaves.vertices.reserve(local.leaves.vertices.size());
    out.leaves.indices.reserve(local.leaves.indices.size());
    const mat4 doubled=glm::scale(mat4(1),vec3(2));
    append(out.stem,local.stem,doubled);
    append(out.leaves,local.leaves,doubled);
    return out;
}
} // namespace mgfx::proc2a::detail
