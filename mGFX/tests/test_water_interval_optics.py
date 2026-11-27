"""Execute production GLSL interval certificate and interface blend on CPU.

GLM supplies shader vector operations; this tests shader arithmetic and reject
cases, not GPU sampling, raster sample locations, or render-graph ordering.
"""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


def function(source, signature, occurrence=0):
    start = source.index(signature)
    for _ in range(occurrence):
        start = source.index(signature, start + len(signature))
    opening = source.index("{", start)
    depth = 1
    for end in range(opening + 1, len(source)):
        depth += (source[end] == "{") - (source[end] == "}")
        if not depth:
            return source[start:end + 1]
    raise AssertionError("unclosed shader function " + signature)


SHIM = r'''
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>
using glm::vec2;using glm::vec3;using glm::vec4;using glm::ivec2;using glm::mat4;
using glm::any;using glm::lessThanEqual;using glm::lessThan;using glm::greaterThanEqual;
using glm::isnan;using glm::isinf;using glm::dot;using glm::length;using glm::min;using glm::max;
using glm::clamp;using glm::sign;using std::isnan;using std::isinf;using std::abs;
using glm::greaterThan;using glm::notEqual;using glm::smoothstep;using glm::all;
struct sampler2D { int width; std::vector<vec2>* depths; };
int fetchCount=0;
int fastAccepts=0;
vec4 texelFetch(sampler2D image,ivec2 pixel,int) { ++fetchCount;return vec4((*image.depths)[pixel.y*image.width+pixel.x],0,0); }
'''


