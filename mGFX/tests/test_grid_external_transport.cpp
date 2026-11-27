#include "../3dEpiSculpTMorph/SculptureGridExternalTransport.h"
#include "../3dEpiSculpTMorph/SculptureGridOpenClDispatcher.h"
#include "../3dEpiSculpTMorph/SculptureProgram.h"
#include <mgfx/vk/Context.h>
#include <CL/cl.h>
#include <cassert>
#include <fstream>
#include <sstream>

using namespace epi_sculpt;

int main() {
    mgfx::vk::Context::CreateInfo cfg;
    mgfx::vk::Context vkContext(cfg);
    
    cl_uint numPlatforms;
    clGetPlatformIDs(0, nullptr, &numPlatforms);
    if (numPlatforms == 0) return 0;
    std::vector<cl_platform_id> platforms(numPlatforms);
    clGetPlatformIDs(numPlatforms, platforms.data(), nullptr);
    cl_platform_id platform = platforms[0];
    
    cl_uint numDevices;
    clGetDeviceIDs(platform, CL_DEVICE_TYPE_GPU, 0, nullptr, &numDevices);
    if (numDevices == 0) return 0;
    std::vector<cl_device_id> devices(numDevices);
    clGetDeviceIDs(platform, CL_DEVICE_TYPE_GPU, numDevices, devices.data(), nullptr);
    cl_device_id device = devices[0];
    
    cl_int err;
    cl_context_properties props[] = { CL_CONTEXT_PLATFORM, (cl_context_properties)platform, 0 };
    cl_context clCtx = clCreateContext(props, 1, &device, nullptr, nullptr, &err);
    assert(err == CL_SUCCESS);
    
    SculptureGridExternalTransport::Config gridConfig;
    gridConfig.gridResolution = 64;
    SculptureGridExternalTransport transport(vkContext, gridConfig);
    
    SculptureGridOpenClDispatcher dispatcher(clCtx, device, nullptr);
    
    std::ifstream ifs("/mnt/cstore/store/code/epiC/3dEpiSculpTMorph/kernels/SculptureGridTransform.cl");
    std::stringstream buffer;
    buffer << ifs.rdbuf();
    std::string kernelSrc = buffer.str();
    
    try {
        dispatcher.initializeKernel(kernelSrc.c_str());
    } catch(...) { assert(false); }
    
    auto importSlot = transport.exportOpenClImport(0);
    assert(importSlot != nullptr);
    assert(importSlot->memoryFd != -1);
    
    bool importSuccess = dispatcher.importExternalOutput(0, *importSlot);
    assert(importSuccess);
    
    SculptureProgramParams params;
    bool submitSuccess = dispatcher.submitGridTransform(params, 0.0f, 0.0f, 64, 0);
    assert(submitSuccess);
    
    clReleaseContext(clCtx);
    return 0;
}
