#include "island01/IslandViewCone.h"
#include <mgfx/math/Projection.h>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace epi::island01;
static void require(bool ok,const char* text) { if (!ok) throw std::runtime_error(text); }

int main() {
    try {
        mgfx::FrameViews frame;
        frame.count=2; frame.layout=mgfx::PresentationLayout::XR; frame.planarReflectionPlane=1.f;
        for (unsigned i=0;i<2;++i) {
            auto& v=frame.views[i]; v.eye={i ? .08f : -.08f,3.f,0.f};
            v.sceneExtent={1000,800};
            v.view=glm::lookAt(v.eye,v.eye+glm::vec3(0,0,-1),glm::vec3(0,1,0));
            v.unjitteredProjection=mgfx::math::perspectiveVkOffCenter(-.55f,.82f,.7f,-.6f,.1f,100.f);
            v.projection=v.unjitteredProjection;
            v.projection[2][0]+=.5f/1000.f;
        }
        const auto selected=islandViewFamily(frame,true);
        require(selected.bounded,"valid asymmetric family failed");
        require(islandViewFamilyCovers(selected,islandViewFamily(frame,false)),"family failed self coverage");
        for (unsigned i=0;i<2;++i) for (int x : {-1,1}) for (int y : {-1,1}) {
            const auto inv=glm::inverse(frame.views[i].unjitteredProjection*frame.views[i].view);
            auto point=inv*glm::vec4(float(x),float(y),.9f,1.f); point/=point.w;
            require(islandViewConeMayContain(selected.primary[i],glm::vec3(point),0),"primary corner lost");
            point.y=2.f*(*frame.planarReflectionPlane)-point.y;
            require(islandViewConeMayContain(selected.mirrored[i],glm::vec3(point),0),"mirror corner lost");
        }
        auto moved=frame;
        moved.views[1].eye.x+=.5f;
        moved.views[1].view=glm::lookAt(moved.views[1].eye,moved.views[1].eye+glm::vec3(0,0,-1),glm::vec3(0,1,0));
        require(islandViewFamilyCovers(selected,islandViewFamily(moved,false)),"small eye move escaped");
        moved.views[1].eye.x+=1.f;
        moved.views[1].view=glm::lookAt(moved.views[1].eye,moved.views[1].eye+glm::vec3(0,0,-1),glm::vec3(0,1,0));
        require(!islandViewFamilyCovers(selected,islandViewFamily(moved,false)),"escaped eye reused");
        moved=frame;
        moved.views[1].view=glm::lookAt(moved.views[1].eye,moved.views[1].eye+glm::vec3(.02f,0,-1),glm::vec3(0,1,0));
        require(islandViewFamilyCovers(selected,islandViewFamily(moved,false)),"small turn escaped");
        moved.views[1].view=glm::lookAt(moved.views[1].eye,moved.views[1].eye+glm::vec3(.12f,0,-1),glm::vec3(0,1,0));
        require(!islandViewFamilyCovers(selected,islandViewFamily(moved,false)),"escaped turn reused");
        moved=frame; moved.views[0].unjitteredProjection[2][0]+=.01f;
        moved.views[0].projection=moved.views[0].unjitteredProjection;
        require(!islandViewFamilyCovers(selected,islandViewFamily(moved,false)),"changed projection reused");
        moved=frame; moved.planarReflectionPlane=2.f;
        require(!islandViewFamilyCovers(selected,islandViewFamily(moved,false)),"changed plane reused");
        moved=frame; moved.views[0].projection[2][0]+=.1f;
        require(!islandViewFamily(moved,false).bounded,"excess projection jitter accepted");
        moved=frame; moved.views[0].eye.x=std::numeric_limits<float>::quiet_NaN();
        require(!islandViewFamily(moved,false).bounded,"nonfinite eye accepted");
        moved=frame; moved.count=0;
        const auto unknown=islandViewFamily(moved,true);
        require(!unknown.bounded && !islandViewFamilyCovers(selected,unknown),"unknown view rejected incorrectly");
        require(islandViewFamilyCovers(unknown,islandViewFamily(frame,false)),"unbounded selection not reusable");
        mgfx::pbr::LightSourceRegistry lights{};
        auto& spot=lights.slots[1];
        spot.kind=mgfx::pbr::LightKind::Spot; spot.castsShadow=true;
        spot.positionOrDirection={80.f,0.f,0.f}; spot.spotDirection={-1.f,0.f,0.f};
        spot.outerConeRadians=.25f; spot.rangeMeters=120.f;
        const mgfx::ShadowPassConfig config{};
        const auto atlas=mgfx::admitShadowAtlasLights(lights,config,true);
        require(atlas.selectedCount==1,"spot was not admitted");
        const auto atlasSelected=islandAtlasCasterFamily(atlas,4.0);
        const auto atlasCurrent=islandAtlasCasterFamily(atlas);
        require(!atlasSelected.unbounded && islandAtlasCasterFamilyCovers(atlasSelected,atlasCurrent),
                "admitted atlas volume failed coverage");
        const auto cascade=islandCasterEnvelope({0,0,0},30.0);
        const glm::vec3 offscreenCaster(70.f,0.f,0.f);
        require(!islandCasterMayIntersect(cascade,offscreenCaster,1.0) &&
                islandAtlasCasterMayIntersect(atlasSelected,offscreenCaster,1.0),
                "spot-only caster was lost");
        const auto inverse=glm::inverse(glm::dmat4(atlas.matrices[0]));
        for (int z : {0,1}) for (int y : {-1,1}) for (int x : {-1,1}) {
            auto corner=inverse*glm::dvec4(x,y,z,1); corner/=corner.w;
            const auto d=glm::dvec3(corner)-atlasCurrent.volumes[0].center;
            require(glm::length(d)<=atlasCurrent.volumes[0].radius,"atlas corner escaped sphere");
        }
        spot.positionOrDirection.x+=2.f;
        require(islandAtlasCasterFamilyCovers(atlasSelected,islandAtlasCasterFamily(
                    mgfx::admitShadowAtlasLights(lights,config,true))),"small atlas move escaped");
        spot.positionOrDirection.x+=8.f;
        require(!islandAtlasCasterFamilyCovers(atlasSelected,islandAtlasCasterFamily(
                    mgfx::admitShadowAtlasLights(lights,config,true))),"escaped atlas move reused");
        auto second=atlas; second.selectedCount=2; second.matrices[1]=glm::mat4(0.f);
        const auto invalid=islandAtlasCasterFamily(second);
        require(invalid.unbounded && islandAtlasCasterMayIntersect(invalid,{10000,0,0},1.0),
                "invalid atlas did not fail open");
        require(!islandAtlasCasterFamilyCovers(atlasSelected,invalid) &&
                islandAtlasCasterFamilyCovers(invalid,atlasCurrent),"invalid atlas reuse failed");
        mgfx::ShadowAtlasAdmission none{};
        require(!islandAtlasCasterMayIntersect(islandAtlasCasterFamily(none),offscreenCaster,1.0) &&
                !islandAtlasCasterFamilyCovers(islandAtlasCasterFamily(none),atlasCurrent),
                "empty atlas treated as bounded coverage");
        auto directional=atlas;
        directional.selectedCount=2;
        directional.matrices[1]=mgfx::math::orthoVk(-3.f,3.f,-3.f,3.f,.1f,20.f)*
            glm::lookAt(glm::vec3(0,0,100),glm::vec3(0,0,99),glm::vec3(0,1,0));
        require(islandAtlasCasterMayIntersect(islandAtlasCasterFamily(directional),{0,0,95},1.0),
                "extra directional atlas caster lost");
        require(!islandAtlasCasterFamilyCovers(atlasSelected,islandAtlasCasterFamily(directional)),
                "new atlas tile reused uncovered selection");
        lights.slots[2].kind=mgfx::pbr::LightKind::Point; lights.slots[2].castsShadow=true;
        const auto pointRequest=mgfx::admitShadowAtlasLights(lights,config,true);
        require(pointRequest.unsupportedCount==1 && pointRequest.selectedCount==1,
                "unsupported point shadow was treated as an atlas tile");
        std::cout << "actual view family contract passed\n";
    } catch(const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
