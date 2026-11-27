#include "app/DesktopInspectionView.h"
#include "mgfx/math/Projection.h"

#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <iostream>

#define CHECK(expr) do { if (!(expr)) { \
    std::cerr << "desktop inspection view contract: line " << __LINE__ << ": " #expr "\n"; \
    std::abort(); \
} } while (false)

namespace {
bool near(float a, float b) { return std::fabs(a - b) < 1.e-5f; }
bool sameVec(const mgfx::math::vec3& a, const mgfx::math::vec3& b) {
    return near(a.x,b.x) && near(a.y,b.y) && near(a.z,b.z);
}
}

int main() {
    using mdojo::DesktopInspectionView;
    mgfx::Camera input;
    input.eye={3.f,2.f,1.f}; input.target={2.f,1.f,-4.f};
    input.up={0.f,1.f,.125f}; input.fovYRad=.9f; input.znear=.2f; input.zfar=80.f;
    input.xrWorldFromTracking[3][0]=3.25f;
    const auto front=mdojo::desktopInspectionView(input,DesktopInspectionView::Front);
    CHECK(sameVec(front.eye,input.eye)); CHECK(sameVec(front.target,input.target));
    CHECK(sameVec(front.up,input.up)); CHECK(front.fovYRad==input.fovYRad);
    CHECK(front.znear==input.znear && front.zfar==input.zfar);
    for(const auto view : {DesktopInspectionView::ObliqueLeft, DesktopInspectionView::ObliqueRight,
                           DesktopInspectionView::Near}) {
        const auto camera=mdojo::desktopInspectionView(input,view);
        CHECK(sameVec(camera.up,input.up)); CHECK(camera.fovYRad==input.fovYRad);
        CHECK(camera.znear==input.znear && camera.zfar==input.zfar);
        CHECK(camera.xrWorldFromTracking[3][0]==3.25f);
        CHECK(std::isfinite(camera.eye.x) && std::isfinite(camera.eye.y) && std::isfinite(camera.eye.z));
        CHECK(std::isfinite(camera.target.x) && std::isfinite(camera.target.y) && std::isfinite(camera.target.z));
        CHECK(glm::length(camera.target-camera.eye)>.1f);
    }
    const auto left=mdojo::desktopInspectionView(input,DesktopInspectionView::ObliqueLeft);
    const auto right=mdojo::desktopInspectionView(input,DesktopInspectionView::ObliqueRight);
    CHECK(sameVec(left.eye,{0.f,1.75f,.3f})); CHECK(sameVec(left.eye,right.eye));
    CHECK(near(left.target.x-left.eye.x,-.5f)); CHECK(near(right.target.x-right.eye.x,.5f));
    CHECK(near(left.target.z-left.eye.z,-.8660254f)); CHECK(near(right.target.z-right.eye.z,-.8660254f));
    const auto close=mdojo::desktopInspectionView(input,DesktopInspectionView::Near);
    CHECK(sameVec(close.eye,{0.f,1.75f,-7.5f})); CHECK(sameVec(close.target,{0.f,1.75f,-10.5f}));
    const auto overhead=mdojo::desktopInspectionView(input,DesktopInspectionView::Birdseye);
    CHECK(sameVec(overhead.eye,{0.f,32.f,0.f}));
    CHECK(sameVec(overhead.target,{0.f,0.f,0.f}));
    CHECK(sameVec(overhead.up,{0.f,0.f,-1.f}));
    CHECK(glm::length(glm::cross(overhead.target-overhead.eye,overhead.up)) > 1.f);
    CHECK(overhead.fovYRad==input.fovYRad);
    CHECK(overhead.znear==input.znear && overhead.zfar==input.zfar);
    CHECK(overhead.xrWorldFromTracking==input.xrWorldFromTracking);
    // All eight corners of the default square-room review envelope must fit,
    // including the highest roof edge (the tightest perspective bound).
    for (const float aspect : {16.f/9.f,1.f}) {
        const auto vp=mgfx::math::perspectiveVk(overhead.fovYRad,aspect,overhead.znear,overhead.zfar)*
            mgfx::math::lookAt(overhead.eye,overhead.target,overhead.up);
        for (unsigned column=0;column<4;++column)for(unsigned row=0;row<4;++row)
            CHECK(std::isfinite(vp[column][row]));
        for (const float x : {-12.f,12.f})for(const float y : {-2.f,5.f})for(const float z : {-12.f,12.f}) {
            const auto clip=vp*mgfx::math::vec4(x,y,z,1.f);
            CHECK(std::isfinite(clip.w) && clip.w>0.f);
            CHECK(std::abs(clip.x)<clip.w && std::abs(clip.y)<clip.w);
            CHECK(clip.z>0.f && clip.z<clip.w);
        }
        // Equal metre lengths along X/Z must have equal pixel lengths even
        // though a non-square viewport has different normalized coordinates.
        const auto horizontal=vp*mgfx::math::vec4(12.f,0.f,0.f,1.f);
        const auto vertical=vp*mgfx::math::vec4(0.f,0.f,-12.f,1.f);
        CHECK(near(std::abs(horizontal.x/horizontal.w)*aspect,std::abs(vertical.y/vertical.w)));
    }
    const auto invalid=mdojo::desktopInspectionView(input,static_cast<DesktopInspectionView>(-1));
    CHECK(sameVec(invalid.eye,input.eye)); CHECK(sameVec(invalid.target,input.target));
    CHECK(sameVec(input.eye,{3.f,2.f,1.f})); // source value remains unchanged
    CHECK(sameVec(input.up,{0.f,1.f,.125f}));
}
