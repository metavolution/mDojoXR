#pragma once
#include "VolcanicMath.h"
#include "mgfx/vk/Instance.h"
#include "mgfx/vk/Mesh.h"
#include <span>
#include <vector>
#include <cmath>

namespace epi_sculpt::volcanic {
inline constexpr unsigned sceneryRecipeVersion=2;
inline constexpr float basaltClearance=0.35f;

struct BasaltGeometry {
    std::vector<mgfx::vk::Vertex> vertices;
    std::vector<std::uint32_t> indices;
};
inline BasaltGeometry makeBasaltGeometry() {
    using namespace mgfx;
    BasaltGeometry mesh;
    mesh.vertices.reserve(108); mesh.indices.reserve(108);
    std::array<std::array<math::vec3,6>,3> rings{};
    for(unsigned ring=0;ring<3;++ring) for(unsigned i=0;i<6;++i) {
        float a=i*6.28318530718f/6;
        float r=ring==0 ? 1.0f : ring==1 ? 0.83f : 0.57f+0.08f*std::sin(i*4.1f);
        float y=ring==0 ? -1.0f : ring==1 ? 0.15f : 0.78f+0.16f*std::sin(i*2.3f);
        rings[ring][i]={r*std::cos(a),y,r*std::sin(a)};
    }
    auto triangle=[&](math::vec3 a,math::vec3 b,math::vec3 c,float shade) {
        const auto normal=glm::normalize(glm::cross(b-a,c-a));
        const auto start=static_cast<std::uint32_t>(mesh.vertices.size());
        for(auto p:{a,b,c}) {
            vk::Vertex v{}; v.position=p; v.normal=normal;
            v.uv={p.x*0.5f+0.5f,p.z*0.5f+0.5f};
            v.color={shade,shade,shade,1}; mesh.vertices.push_back(v);
        }
        mesh.indices.insert(mesh.indices.end(),{start,start+1,start+2});
    };
    for(unsigned i=0;i<6;++i) {
        unsigned j=(i+1)%6;
        for(unsigned ring=0;ring<2;++ring) {
            float shade=0.78f+0.06f*((i+ring)%4);
            triangle(rings[ring][i],rings[ring+1][i],rings[ring][j],shade);
            triangle(rings[ring][j],rings[ring+1][i],rings[ring+1][j],shade);
        }
        triangle({0,0.73f,0},rings[2][j],rings[2][i],0.94f);
        triangle({0,-1,0},rings[0][i],rings[0][j],0.78f);
    }
    return mesh;
}

// Frobenius norm of the XZ projection bounds every transformed unit sphere.
// Basalt vertices fit in a unit box; their bound sums projected column lengths.
inline float lavaFootprintRadius(const mgfx::math::mat4& model) {
    float sum=0;
    for(unsigned c=0;c<3;++c) sum+=model[c].x*model[c].x+model[c].z*model[c].z;
    return std::sqrt(sum);
}
inline float basaltFootprintRadius(const mgfx::math::mat4& model) {
    float sum=0;
    for(unsigned c=0;c<3;++c) sum+=std::hypot(model[c].x,model[c].z);
    return sum;
}
inline std::vector<mgfx::vk::InstanceData> makeBasaltScenery(
        std::span<const mgfx::vk::InstanceData> molten) {
    using namespace mgfx;
    struct Footprint { float x,z,radius; };
    std::vector<Footprint> footprints;
    footprints.reserve(molten.size());
    for(const auto& lava:molten)
        footprints.push_back({lava.model[3].x,lava.model[3].z,lavaFootprintRadius(lava.model)});
    std::vector<vk::InstanceData> spires;
    spires.reserve(180);
    for(int i=0;i<180;++i) {
        float angle=i*2.39996323f,r=43+12*std::sin(i*6.71f);
        float x=std::sin(angle)*r,z=std::cos(angle)*r;
        if(z>15&&std::abs(x)<27) continue; // retain the open foreground vista
        float h=0.9f+3.2f*std::pow(0.5f+0.5f*std::sin(i*8.73f),3);
        float width=0.65f+0.95f*(0.5f+0.5f*std::sin(i*3.17f));
        vk::InstanceData v;
        v.model=glm::translate(math::mat4(1),{x,va_surface(x,z)+h*0.8f,z});
        v.model=glm::rotate(v.model,i*1.71f,math::vec3(0,1,0));
        v.model=glm::rotate(v.model,0.12f*std::sin(float(i)),math::vec3(0,0,1));
        v.model=glm::scale(v.model,{width,h,width});
        v.baseColorTint={0.11f,0.10f,0.14f,1};
        const float radius=basaltFootprintRadius(v.model)+basaltClearance;
        bool blocked=false;
        for(const auto& flow:footprints) {
            float dx=x-flow.x,dz=z-flow.z,limit=radius+flow.radius;
            if(dx*dx+dz*dz<=limit*limit) { blocked=true; break; }
        }
        if(!blocked) spires.push_back(v);
    }
    return spires;
}
}
