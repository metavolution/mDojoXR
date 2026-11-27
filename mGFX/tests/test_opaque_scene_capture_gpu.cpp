// Headless mip-content oracle for the production capture recorder. It does not
// exercise Engine, RenderGraph, descriptor sampling, or window presentation.
#include "OpaqueSceneCaptureRecording.h"
#include <glm/gtc/packing.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

static void check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string(what) + ": " + std::to_string(result));
}
#define VK_CHECK(x) check((x), #x)

struct Context {
    VkInstance instance{}; VkDebugUtilsMessengerEXT messenger{};
    VkPhysicalDevice physical{}; VkDevice device{}; VkQueue queue{};
    VkCommandPool pool{}; VkPhysicalDeviceMemoryProperties memory{};
    std::uint32_t family=0, validationErrors=0; bool validation=false;
    static VKAPI_ATTR VkBool32 VKAPI_CALL debug(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
            VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data, void* user) {
        if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
            ++static_cast<Context*>(user)->validationErrors;
            std::cerr << "validation error: " << data->pMessage << '\n';
        }
        return VK_FALSE;
    }
    ~Context() {
        if (device) { vkDeviceWaitIdle(device); if (pool) vkDestroyCommandPool(device,pool,nullptr); vkDestroyDevice(device,nullptr); }
        if (messenger) {
            auto destroy=reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance,"vkDestroyDebugUtilsMessengerEXT"));
            if (destroy) destroy(instance,messenger,nullptr);
        }
        if (instance) vkDestroyInstance(instance,nullptr);
    }
    std::uint32_t memoryType(std::uint32_t bits,VkMemoryPropertyFlags flags) const {
        for (std::uint32_t i=0;i<memory.memoryTypeCount;++i)
            if ((bits & (1u<<i)) && (memory.memoryTypes[i].propertyFlags & flags)==flags) return i;
        throw std::runtime_error("required memory type unavailable");
    }
    void init() {
        std::uint32_t n=0; VK_CHECK(vkEnumerateInstanceLayerProperties(&n,nullptr));
        std::vector<VkLayerProperties> layers(n); VK_CHECK(vkEnumerateInstanceLayerProperties(&n,layers.data()));
        validation=std::any_of(layers.begin(),layers.end(),[](const auto& l){return std::strcmp(l.layerName,"VK_LAYER_KHRONOS_validation")==0;});
        n=0; VK_CHECK(vkEnumerateInstanceExtensionProperties(nullptr,&n,nullptr));
        std::vector<VkExtensionProperties> extensions(n); VK_CHECK(vkEnumerateInstanceExtensionProperties(nullptr,&n,extensions.data()));
        bool debugUtils=std::any_of(extensions.begin(),extensions.end(),[](const auto& e){return std::strcmp(e.extensionName,VK_EXT_DEBUG_UTILS_EXTENSION_NAME)==0;});
        if (validation && !debugUtils) throw std::runtime_error("validation layer present but debug-utils reporting unavailable");
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.pApplicationName="opaque-capture-mip-oracle"; app.apiVersion=VK_API_VERSION_1_3;
        const char* layer="VK_LAYER_KHRONOS_validation"; const char* extension=VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
        VkDebugUtilsMessengerCreateInfoEXT dbg{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        dbg.messageSeverity=VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        dbg.messageType=VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        dbg.pfnUserCallback=debug; dbg.pUserData=this;
        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ci.pApplicationInfo=&app;
        if (validation) { ci.enabledLayerCount=1; ci.ppEnabledLayerNames=&layer; ci.enabledExtensionCount=1; ci.ppEnabledExtensionNames=&extension; ci.pNext=&dbg; }
        VK_CHECK(vkCreateInstance(&ci,nullptr,&instance));
        if (validation) {
            auto create=reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance,"vkCreateDebugUtilsMessengerEXT"));
            if (!create) throw std::runtime_error("debug messenger entry point unavailable");
            VK_CHECK(create(instance,&dbg,nullptr,&messenger));
        }
        n=0; VK_CHECK(vkEnumeratePhysicalDevices(instance,&n,nullptr));
        std::vector<VkPhysicalDevice> devices(n); VK_CHECK(vkEnumeratePhysicalDevices(instance,&n,devices.data()));
        for (auto candidate:devices) {
            VkPhysicalDeviceProperties p{}; vkGetPhysicalDeviceProperties(candidate,&p);
            if (p.apiVersion<VK_API_VERSION_1_3 || (p.deviceType!=VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU && p.deviceType!=VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)) continue;
            VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
            VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; features.pNext=&f13;
            vkGetPhysicalDeviceFeatures2(candidate,&features); if (!f13.synchronization2) continue;
            VkFormatProperties fp{}; vkGetPhysicalDeviceFormatProperties(candidate,VK_FORMAT_R16G16B16A16_SFLOAT,&fp);
            constexpr VkFormatFeatureFlags needed=VK_FORMAT_FEATURE_TRANSFER_SRC_BIT|VK_FORMAT_FEATURE_TRANSFER_DST_BIT|
                VK_FORMAT_FEATURE_BLIT_SRC_BIT|VK_FORMAT_FEATURE_BLIT_DST_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT|
                VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
            if ((fp.optimalTilingFeatures&needed)!=needed) continue;
            std::uint32_t count=0; vkGetPhysicalDeviceQueueFamilyProperties(candidate,&count,nullptr);
            std::vector<VkQueueFamilyProperties> queues(count); vkGetPhysicalDeviceQueueFamilyProperties(candidate,&count,queues.data());
            for (std::uint32_t i=0;i<count;++i) if (queues[i].queueCount && (queues[i].queueFlags&VK_QUEUE_GRAPHICS_BIT)) {
                physical=candidate; family=i; std::cout << "device=" << p.deviceName << " validation=" << (validation?"enabled":"unavailable") << '\n'; break;
            }
            if (physical) break;
        }
        if (!physical) throw std::runtime_error("no hardware Vulkan 1.3 device with sync2 and RGBA16F linear blit support");
        vkGetPhysicalDeviceMemoryProperties(physical,&memory);
        float priority=1.0f; VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; qi.queueFamilyIndex=family; qi.queueCount=1; qi.pQueuePriorities=&priority;
        VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES}; f13.synchronization2=VK_TRUE;
        VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; di.pNext=&f13; di.queueCreateInfoCount=1; di.pQueueCreateInfos=&qi;
        VK_CHECK(vkCreateDevice(physical,&di,nullptr,&device)); vkGetDeviceQueue(device,family,0,&queue);
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pi.queueFamilyIndex=family;
        VK_CHECK(vkCreateCommandPool(device,&pi,nullptr,&pool));
    }
    void requireImage(VkExtent2D extent,std::uint32_t mips,VkImageUsageFlags usage) const {
        VkImageFormatProperties p{};
        VK_CHECK(vkGetPhysicalDeviceImageFormatProperties(physical,VK_FORMAT_R16G16B16A16_SFLOAT,
            VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,usage,0,&p));
        if (extent.width>p.maxExtent.width || extent.height>p.maxExtent.height || mips>p.maxMipLevels || !(p.sampleCounts&VK_SAMPLE_COUNT_1_BIT))
            throw std::runtime_error("requested exact image tuple unsupported");
    }
};

