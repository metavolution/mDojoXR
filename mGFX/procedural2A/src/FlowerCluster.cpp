#include "BotanyVariants.h"
#include "MeshStaging.h"
#include <array>
#include <cmath>
#include <optional>

namespace mgfx::proc2a::detail {
Plant flowerCluster(Id s, Quality quality, WorkBudget& w) {
    // Several independently rooted plants, each with multiple branch-supported
    // blossoms. All three meshes receive the same final 2x authored scale.
    w.allocate(4*1024*1024);
    Plant local;
    MeshStaging staging;
    const unsigned plants=quality==Quality::Low?5:7;
    const unsigned blooms=quality==Quality::Low?3:4;
    // sweep: (points+2)*(sides+1) vertices and
    // (points-1)*sides*6 + 2*sides*3 indices, including both caps.
    constexpr unsigned stemVertices=(4+2)*(5+1), stemIndices=(4-1)*5*6+2*5*3;
    constexpr unsigned shootVertices=(3+2)*(4+1), shootIndices=(3-1)*4*6+2*4*3;
    // leaf(segments=2): two vertices per row and six indices per segment.
    constexpr unsigned bladeVertices=(2+1)*2, bladeIndices=2*6;
    const unsigned shoots=plants*(blooms-1);
    const unsigned leaves=plants*5+shoots;
    const unsigned outerPetals=quality==Quality::Low?5:7;
    const unsigned flowerBlades=plants*blooms*(outerPetals+5+5);
    local.stem.vertices.reserve(plants*stemVertices+shoots*shootVertices);
    local.stem.indices.reserve(plants*stemIndices+shoots*shootIndices);
    local.leaves.vertices.reserve(leaves*bladeVertices);
    local.leaves.indices.reserve(leaves*bladeIndices);
    local.flowers.vertices.reserve(flowerBlades*bladeVertices);
    local.flowers.indices.reserve(flowerBlades*bladeIndices);
    const float phase=unit(seed(s,"flower-colony-phase"))*6.2831853f;
    const auto makeBlade=[](float length,float width,vec4 tint) {
        auto mesh=leaf(length,width,2);
        for(auto& vertex:mesh.vertices)vertex.color=tint;
        return mesh;
    };
    const auto placeBlade=[&](Mesh& target,const Mesh& mesh,vec3 root,float angle,float tilt) {
        w.spend(24);
        auto transform=glm::translate(mat4(1),root);
        transform=glm::rotate(transform,angle,vec3(0,1,0));
        transform=glm::rotate(transform,tilt,vec3(1,0,0));
        staging.appendPiece(target,mesh,transform);
    };
    const auto blade=[&](Mesh& target,std::optional<Mesh>& source,vec3 root,float angle,float tilt,
                         float length,float width,vec4 tint) {
        w.spend(24);
        auto transform=glm::translate(mat4(1),root);
        transform=glm::rotate(transform,angle,vec3(0,1,0));
        transform=glm::rotate(transform,tilt,vec3(1,0,0));
        if(!source)source.emplace(makeBlade(length,width,tint));
        staging.appendPiece(target,*source,transform);
    };
    std::optional<Mesh> centerPetalMesh;
    // Rooted leaf dimensions depend only on n; the side-shoot leaf is fixed.
    std::array<std::optional<Mesh>,5> rootedLeafMeshes;
    std::optional<Mesh> shootLeafMesh;
    for(unsigned p=0;p<plants;++p) {
        const Id plantSeed=seed(s,"flower-plant",p);
        const float angle=phase+float(p)*2.39996323f;
        const float spread=p==0?0.f:.20f+.045f*unit(plantSeed);
        const vec3 root(std::cos(angle)*spread,0,std::sin(angle)*spread);
        const vec3 radial(std::cos(angle),0,std::sin(angle));
        const float height=.42f+.08f*unit(seed(plantSeed,"height"));
        const std::array<vec3,4> stem{root,
            root+radial*.02f+vec3(0,height*.33f,0),
            root+radial*.055f+vec3(0,height*.70f,0),
            root+radial*.035f+vec3(0,height,0)};
        const std::array<float,4> radii{.014f,.011f,.007f,.0035f};
        staging.appendPiece(local.stem,sweep(stem,radii,5,w));
        for(unsigned n=0;n<5;++n) {
            const float u=(float(n)+1)/6.f;
            const vec3 origin=glm::mix(stem[0],stem[2],u);
            const float yaw=angle+float(n)*2.39996323f;
            blade(local.leaves,rootedLeafMeshes[n],origin,yaw,-.12f,.20f-.035f*u,.10f,
                  vec4(.84f,1,.8f,1));
        }
        for(unsigned b=0;b<blooms;++b) {
            const Id bloomSeed=seed(plantSeed,"flower",b);
            vec3 center=stem.back();
            if(b) {
                const float u=.35f+.15f*float(b);
                const vec3 start=glm::mix(stem[1],stem[2],u);
                const float yaw=angle+float(b)*2.39996323f;
                center=start+vec3(std::cos(yaw)*.12f,.13f+.03f*unit(bloomSeed),std::sin(yaw)*.12f);
                const std::array<vec3,3> shoot{start,glm::mix(start,center,.55f)+vec3(0,.025f,0),center};
                const std::array<float,3> shootRadii{.006f,.004f,.0025f};
                staging.appendPiece(local.stem,sweep(shoot,shootRadii,4,w));
                blade(local.leaves,shootLeafMesh,shoot[1],yaw,-.2f,.13f,.07f,vec4(.9f,1,.85f,1));
            }
            const float twist=unit(bloomSeed)*6.2831853f;
            // Two petal whorls make a distinct flower head rather than one
            // isolated flat leaf; the raised inner whorl reveals its centre.
            for(unsigned whorl=0;whorl<2;++whorl) {
                const unsigned petals=whorl?5:(quality==Quality::Low?5:7);
                const float length=whorl?.095f:.145f;
                const float width=whorl?.060f:.075f;
                const float shade=.88f+.12f*unit(seed(bloomSeed,"petal-shade",whorl));
                // A whorl shares blade geometry/tint; only placement varies.
                const auto petalMesh=makeBlade(length,width,vec4(1,shade,1,1));
                for(unsigned petal=0;petal<petals;++petal) {
                    const float yaw=twist+float(petal)*6.2831853f/float(petals)+float(whorl)*.45f;
                    placeBlade(local.flowers,petalMesh,center+vec3(0,float(whorl)*.022f,0),yaw,
                               whorl?-.5f:-.2f);
                }
            }
            if(!centerPetalMesh)centerPetalMesh.emplace(makeBlade(.033f,.025f,vec4(1,.85f,.7f,1)));
            for(unsigned n=0;n<5;++n)
                placeBlade(local.flowers,*centerPetalMesh,center+vec3(0,.043f,0),
                           twist+float(n)*1.2566371f,-.4f);
        }
    }
    // Release source ownership before allocating the final scaled meshes.
    centerPetalMesh.reset();
    for(auto& mesh:rootedLeafMeshes)mesh.reset();
    shootLeafMesh.reset();
    Plant out;
    out.stem.vertices.reserve(local.stem.vertices.size());
    out.stem.indices.reserve(local.stem.indices.size());
    out.leaves.vertices.reserve(local.leaves.vertices.size());
    out.leaves.indices.reserve(local.leaves.indices.size());
    out.flowers.vertices.reserve(local.flowers.vertices.size());
    out.flowers.indices.reserve(local.flowers.indices.size());
    const mat4 doubled=glm::scale(mat4(1),vec3(2));
    append(out.stem,local.stem,doubled);
    append(out.leaves,local.leaves,doubled);
    append(out.flowers,local.flowers,doubled);
    return out;
}
} // namespace mgfx::proc2a::detail