HARNESS = r'''
void require(bool ok,const char* why) { if(!ok)throw std::runtime_error(why); }
bool near(float a,float b) { return std::abs(a-b)<1e-5f; }
int main() {
    const mat4 inverse(1.0f);const ivec2 extent(8,8),pixel(4,4);
    const vec3 surface(0),ray(0,0,1),normal(0,0,-1);
    vec3 receiver;float nearDistance,farDistance;
    auto status=[&](vec2 depths,vec3 s=vec3(0),vec3 r=vec3(0,0,1),vec3 n=vec3(0,0,-1)) {
        return waterIntervalReceiverStatus(inverse,extent,pixel,depths,s,r,n,receiver,nearDistance,farDistance);
    };
    require(status(vec2(.5f,.5f))==2 && near(receiver.z,.5f) && near(nearDistance,.5f) && near(farDistance,.5f),"homogeneous interval");
    require(status(vec2(.5f,.51f))==2 && near(receiver.z,.505f),"bounded depth spread");
    require(status(vec2(.5f,.6f))==0,"large world discontinuity accepted");
    require(status(vec2(.5f,1.0f))==0 && status(vec2(1.0f))==0,"mixed/clear accepted");
    require(status(vec2(.6f,.5f))==0 && status(vec2(-.1f,.5f))==0,"malformed interval accepted");
    require(status(vec2(std::numeric_limits<float>::quiet_NaN(),.5f))==0 &&
            status(vec2(.5f,std::numeric_limits<float>::infinity()))==0,"nonfinite interval accepted");
    require(status(vec2(.5f),surface,-ray,normal)==1,"foreground accepted");
    require(status(vec2(.5f),surface,ray,-normal)==1,"above water plane accepted");
    // Center is below x=.20, but the pixel's right corner crosses that plane.
    require(status(vec2(.5f),vec3(.20f,0,0),ray,vec3(1,0,0))==1,"crossing corner accepted");
    mat4 horizon(1.0f);horizon[0][3]=8.0f;horizon[3][3]=-1.0f;
    require(waterIntervalReceiverStatus(horizon,extent,pixel,vec2(.5f),surface,ray,normal,receiver,nearDistance,farDistance)==0,"projective horizon accepted");
    auto compare=[&](mat4 inv,ivec2 size,ivec2 p,vec2 d,vec3 s,vec3 r,vec3 n) {
        vec3 fullReceiver,fastReceiver;float nearFull,farFull,unusedNear,unusedFar;
        int full=waterIntervalReceiverStatus(inv,size,p,d,s,r,n,fullReceiver,nearFull,farFull);
        int fast=waterIntervalReceiverStatusImpl(inv,size,p,d,s,r,n,false,fastReceiver,unusedNear,unusedFar);
        require(full==fast,"fast receiver admission differs from original");
        if(full==2)require(glm::length(fullReceiver-fastReceiver)<1e-5f,"fast representative differs");
    };
    // Realistic projective transforms, both homogeneous signs, and pixels at
    // several view depths; status with distance bounds remains the reference.
    const vec3 eye(0,5,5);
    mat4 view=glm::lookAt(eye,vec3(0),vec3(0,1,0));
    mat4 perspective=glm::perspective(glm::radians(62.0f),1.5f,.1f,100.0f);
    mat4 inversePerspective=glm::inverse(perspective*view);
    fastAccepts=0;
    for(int signValue : {1,-1}) for(int y : {4,13,29}) for(int x : {5,16,27}) for(float depthValue : {.30f,.70f,.95f}) {
        mat4 inv=inversePerspective*float(signValue);
        ivec2 p(x,y),size(32,32);vec2 pixelUV=(vec2(p)+.5f)/vec2(size);vec3 hit;
        require(reconstructMediaWorldPoint(inv,pixelUV,depthValue,hit),"perspective setup");
        vec3 direction=glm::normalize(hit-eye),water=eye+direction*.02f;
        compare(inv,size,p,vec2(depthValue,depthValue+1e-6f),water,direction,-direction);
    }
    require(fastAccepts>0,"fast shortcut was never exercised");
    fastAccepts=0;
    for(float delta : {-2e-7f,0.0f,2e-7f}) {
        compare(inverse,extent,pixel,vec2(.5f),vec3(0,0,.5f-(.001f+delta)),ray,normal);
        compare(inverse,extent,pixel,vec2(.5f),vec3(.25f+delta,0,0),ray,vec3(1,0,0));
    }
    require(fastAccepts==0,"near-threshold test bypassed the exact loop");
    compare(inverse,extent,pixel,vec2(.5f,1.0f),surface,ray,normal);
    compare(inverse,extent,pixel,vec2(1.0f),surface,ray,normal);
    compare(horizon,extent,pixel,vec2(.5f),surface,ray,normal);
    fastAccepts=0;
    compare(inverse,extent,pixel,vec2(.5f),vec3(0,0,-1e20f),ray,normal);
    require(fastAccepts==0,"extreme world coordinate bypassed exact loop");
    std::vector<vec2> depth(64,vec2(.5f));sampler2D image{8,&depth};ivec2 colorPixel;
    const vec2 uv(1.5f/4.0f,1.5f/4.0f);
    require(waterColorFootprintValid(inverse,image,extent,ivec2(4,4),uv,surface,ray,normal,true,colorPixel) &&
            colorPixel==ivec2(1,1),"valid interval color footprint");
    for(int y=2;y<=3;++y)for(int x=2;x<=3;++x) {
        depth[y*8+x]=vec2(.5f,1.0f);
        require(!waterColorFootprintValid(inverse,image,extent,ivec2(4,4),uv,surface,ray,normal,true,colorPixel),"mixed color footprint accepted");
        depth[y*8+x]=vec2(.5f);
    }
    depth[0]=vec2(.5f,1.0f);
    require(waterColorFootprintValid(inverse,image,extent,ivec2(4,4),uv,surface,ray,normal,true,colorPixel),"unrelated pixel rejected footprint");
    std::vector<vec2> oddDepth(35,vec2(.5f));sampler2D oddImage{7,&oddDepth};
    const vec2 oddUV(.5f,.25f);
    oddDepth[2]=vec2(.5f,1.0f);oddDepth[4]=vec2(.5f,1.0f);
    require(waterColorFootprintValid(inverse,oddImage,ivec2(7,5),ivec2(3,2),oddUV,surface,ray,normal,true,colorPixel),"odd zero-weight neighbors rejected");
    oddDepth[3]=vec2(.5f,1.0f);
    require(!waterColorFootprintValid(inverse,oddImage,ivec2(7,5),ivec2(3,2),oddUV,surface,ray,normal,true,colorPixel),"odd contributing mixed sample accepted");
    depth.assign(64,vec2(.5f));vec2 receiverUV;float travel;
    fetchCount=0;
    require(waterReceiverPathWithExtent(inverse,inverse,image,extent,vec2(.2f),surface,ray,normal,ray,true,receiverUV,travel) &&
            near(travel,.5f) && near(receiverUV.x,.5f) && fetchCount==2,"interval path valid and changed-pixel rechecked");
    fetchCount=0;
    require(waterReceiverPathWithExtent(inverse,inverse,image,extent,vec2(.55f),surface,ray,normal,ray,true,receiverUV,travel) &&
            fetchCount==1,"same-pixel interval not reused");
    depth[4*8+4]=vec2(.5f,1.0f);
    require(!waterReceiverPathWithExtent(inverse,inverse,image,extent,vec2(.2f),surface,ray,normal,ray,true,receiverUV,travel),"mixed refined path accepted");
    depth.assign(64,vec2(.5f));depth[1*8+1]=vec2(.5f,1.0f);
    require(!waterReceiverPathWithExtent(inverse,inverse,image,extent,vec2(.2f),surface,ray,normal,ray,true,receiverUV,travel),"mixed initial path accepted");
    depth.assign(64,vec2(.05f));float distance,weight;
    require(waterNearContactObservationStatus(inverse,image,extent,vec2(.55f),surface,ray,normal,true,distance,weight)==3 && near(distance,.05f),"interval contact");
    depth[4*8+4]=vec2(.05f,1.0f);
    require(waterNearContactObservationStatus(inverse,image,extent,vec2(.55f),surface,ray,normal,true,distance,weight)==0,"mixed contact accepted");
    require(waterIntervalColorCovered(vec4(.1f,.2f,.3f,1.0f)),"full coverage rejected");
    require(!waterIntervalColorCovered(vec4(.1f,.2f,.3f,.75f)) &&
            !waterIntervalColorCovered(vec4(.1f,.2f,.3f,std::numeric_limits<float>::quiet_NaN())),"partial/nonfinite color accepted");
    const vec3 destination(.3f,.6f,.9f),surfaceColor(.8f,.7f,.6f),reflected(.2f,.3f,.5f);
    auto blended=[&](vec4 v){return vec3(v)*v.a+destination*(1.0f-v.a);};
    vec4 identity=waterIntervalInterfaceFallback(surfaceColor,reflected,vec3(0),1.0f,0.0f);
    require(identity.a==0.0f && glm::length(blended(identity)-destination)<1e-6f,"disabled medium identity");
    vec4 reflection=waterIntervalInterfaceFallback(surfaceColor,reflected,vec3(0),1.0f,.2f);
    require(near(reflection.a,.2f) && glm::length(blended(reflection)-(.2f*reflected+.8f*destination))<1e-6f,"per-sample Fresnel");
    vec4 foam=waterIntervalInterfaceFallback(surfaceColor,reflected,vec3(0),.6f,.2f);
    require(near(foam.a,.52f) && glm::length(blended(foam)-(.4f*surfaceColor+.12f*reflected+.48f*destination))<1e-6f,"foam and destination blend");
    vec4 additive=waterIntervalInterfaceFallback(surfaceColor,reflected,vec3(.1f),.6f,.2f);
    require(glm::length(blended(additive)-(.4f*surfaceColor+.12f*reflected+vec3(.06f)+.48f*destination))<1e-6f,"lagoon direct energy");
}
'''


