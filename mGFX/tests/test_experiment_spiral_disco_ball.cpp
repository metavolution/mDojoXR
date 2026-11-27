#include "ExperimentSpiralDiscoBallProducer.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <vector>
#define CHECK(x) do { if (!(x)) { std::cerr << "failed " << __LINE__ << ": " #x "\n"; std::abort(); } } while (false)
namespace {
using namespace epi_sculpt;
using namespace experiment_spiral_disco_ball_gpu_abi;
struct Circle { double x,y,r; std::array<double,3> rgb; };
// Independent scalar interpretation of the supplied JavaScript. No tiling or
// GPU helper is reused; all circles composite in the source's painter order.
std::vector<Circle> referenceCircles(const SpiralDiscoBallDescriptorGpu& d, std::uint64_t step) {
    constexpr double pi = 3.14159265358979323846;
    const double f = static_cast<double>(step) + 1.0;
    const auto colorFrame = (step % 391680ULL + 1U) % 391680ULL;
    std::vector<Circle> circles;
    const double scale = std::min(d.width,d.height) / 500.0;
    for (unsigned m=0; m<=d.segments; ++m) {
        const double t=pi*m/d.segments;
        for (unsigned j=0; j<d.segments; ++j) {
            const double angle=2.0*m+std::fmod(f/220.0*d.rotationSpeed,2*pi)-pi+2*pi*j/d.segments;
            const double y=std::sin(t)*std::sin(angle);
            const auto q=(colorFrame+j)*m;
            circles.push_back({d.width/2.0+scale*d.radius*std::sin(t)*std::cos(angle),
                d.height/2.0+scale*d.projection*d.radius*(y+std::cos(t)),
                scale*d.dotScale*(2.5+2*y),
                {static_cast<double>(q%1530)/6.0,static_cast<double>((q/3)&255U),
                 static_cast<double>((q/2)&255U)}});
        }
    }
    return circles;
}
void checkPixels(const std::vector<ExperimentRgba8Pixel>& pixels,
    const SpiralDiscoBallDescriptorGpu& d,std::uint64_t step) {
    const auto circles=referenceCircles(d,step);
    CHECK(pixels.size()==*cellCount(d));
    for (unsigned y=0;y<d.height;++y) for(unsigned x=0;x<d.width;++x) {
        std::array<double,3> rgb{};
        for (const auto& c:circles) {
            const double dx=x+.5-c.x,dy=y+.5-c.y;
            if (std::abs(dx)>c.r+.5 || std::abs(dy)>c.r+.5) continue;
            const double a=std::clamp(std::sqrt(dx*dx+dy*dy)-c.r+.5,0.0,1.0);
            const double coverage=1-a*a*(3-2*a);
            for(unsigned k=0;k<3;++k) rgb[k]=rgb[k]*(1-coverage)+c.rgb[k]*coverage;
        }
        const auto& actual=pixels[y*d.width+x];
        for(unsigned k=0;k<3;++k) {
            if(std::abs(static_cast<int>(actual[k])-std::lround(rgb[k]))>2) {
                std::cerr<<"pixel "<<x<<','<<y<<" channel "<<k<<" expected "<<rgb[k]
                    <<" got "<<static_cast<int>(actual[k])<<" step "<<step<<'\n';
                CHECK(false);
            }
        }
        CHECK(actual[3]==255);
    }
}
struct Context { cl_context value=nullptr; ~Context(){ if(value) clReleaseContext(value); } };
}
int main(int argc,char** argv) {
    using namespace epi_sculpt;
    using namespace experiment_spiral_disco_ball_gpu_abi;
    SpiralDiscoBallDescriptorGpu d{};
    CHECK(isValid(d) && *cellCount(d)==250000U);
    auto bad=d;bad.segments=65U;CHECK(!isValid(bad));
    bad=d;bad.height=0;CHECK(!cellCount(bad));
    bad=d;bad.radius=std::numeric_limits<float>::quiet_NaN();CHECK(!isValid(bad));
    ExperimentSpiralDiscoBallProducer p;
    CHECK(!p.produce(0));
    CHECK(!p.setRouteParameter("missing",1));
    CHECK(!p.setRouteParameter("radius",std::numeric_limits<float>::infinity()));
    CHECK(p.setRouteParameter("segments",100) && p.fieldDescriptor().segments==64);
    CHECK(p.adjustRouteParameter(0,-29) && p.fieldDescriptor().segments==35);
    CHECK(!p.adjustRouteParameter(5,1));
    cl_uint n=0;
    if(clGetPlatformIDs(0,nullptr,&n)!=CL_SUCCESS || !n) return 77;
    std::vector<cl_platform_id> platforms(n);
    CHECK(clGetPlatformIDs(n,platforms.data(),nullptr)==CL_SUCCESS);
    cl_device_id device=nullptr;
    for(auto platform:platforms) {
        if(clGetDeviceIDs(platform,CL_DEVICE_TYPE_ALL,1,&device,nullptr)==CL_SUCCESS) break;
        device=nullptr;
    }
    if(!device) return 77;
    cl_int error=CL_SUCCESS;
    Context context{clCreateContext(nullptr,1,&device,nullptr,nullptr,&error)};
    CHECK(error==CL_SUCCESS && context.value);
    const auto kernel=std::filesystem::path(MGFX_EPI_RESOURCE_ROOT)/"3dEpiSculpTMorph/kernels/ExperimentSpiralDiscoBall.cl";
    ExperimentSpiralDiscoBallOpenClDispatcher dispatcher(context.value,device);
    dispatcher.initializeKernel(kernel.string());
    std::vector<ExperimentRgba8Pixel> pixels;
    for(auto extent:{std::array{1U,1U},std::array{63U,49U},std::array{500U,500U}}) {
        d={};d.width=extent[0];d.height=extent[1];
        dispatcher.configure(d);
        for(std::uint64_t step:{0ULL,219ULL,391679ULL}) {
            dispatcher.setFrame(step);CHECK(dispatcher.advance());
            dispatcher.readback(pixels);checkPixels(pixels,d,step);
        }
    }
    d.width=79;d.height=67;d.segments=64;d.dotScale=3;d.rotationSpeed=0;
    dispatcher.configure(d);dispatcher.setFrame(std::numeric_limits<std::uint64_t>::max());
    CHECK(dispatcher.advance());dispatcher.readback(pixels);
    checkPixels(pixels,d,std::numeric_limits<std::uint64_t>::max());
    bad=d;bad.width=0;bool rejected=false;
    try {dispatcher.configure(bad);}catch(const std::invalid_argument&){rejected=true;}
    CHECK(rejected && dispatcher.advance());
    CHECK(p.initializeOpenCl(context.value,device,kernel.string()));
    CHECK(p.produce(0));auto delivery=p.acquireLatest();
    CHECK(delivery && delivery->manifest->isConsumable());
    CHECK(manifestSatisfiesRequirements(*delivery->manifest,*findAvailableExperimentCatalogEntry("spiralDiscoBall")));
    const auto generation=delivery->generation;
    CHECK(p.release(*delivery));
    CHECK(!p.reloadKernel(kernel.string()+".missing"));
    CHECK(!p.reloadKernel((kernel.parent_path()/"ExperimentWoven.cl").string()));
    CHECK(p.produce(60));delivery=p.acquireLatest();
    CHECK(delivery && delivery->generation==generation+1);
    CHECK(p.release(*delivery));
    p.reset(2,42);CHECK(p.produce(61));delivery=p.acquireLatest();
    CHECK(delivery && delivery->generation==generation+2);
    CHECK(delivery->manifest->resetEpoch==2 && delivery->manifest->sourceStateIdentity==42);
    CHECK(p.release(*delivery));
    if(argc>1) {
        d={};dispatcher.configure(d);dispatcher.setFrame(219);CHECK(dispatcher.advance());
        dispatcher.readback(pixels);std::ofstream out(argv[1],std::ios::binary);
        out<<"P6\n"<<d.width<<' '<<d.height<<"\n255\n";
        for(const auto& c:pixels) out.write(reinterpret_cast<const char*>(c.data()),3);
        CHECK(out.good());
    }
    std::cout<<"spiralDiscoBall OpenCL/reference and producer checks passed\n";
}
