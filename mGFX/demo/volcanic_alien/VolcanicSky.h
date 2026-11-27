#pragma once
#include "mgfx/vk/Mesh.h"
#include "mgfx/pbr/Light.h"
#include <glm/geometric.hpp>
#include <cmath>
#include <algorithm>

namespace epi_sculpt::volcanic {
// Retained presentation geometry, in camera-relative world axes. There is no
// clock or domain state here: moving the viewer translates this distant shell.
struct SkyGeometry {
    std::vector<mgfx::vk::Vertex> vertices;
    std::vector<std::uint32_t> indices;
};
inline constexpr unsigned skyRecipeVersion=2;
inline constexpr float skyDistance=1000.0f, skyFarPlane=1600.0f;
inline constexpr float skyPi=3.14159265358979323846f;

// One authored source for visible disks and the terrain's bounded light pair.
// Display radiance and incident radiance are separate artistic quantities.
struct SunRecipe {
    glm::vec3 towardSun;
    float radius;
    glm::vec3 dark, light, illumination;
    float radiance, seed;
};
inline constexpr unsigned sunLightingRecipeVersion=1;
inline const std::array<SunRecipe,2>& sunRecipes() {
    static const std::array<SunRecipe,2> suns{{
        {glm::normalize(glm::vec3(-0.52f,0.24f,-1)),48,
         {2.8f,0.65f,0.12f},{5.0f,2.6f,0.65f},{1.0f,0.52f,0.18f},3.0f,1},
        {glm::normalize(glm::vec3(-0.21f,0.25f,-1)),22,
         {0.35f,1.1f,2.7f},{1.8f,3.2f,5.0f},{0.40f,0.65f,1.0f},1.5f,4}
    }};
    return suns;
}
inline std::array<mgfx::pbr::LightDescriptor,2> sunLights() {
    std::array<mgfx::pbr::LightDescriptor,2> lights{};
    for(size_t i=0;i<lights.size();++i) {
        const auto& sun=sunRecipes()[i];
        auto& light=lights[i];
        light.kind=mgfx::pbr::LightKind::Directional;
        // LightSourceRegistry::pack negates the ray's travel direction.
        light.positionOrDirection=-sun.towardSun;
        light.color=sun.illumination;
        light.radiance=sun.radiance;
    }
    return lights;
}

inline void appendSkySphere(SkyGeometry& mesh, glm::vec3 center, float radius,
                            glm::vec3 dark, glm::vec3 light, bool sun, float seed) {
    constexpr unsigned longitude=96, latitude=48;
    const auto start=static_cast<std::uint32_t>(mesh.vertices.size());
    const auto illumination=glm::normalize(glm::vec3(-0.6f,0.5f,0.7f));
    for(unsigned y=0;y<=latitude;++y) for(unsigned x=0;x<=longitude;++x) {
        float t=skyPi*y/latitude, p=2*skyPi*x/longitude;
        glm::vec3 n(std::sin(t)*std::cos(p),std::cos(t),std::sin(t)*std::sin(p));
        // Warped latitude bands become star granulation / planetary cloud belts.
        float band=0.5f+0.5f*std::sin(28*n.y+2*std::sin(7*n.x+seed)+std::sin(9*n.z));
        float fine=0.5f+0.5f*std::sin(63*n.x+seed)*std::sin(57*n.y)*std::sin(51*n.z);
        if(sun || seed>6) band=0.5f+0.5f*std::sin(13*n.x+3*std::sin(8*n.y))*std::sin(11*n.z+seed);
        glm::vec3 color=glm::mix(dark,light,0.75f*band+0.25f*fine);
        if(sun) {
            float facing=std::max(0.0f,glm::dot(n,-glm::normalize(center)));
            color*=0.65f+0.65f*std::sqrt(facing); // limb darkening
        } else {
            float diffuse=std::max(0.0f,glm::dot(n,illumination));
            float rim=std::pow(1-std::max(0.0f,glm::dot(n,-glm::normalize(center))),4.0f);
            color=color*(0.09f+0.91f*diffuse)+light*(0.10f*rim);
        }
        mgfx::vk::Vertex v{}; v.position=center+radius*n; v.normal=n;
        v.uv={float(x)/longitude,float(y)/latitude}; v.color=glm::vec4(color,1);
        mesh.vertices.push_back(v);
        if(x<longitude&&y<latitude) {
            auto a=start+y*(longitude+1)+x,b=a+1,c=a+longitude+1,d=c+1;
            mesh.indices.insert(mesh.indices.end(),{a,b,c,b,d,c});
        }
    }
}
inline void appendSkyRings(SkyGeometry& mesh, glm::vec3 center, float radius,
                           glm::vec3 normal, glm::vec3 color) {
    constexpr unsigned segments=192, bands=6;
    normal=glm::normalize(normal);
    const auto u=glm::normalize(glm::cross(normal,glm::vec3(0,0,1)));
    const auto v=glm::cross(normal,u);
    for(unsigned band=0;band<bands;++band) {
        if(band==2) continue; // real empty annular gaps
        // Adjacent bands share bit-identical radii: no subpixel empty slits.
        float inner=radius*(1.30f+0.13f*band);
        float outer=radius*(1.30f+0.13f*(band+1));
        const auto start=static_cast<std::uint32_t>(mesh.vertices.size());
        for(unsigned j=0;j<=segments;++j) for(unsigned edge=0;edge<2;++edge) {
            // Duplicate the first radial direction exactly at the closing seam.
            float a=j==segments ? 0.0f : 2*skyPi*j/segments;
            glm::vec3 radial=std::cos(a)*u+std::sin(a)*v;
            mgfx::vk::Vertex vertex{};
            vertex.position=center+(edge?outer:inner)*radial; vertex.normal=normal;
            vertex.uv={float(j)/segments,float(edge)};
            // Shared-edge colors agree too; raster interpolation gives broad belts.
            float phase=(band+edge)*2.7f;
            float stripe=0.65f+0.35f*std::sin(phase)*std::sin(phase);
            vertex.color=glm::vec4(color*stripe,1);
            mesh.vertices.push_back(vertex);
            if(j<segments&&edge==0) { auto a0=start+2*j;
                mesh.indices.insert(mesh.indices.end(),{a0,a0+1,a0+2,a0+1,a0+3,a0+2}); }
        }
    }
}
inline SkyGeometry makeSkyGeometry() {
    SkyGeometry mesh;
    mesh.vertices.reserve(36000); mesh.indices.reserve(160000);
    auto direction=[](float x,float y) { return glm::normalize(glm::vec3(x,y,-1))*skyDistance; };
    for(const auto& sun:sunRecipes())
        appendSkySphere(mesh,sun.towardSun*skyDistance,sun.radius,sun.dark,sun.light,true,sun.seed);
    auto giant=direction(0.46f,0.25f);
    appendSkySphere(mesh,giant,85,{0.05f,0.24f,0.32f},{0.45f,0.80f,0.69f},false,2);
    appendSkyRings(mesh,giant,85,{-0.25f,0.7f,0.65f},{0.65f,0.52f,0.36f});
    auto violet=direction(-0.88f,0.12f);
    appendSkySphere(mesh,violet,42,{0.18f,0.05f,0.24f},{0.65f,0.31f,0.43f},false,7);
    appendSkyRings(mesh,violet,42,{0.65f,0.3f,0.7f},{0.40f,0.36f,0.65f});
    return mesh;
}
} // namespace epi_sculpt::volcanic