class WaterIntervalOptics(unittest.TestCase):
    def test_shader_arithmetic(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler unavailable")
        optics = (ROOT / "mGFX/shaders/lib/water_optics.glsl").read_text()
        medium = (ROOT / "mGFX/shaders/lib/media_depth.glsl").read_text()
        refraction = (ROOT / "mGFX/shaders/lib/mesh_refraction_volume.glsl").read_text()
        shortcut = function(optics, "bool waterIntervalFastAccept(")
        shortcut = shortcut.replace("return forwardMargin>forwardError && belowMargin>belowError;",
            "bool accepted=forwardMargin>forwardError && belowMargin>belowError; if (accepted) ++fastAccepts; return accepted;")
        code = "\n".join((function(medium, "bool reconstructMediaWorldPoint("),
                          function(optics, "bool projectWaterPoint("),
                          function(optics, "bool waterReceiverWithExtent("),
                          function(optics, "bool waterIntervalUnproject("),
                          shortcut,
                          function(optics, "int waterIntervalReceiverStatusImpl("),
                          function(optics, "int waterIntervalReceiverStatus("),
                          function(optics, "bool waterReceiverWithExtent(", 1),
                          function(optics, "int waterNearContactObservationStatus("),
                          function(optics, "int waterNearContactObservationStatus(", 1),
                          function(optics, "int waterBlitLowerTexel("),
                          function(optics, "bool waterColorFootprintValid("),
                          function(optics, "bool waterColorFootprintValid(", 1),
                          function(optics, "bool waterIntervalColorCovered("),
                          function(optics, "bool waterReceiverPathWithExtent("),
                          function(optics, "bool waterReceiverPathWithExtent(", 1),
                          function(refraction, "vec4 waterIntervalInterfaceFallback(")))
        code = re.sub(r"\bout (vec2|vec3|float|ivec2) (\w+)", r"\1& \2", code).replace("h.xyz", "vec3(h)").replace("clip.xyz", "vec3(clip)").replace("ndc.xy", "vec2(ndc)").replace("magnitude.xyz", "vec3(magnitude)")
        code = code.replace("texelFetch(opaqueDepthMap,pixel,0).rg", "vec2(texelFetch(opaqueDepthMap,pixel,0))")
        code = re.sub(r"(?<![\w.])\d+\.\d+(?:[eE][+-]?\d+)?(?![\w.])", lambda m: m.group(0) + "f", code)
        with tempfile.TemporaryDirectory(prefix="water-interval-", dir=ROOT / "mGFX/tests") as tmp:
            path = Path(tmp)
            (path / "test.cpp").write_text(SHIM + code + HARNESS)
            subprocess.run([compiler,"-std=c++20","-Wall","-Wextra","-Werror",
                            "-I",str(ROOT / "mGFX/build/_deps/glm-src"),str(path / "test.cpp"),"-o",str(path / "test")],check=True)
            subprocess.run([str(path / "test")],check=True)


if __name__ == "__main__":
    unittest.main()