struct Buffer {
    Context& c; VkBuffer buffer{}; VkDeviceMemory memory{}; void* mapped{};
    explicit Buffer(Context& ctx):c(ctx) {}
    ~Buffer(){if(mapped)vkUnmapMemory(c.device,memory);if(buffer)vkDestroyBuffer(c.device,buffer,nullptr);if(memory)vkFreeMemory(c.device,memory,nullptr);}
    void create(VkDeviceSize size,VkBufferUsageFlags usage) {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size=size; bi.usage=usage; bi.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
        VK_CHECK(vkCreateBuffer(c.device,&bi,nullptr,&buffer)); VkMemoryRequirements req{}; vkGetBufferMemoryRequirements(c.device,buffer,&req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize=req.size; ai.memoryTypeIndex=c.memoryType(req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VK_CHECK(vkAllocateMemory(c.device,&ai,nullptr,&memory)); VK_CHECK(vkBindBufferMemory(c.device,buffer,memory,0)); VK_CHECK(vkMapMemory(c.device,memory,0,size,0,&mapped));
    }
};
struct Image {
    Context& c; VkImage image{}; VkDeviceMemory memory{};
    explicit Image(Context& ctx):c(ctx) {}
    ~Image(){if(image)vkDestroyImage(c.device,image,nullptr);if(memory)vkFreeMemory(c.device,memory,nullptr);}
    void create(VkExtent2D extent,std::uint32_t levels,VkImageUsageFlags usage) {
        c.requireImage(extent,levels,usage);
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; ii.imageType=VK_IMAGE_TYPE_2D; ii.format=VK_FORMAT_R16G16B16A16_SFLOAT;
        ii.extent={extent.width,extent.height,1}; ii.mipLevels=levels; ii.arrayLayers=1; ii.samples=VK_SAMPLE_COUNT_1_BIT;
        ii.tiling=VK_IMAGE_TILING_OPTIMAL; ii.usage=usage; ii.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
        VK_CHECK(vkCreateImage(c.device,&ii,nullptr,&image)); VkMemoryRequirements req{}; vkGetImageMemoryRequirements(c.device,image,&req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize=req.size; ai.memoryTypeIndex=c.memoryType(req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VK_CHECK(vkAllocateMemory(c.device,&ai,nullptr,&memory)); VK_CHECK(vkBindImageMemory(c.device,image,memory,0));
    }
};
static void imageBarrier(VkCommandBuffer cmd,VkImage image,std::uint32_t levels,VkImageLayout before,VkImageLayout after,
                         VkPipelineStageFlags2 srcStage,VkAccessFlags2 src,VkPipelineStageFlags2 dstStage,VkAccessFlags2 dst) {
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2}; b.srcStageMask=srcStage;b.srcAccessMask=src;b.dstStageMask=dstStage;b.dstAccessMask=dst;
    b.oldLayout=before;b.newLayout=after;b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.image=image;
    b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,levels,0,1};
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};dep.imageMemoryBarrierCount=1;dep.pImageMemoryBarriers=&b;vkCmdPipelineBarrier2(cmd,&dep);
}
using Pixel=std::array<std::uint16_t,4>;
struct Level { std::uint32_t width,height; std::vector<Pixel> pixels; };
static Level makeSource(std::uint32_t w,std::uint32_t h) {
    Level out{w,h,std::vector<Pixel>(std::size_t(w)*h)};
    for(std::uint32_t y=0;y<h;++y)for(std::uint32_t x=0;x<w;++x) {
        const float values[4]={0.125f+1.5f*float(x)/float(std::max(w-1,1u)),
            0.25f+0.75f*float(y)/float(std::max(h-1,1u)),
            0.1f+0.9f*float((x*3+y*5)%11)/10.0f,0.25f*float((x+2*y)%5)};
        auto& p=out.pixels[std::size_t(y)*w+x];for(unsigned c=0;c<4;++c)p[c]=glm::packHalf1x16(values[c]);
    } return out;
}
static Level bilinear(const Level& in,std::uint32_t w,std::uint32_t h) {
    Level out{w,h,std::vector<Pixel>(std::size_t(w)*h)};
    for(std::uint32_t y=0;y<h;++y)for(std::uint32_t x=0;x<w;++x) {
        const double fx=(double(x)+0.5)*in.width/w-0.5, fy=(double(y)+0.5)*in.height/h-0.5;
        const int x0=int(std::floor(fx)),y0=int(std::floor(fy)); const double tx=fx-x0,ty=fy-y0;
        auto at=[&](int px,int py,unsigned c) { px=std::clamp(px,0,int(in.width)-1);py=std::clamp(py,0,int(in.height)-1);return double(glm::unpackHalf1x16(in.pixels[std::size_t(py)*in.width+px][c])); };
        auto& dst=out.pixels[std::size_t(y)*w+x];
        for(unsigned c=0;c<4;++c) {
            const double top=at(x0,y0,c)*(1-tx)+at(x0+1,y0,c)*tx, bottom=at(x0,y0+1,c)*(1-tx)+at(x0+1,y0+1,c)*tx;
            dst[c]=glm::packHalf1x16(float(top*(1-ty)+bottom*ty));
        }
    } return out;
}
static void run(Context& c,std::uint32_t w,std::uint32_t h,mgfx::OpaqueSceneCaptureMode mode) {
    const auto layout=mgfx::resolveOpaqueSceneCaptureLayout(mode,w,h);
    Level source=makeSource(w,h); std::vector<Level> expected;
    expected.push_back(mode==mgfx::OpaqueSceneCaptureMode::FullResolutionReference ? source : bilinear(source,layout.width,layout.height));
    while(expected.size()<layout.mipLevels) {
        const auto& prev=expected.back(); expected.push_back(bilinear(prev,std::max(1u,prev.width/2),std::max(1u,prev.height/2)));
    }
    std::vector<VkDeviceSize> offsets; VkDeviceSize total=0;
    for(const auto& level:expected){offsets.push_back(total);total+=level.pixels.size()*sizeof(Pixel);}
    Buffer upload(c),download(c);upload.create(source.pixels.size()*sizeof(Pixel),VK_BUFFER_USAGE_TRANSFER_SRC_BIT);download.create(total,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    std::memcpy(upload.mapped,source.pixels.data(),source.pixels.size()*sizeof(Pixel));std::memset(download.mapped,0,total);
    Image input(c),destination(c);
    input.create({w,h},1,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    destination.create({layout.width,layout.height},layout.mipLevels,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    VkCommandBuffer cmd{}; VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};ai.commandPool=c.pool;ai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;ai.commandBufferCount=1;VK_CHECK(vkAllocateCommandBuffers(c.device,&ai,&cmd));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;VK_CHECK(vkBeginCommandBuffer(cmd,&begin));
    imageBarrier(cmd,input.image,1,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_PIPELINE_STAGE_2_NONE,0,VK_PIPELINE_STAGE_2_TRANSFER_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy uploadRegion{};uploadRegion.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};uploadRegion.imageExtent={w,h,1};
    vkCmdCopyBufferToImage(cmd,upload.buffer,input.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&uploadRegion);
    imageBarrier(cmd,input.image,1,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_PIPELINE_STAGE_2_TRANSFER_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_2_TRANSFER_BIT,VK_ACCESS_2_TRANSFER_READ_BIT);
    imageBarrier(cmd,destination.image,layout.mipLevels,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_PIPELINE_STAGE_2_NONE,0,VK_PIPELINE_STAGE_2_TRANSFER_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT);
    const mgfx::OpaqueSceneCaptureRecording capture{input.image,destination.image,{w,h},{layout.width,layout.height},layout.mipLevels,mode};
    if(!capture.valid())throw std::runtime_error("production recorder rejected valid fixture");
    mgfx::recordOpaqueSceneCapture(cmd,capture);
    imageBarrier(cmd,destination.image,layout.mipLevels,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_PIPELINE_STAGE_2_TRANSFER_BIT,VK_ACCESS_2_TRANSFER_READ_BIT|VK_ACCESS_2_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_2_TRANSFER_BIT,VK_ACCESS_2_TRANSFER_READ_BIT);
    for(std::uint32_t mip=0;mip<layout.mipLevels;++mip){VkBufferImageCopy region{};region.bufferOffset=offsets[mip];region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,mip,0,1};region.imageExtent={expected[mip].width,expected[mip].height,1};vkCmdCopyImageToBuffer(cmd,destination.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,download.buffer,1,&region);}
    VkMemoryBarrier2 host{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};host.srcStageMask=VK_PIPELINE_STAGE_2_TRANSFER_BIT;host.srcAccessMask=VK_ACCESS_2_TRANSFER_WRITE_BIT;host.dstStageMask=VK_PIPELINE_STAGE_2_HOST_BIT;host.dstAccessMask=VK_ACCESS_2_HOST_READ_BIT;
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};dep.memoryBarrierCount=1;dep.pMemoryBarriers=&host;vkCmdPipelineBarrier2(cmd,&dep);
    VK_CHECK(vkEndCommandBuffer(cmd));VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};submit.commandBufferCount=1;submit.pCommandBuffers=&cmd;VK_CHECK(vkQueueSubmit(c.queue,1,&submit,VK_NULL_HANDLE));VK_CHECK(vkQueueWaitIdle(c.queue));vkFreeCommandBuffers(c.device,c.pool,1,&cmd);
    int maxUlps=0;
    for(std::uint32_t mip=0;mip<layout.mipLevels;++mip){
        const auto* actual=reinterpret_cast<const Pixel*>(static_cast<const char*>(download.mapped)+offsets[mip]);
        for(std::size_t i=0;i<expected[mip].pixels.size();++i)for(unsigned channel=0;channel<4;++channel){
            const auto got=actual[i][channel],want=expected[mip].pixels[i][channel];const int ulps=std::abs(int(got)-int(want));maxUlps=std::max(maxUlps,ulps);
            if(ulps>4)throw std::runtime_error("mip "+std::to_string(mip)+" pixel "+std::to_string(i)+" channel "+std::to_string(channel)+" expected "+std::to_string(glm::unpackHalf1x16(want))+" actual "+std::to_string(glm::unpackHalf1x16(got))+" ulps "+std::to_string(ulps));
        }
    }
    std::cout << (mode==mgfx::OpaqueSceneCaptureMode::FullResolutionReference?"full":"half") << ' ' << w << 'x' << h << " mips=" << layout.mipLevels << " maxHalfUlps=" << maxUlps << '\n';
}
int main(){try{Context c;c.init();for(auto extent:{VkExtent2D{1,1},VkExtent2D{7,5},VkExtent2D{64,32}})for(auto mode:{mgfx::OpaqueSceneCaptureMode::FullResolutionReference,mgfx::OpaqueSceneCaptureMode::HalfResolutionPyramid})run(c,extent.width,extent.height,mode);if(c.validationErrors)throw std::runtime_error("Vulkan validation errors");std::cout<<"capture mip oracle passed\n";return 0;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
