#include "mgfx/procedural2A/StarStream.h"
#include "mgfx/procedural2A/Geometry.h"
#include "mgfx/scene/AssetValidation.h"
#include <cmath>
#include <utility>

namespace mgfx::proc2a {
std::array<scene::Scene,starStreamLayerCount> generateStarStream(const StarStreamRecipe& r,WorkBudget& w) {
#if !MGFX_PROC2A_ANIMATION
    (void)r;(void)w;
    fail(ErrorCode::MissingCapability,"star stream requires animation module");
#else
    // Keep arithmetic and spatial precision bounded for the standalone API.
    if(r.starsPerLayer!=starStreamStarsPerLayer || !std::isfinite(r.centerY) ||
       r.centerY< -16.f || r.centerY>16.f)
        fail(ErrorCode::InvalidRecipe,"invalid courier star stream recipe");
    constexpr float pi=3.14159265358979323846f;
    constexpr std::array<float,starStreamLayerCount> inner{22.f,32.f,42.f};
    w.allocate(starStreamLayerCount*std::uint64_t(r.starsPerLayer)*
               (4*(sizeof(Vertex)+sizeof(scene::Vertex))+12*sizeof(std::uint32_t)));
    std::array<scene::Scene,starStreamLayerCount> layers;
    for(unsigned layer=0;layer<starStreamLayerCount;++layer) {
        Mesh mesh;
        mesh.vertices.reserve(r.starsPerLayer*4);mesh.indices.reserve(r.starsPerLayer*6);
        for(unsigned i=0;i<r.starsPerLayer;++i) {
            w.spend(8);
            // Each property gets its own keyed stream; adding a property cannot
            // perturb positions of any other star.
            const Id key=seed(r.masterSeed,"courier-star",Id(layer)*r.starsPerLayer+i);
            const float a=2*pi*unit(seed(key,"angle"));
            const float radius=inner[layer]+8.f*unit(seed(key,"radius"));
            const float z=-38.f+76.f*unit(seed(key,"depth"));
            const float length=.55f+1.8f*unit(seed(key,"length"));
            const float width=.025f+.045f*unit(seed(key,"width"));
            const float light=.55f+.40f*unit(seed(key,"light"));
            const vec3 radial(std::cos(a),std::sin(a),0), across(-std::sin(a),std::cos(a),0);
            const vec3 center=radial*radius+vec3(0,r.centerY,z);
            // Face the flight axis; reversed winding and handedness preserve
            // a consistent tangent basis for the inward-facing surface.
            const vec3 normal=-glm::normalize(glm::cross(across,vec3(0,0,1)));
            const vec4 color(light,light,light,1);
            const auto base=static_cast<std::uint32_t>(mesh.vertices.size());
            mesh.vertices.push_back({center-across*width-vec3(0,0,length*.5f),normal,{0,0},color,vec4(across,-1)});
            mesh.vertices.push_back({center+across*width-vec3(0,0,length*.5f),normal,{1,0},color,vec4(across,-1)});
            mesh.vertices.push_back({center+across*width+vec3(0,0,length*.5f),normal,{1,1},color,vec4(across,-1)});
            mesh.vertices.push_back({center-across*width+vec3(0,0,length*.5f),normal,{0,1},color,vec4(across,-1)});
            for(auto n:{0u,2u,1u,0u,3u,2u})mesh.indices.push_back(base+n);
        }
        finish(mesh);validate(mesh);
        auto& s=layers[layer];s.sourceFormat="PROCEDURAL";
        scene::MeshData out;out.name="courier-stars-"+std::to_string(layer);
        out.sourceHasNormals=out.sourceHasUv0=out.sourceHasTangents=out.sourceHasColors=true;
        out.vertices.reserve(mesh.vertices.size());
        for(const auto& v:mesh.vertices) {
            scene::Vertex p;p.position=v.position;p.normal=v.normal;p.uv=v.uv;p.color=v.color;p.tangent=v.tangent;
            out.vertices.push_back(p);
        }
        // Validation is complete and only the scene needs the indices now.
        out.indices=std::move(mesh.indices);
        scene::MaterialDef material;material.name=out.name;material.unlit=true;
        material.doubleSided=true;material.metallicFactor=0;material.roughnessFactor=1;
        scene::SceneObject object;object.name=out.name;object.mesh=0;object.material=0;object.castShadows=false;
        s.meshes.push_back(std::move(out));s.materials.push_back(std::move(material));s.objects.push_back(std::move(object));
        if(scene::validateScene(s).hasErrors())fail(ErrorCode::Geometry,"invalid courier star scene");
    }
    return layers;
#endif
}
} // namespace mgfx::proc2a
