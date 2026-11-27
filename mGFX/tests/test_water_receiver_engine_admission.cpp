// Executes the production Engine admission body with lightweight native-view fakes.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
using VkDeviceSize = std::uint64_t;
constexpr std::uint64_t VK_WHOLE_SIZE = ~std::uint64_t(0), VK_NULL_HANDLE = 0;
namespace math { struct vec2 { float x,y; vec2(float x_,float y_):x(x_),y(y_){} }; }
struct Vec3 { float x=0,y=0,z=0; float operator[](unsigned i)const{return i==0?x:i==1?y:z;} };
struct Vec4 { float x=0,y=0,z=0,w=0; float operator[](unsigned i)const{return i==0?x:i==1?y:i==2?z:w;} };
struct FakeEngine;
struct Binding {std::uint64_t buffer=1,offset=0,range=1024;};
struct View {
    Binding info{}; bool valid=true; bool retainOk=true; int* count=nullptr;
    bool validFor(FakeEngine&) const {return valid;}
    bool retain(FakeEngine&) const {if(count)++*count;return retainOk;}
    Binding binding() const {return info;}
};
struct WaterReceiverSurface {
    View vertices,indices; std::string vertexResourceName,indexResourceName;
    Vec4 grid; std::uint32_t nx=0,nz=0,indicesPerCell=0,vertexCount=0,indexCount=0;
    Vec3 extinctionPerMetre; float ior=1.333f;
};
using WaterReceiverSurfaces=std::array<WaterReceiverSurface,2>;
struct Loop {bool active=true; bool frameActive()const{return active;}};
struct Limits {std::uint64_t minStorageBufferOffsetAlignment=16,maxStorageBufferRange=4096;};
struct Properties {Limits limits;};
struct Device {Properties props; const Properties& properties()const{return props;}};
struct Context {Device d; const Device& device()const{return d;}};
struct FakeEngine {
    Loop loop; Context context; Loop* m_loop=&loop; Context* m_ctx=&context;
    WaterReceiverSurfaces m_waterReceiverSurfaces{};
    bool setWaterReceiverSurfaces(const WaterReceiverSurfaces& surfaces);
};
#include "water_receiver_engine_admission.inc"

void require(bool b,const char* message) {if(!b)throw std::runtime_error(message);}
WaterReceiverSurface valid(int& retains) {
    WaterReceiverSurface s; s.nx=s.nz=3;s.indicesPerCell=6;s.vertexCount=9;s.indexCount=24;
    s.grid={0,0,1,1};s.extinctionPerMetre={0.1f,0,0};s.ior=1.333f;
    s.vertexResourceName="vertices";s.indexResourceName="indices";
    s.vertices.count=&retains;s.indices.count=&retains;
    return s;
}
int main() try {
    int retains=0; FakeEngine e;
    WaterReceiverSurfaces s{}; s[0]=valid(retains);s[0].extinctionPerMetre={0,0,0};
    require(!e.setWaterReceiverSurfaces(s) && retains==0 && !e.m_waterReceiverSurfaces[0].nx,
            "neutral receiver must not retain or report admission");
    s[1]=valid(retains); // Neutral overlap must not suppress the absorbing body.
    require(e.setWaterReceiverSurfaces(s) && retains==2 && !e.m_waterReceiverSurfaces[0].nx &&
            e.m_waterReceiverSurfaces[1].nx==3,"neutral overlap suppressed absorbing body");
    s[0]={}; s[1]=valid(retains);retains=0;
    s[1].ior=MGFX_WATER_REFRACTION_IOR_EXCLUSIVE_MIN;
    require(!e.setWaterReceiverSurfaces(s) && retains==0 && !e.m_waterReceiverSurfaces[1].nx,
            "shader cutoff IOR must be rejected before retention");
    s[1].ior=std::nextafter(MGFX_WATER_REFRACTION_IOR_EXCLUSIVE_MIN,
                            std::numeric_limits<float>::infinity());
    require(e.setWaterReceiverSurfaces(s) && retains==2,
            "first supported IOR must be admitted");
    s[0]={}; s[1].vertices.info.offset=1; retains=0;
    require(!e.setWaterReceiverSurfaces(s) && retains==0 && !e.m_waterReceiverSurfaces[1].nx,
            "unaligned descriptor was admitted");
    s[1]=valid(retains);s[1].indices.info.range=8192;
    require(!e.setWaterReceiverSurfaces(s) && retains==0,"oversize descriptor was admitted");
    s[1]=valid(retains);s[1].grid.z=std::numeric_limits<float>::max();
    require(!e.setWaterReceiverSurfaces(s) && retains==0,"overflowing grid endpoint was admitted");
    s[1]=valid(retains);e.loop.active=false;
    require(!e.setWaterReceiverSurfaces(s) && retains==0,"inactive frame was admitted");
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
