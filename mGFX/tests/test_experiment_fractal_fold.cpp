#include "ExperimentFractalFoldProducer.h"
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
using namespace experiment_fractal_fold_gpu_abi;
// Independent double scalar interpretation: direct scale product, scalar folds,
// piecewise HSV (no GPU functions or logarithmic-scale recurrence reused).
std::array<double,3> reference(const FractalFoldDescriptorGpu& d,unsigned x,unsigned y,double time) {
    const double u=(x+.5-.5*d.width)/d.height;
    const double v=(d.height-y-.5-.5*d.height)/d.height+d.verticalOffset;
    const double a=time*d.rotationSpeed,cs=std::cos(a),sn=std::sin(a);
    double g=0;std::array<double,3> rgb{};
    const auto nonzero=[](double n){return std::copysign(std::max(std::abs(n),1e-6),n);};
    for(unsigned j=0;j<d.marchSteps;++j) {
        double px=sn*(g-.4)+cs*u,py=v,pz=cs*(g-.4)-sn*u,scale=1;
        for(unsigned k=0;k<d.folds;++k) {
            const double e=std::max(1.002,8/std::max(px*px+py*py+pz*pz,1e-12));
            scale*=e;
            px=2-std::abs(std::abs(px)*e-4);
            py=8-std::abs(std::abs(py)*e-1.3);
            pz=2.5-std::abs(std::abs(pz)*e-4);
        }
        const double radius=std::hypot(px,pz),divisor=nonzero(py);
        g+=(radius-divisor*std::floor(radius/divisor))/scale;
        const double value=std::log(scale)/nonzero(g)/1e4,saturation=4.3-py;
        // Hue .6 lies in sector 3: RGB=(1-s, 1-.6s, 1)*value.
        rgb[0]+=value*(1-saturation);rgb[1]+=value*(1-.6*saturation);rgb[2]+=value;
    }
    for(auto& c:rgb)c=std::clamp(c*d.exposure,0.0,1.0)*255;
    return rgb;
}
struct Context { cl_context value=nullptr; ~Context(){if(value) clReleaseContext(value);} };
}
int main(int argc,char** argv) {
    using namespace epi_sculpt;
    using namespace experiment_fractal_fold_gpu_abi;
    FractalFoldDescriptorGpu d{};
    CHECK(isValid(d) && *cellCount(d)==640U*360U);
    auto bad=d;bad.folds=21;CHECK(!isValid(bad));
    bad=d;bad.height=0;CHECK(!cellCount(bad));
    bad=d;bad.exposure=std::numeric_limits<float>::quiet_NaN();CHECK(!isValid(bad));
    ExperimentFractalFoldProducer p;
    CHECK(!p.produce(0));CHECK(!p.setRouteParameter("missing",1));
    CHECK(!p.setRouteParameter("exposure",std::numeric_limits<float>::infinity()));
    CHECK(p.setRouteParameter("folds",100) && p.fieldDescriptor().folds==20);
    CHECK(p.adjustRouteParameter(1,-4) && p.fieldDescriptor().folds==16);
    CHECK(!p.adjustRouteParameter(5,1));
    cl_uint n=0;if(clGetPlatformIDs(0,nullptr,&n)!=CL_SUCCESS || !n)return 77;
    std::vector<cl_platform_id> platforms(n);CHECK(clGetPlatformIDs(n,platforms.data(),nullptr)==CL_SUCCESS);
    cl_device_id device=nullptr;
    for(auto platform:platforms) {
        if(clGetDeviceIDs(platform,CL_DEVICE_TYPE_ALL,1,&device,nullptr)==CL_SUCCESS)break;
        device=nullptr;
    }
    if(!device)return 77;
    cl_int error=CL_SUCCESS;Context context{clCreateContext(nullptr,1,&device,nullptr,nullptr,&error)};
    CHECK(error==CL_SUCCESS && context.value);
    const auto kernel=std::filesystem::path(MGFX_EPI_RESOURCE_ROOT)/"3dEpiSculpTMorph/kernels/ExperimentFractalFold.cl";
    ExperimentFractalFoldOpenClDispatcher dispatcher(context.value,device);
    dispatcher.initializeKernel(kernel.string());
    std::vector<ExperimentRgba8Pixel> pixels;
    // Low-depth comparisons isolate the formula without amplifying floating
    // point differences through the full chaotic 16-fold recurrence.
    for(auto extent:{std::array{1U,1U},std::array{63U,49U}}) {
        d={};d.width=extent[0];d.height=extent[1];d.marchSteps=4;d.folds=2;
        dispatcher.configure(d);
        for(float time:{0.0f,1.25f,3.5f}) {
            dispatcher.setTime(time);CHECK(dispatcher.advance());dispatcher.readback(pixels);
            CHECK(pixels.size()==*cellCount(d));
            for(unsigned y=0;y<d.height;++y)for(unsigned x=0;x<d.width;++x) {
                const auto expected=reference(d,x,y,time);const auto& actual=pixels[y*d.width+x];
                for(unsigned k=0;k<3;++k)CHECK(std::abs(int(actual[k])-std::lround(expected[k]))<=2);
                CHECK(actual[3]==255);
            }
        }
    }
    d={};d.width=79;d.height=67;dispatcher.configure(d);dispatcher.setTime(0);
    CHECK(dispatcher.advance());dispatcher.readback(pixels);const auto first=pixels;
    CHECK(std::any_of(pixels.begin(),pixels.end(),[](auto c){return c[0]||c[1]||c[2];}));
    CHECK(dispatcher.advance());dispatcher.readback(pixels);CHECK(pixels==first);
    dispatcher.setTime(1);CHECK(dispatcher.advance());dispatcher.readback(pixels);CHECK(pixels!=first);
    for(auto c:pixels)CHECK(c[3]==255);
    d.exposure=0;d.marchSteps=128;d.folds=20;dispatcher.configure(d);
    CHECK(dispatcher.advance());dispatcher.readback(pixels);
    for(auto c:pixels)CHECK(c[0]==0 && c[1]==0 && c[2]==0 && c[3]==255);
    bad=d;bad.width=0;bool rejected=false;
    try{dispatcher.configure(bad);}catch(const std::invalid_argument&){rejected=true;}
    CHECK(rejected && dispatcher.advance());
    CHECK(p.initializeOpenCl(context.value,device,kernel.string()));
    CHECK(p.produce(0));auto delivery=p.acquireLatest();
    CHECK(delivery && delivery->manifest->isConsumable());
    CHECK(manifestSatisfiesRequirements(*delivery->manifest,*findAvailableExperimentCatalogEntry("fractalFold")));
    const auto generation=delivery->generation;CHECK(p.release(*delivery));
    CHECK(!p.reloadKernel(kernel.string()+".missing"));
    CHECK(!p.reloadKernel((kernel.parent_path()/"ExperimentWoven.cl").string()));
    CHECK(p.produce(60));delivery=p.acquireLatest();CHECK(delivery && delivery->generation==generation+1);
    CHECK(p.release(*delivery));p.reset(2,42);CHECK(p.produce(61));delivery=p.acquireLatest();
    CHECK(delivery && delivery->generation==generation+2);
    CHECK(delivery->manifest->resetEpoch==2 && delivery->manifest->sourceStateIdentity==42);
    CHECK(p.release(*delivery));
    if(argc>1) {
        d={};dispatcher.configure(d);dispatcher.setTime(1.0f);CHECK(dispatcher.advance());dispatcher.readback(pixels);
        std::ofstream out(argv[1],std::ios::binary);out<<"P6\n"<<d.width<<' '<<d.height<<"\n255\n";
        for(const auto& c:pixels)out.write(reinterpret_cast<const char*>(c.data()),3);
        CHECK(out.good());
    }
    std::cout<<"fractalFold OpenCL/reference and producer checks passed\n";
}
