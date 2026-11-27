// Headless production HZB shader oracle. Build: c++ -std=c++17 -O2 this_file.cpp -lvulkan -o oracle
// Run: oracle path/to/hzb_reduce.comp.spv. Requires a hardware Vulkan compute device.
#include <vulkan/vulkan.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

static void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw std::runtime_error(std::string(what) + ": VkResult " + std::to_string(r));
}
#define VK_CHECK(x) check((x), #x)

struct Context {
    VkInstance instance{}; VkPhysicalDevice physical{}; VkDevice device{}; VkQueue queue{};
    uint32_t family{}, timestampBits{}; float timestampPeriod{}; VkCommandPool commands{}; VkDescriptorSetLayout sets{};
    VkPipelineLayout layout{}; VkShaderModule shader{}; VkPipeline pipelines[2]{};
    VkSampler sampler{}; VkPhysicalDeviceMemoryProperties memory{};
    ~Context() {
        if (device) {
            vkDeviceWaitIdle(device);
            if (sampler) vkDestroySampler(device, sampler, nullptr);
            for (auto p : pipelines) if (p) vkDestroyPipeline(device, p, nullptr);
            if (shader) vkDestroyShaderModule(device, shader, nullptr);
            if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
            if (sets) vkDestroyDescriptorSetLayout(device, sets, nullptr);
            if (commands) vkDestroyCommandPool(device, commands, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
    }
    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags flags) const {
        for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
            if ((bits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & flags) == flags) return i;
        throw std::runtime_error("required Vulkan memory type unavailable");
    }
    void init(const char* path) {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.pApplicationName = "hzb-reduction-oracle"; app.apiVersion = VK_API_VERSION_1_3;
        VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ici.pApplicationInfo = &app;
        VK_CHECK(vkCreateInstance(&ici, nullptr, &instance));
        uint32_t n = 0; VK_CHECK(vkEnumeratePhysicalDevices(instance, &n, nullptr));
        std::vector<VkPhysicalDevice> devices(n); VK_CHECK(vkEnumeratePhysicalDevices(instance, &n, devices.data()));
        for (auto d : devices) {
            VkPhysicalDeviceProperties p{}; vkGetPhysicalDeviceProperties(d, &p);
            if (p.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU && p.deviceType != VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) continue;
            if (p.apiVersion < VK_API_VERSION_1_3) continue;
            uint32_t qn = 0; vkGetPhysicalDeviceQueueFamilyProperties(d, &qn, nullptr);
            std::vector<VkQueueFamilyProperties> q(qn); vkGetPhysicalDeviceQueueFamilyProperties(d, &qn, q.data());
            for (uint32_t i = 0; i < qn; ++i) if (q[i].queueCount && (q[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) {
                physical = d; family = i; timestampBits = q[i].timestampValidBits; timestampPeriod = p.limits.timestampPeriod;
                std::cout << "Vulkan hardware: " << p.deviceName << '\n'; break;
            }
            if (physical) break;
        }
        if (!physical) throw std::runtime_error("no hardware Vulkan 1.3 compute GPU available; oracle did not run");
        VkFormatProperties fp{}; vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_R32_SFLOAT, &fp);
        VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
        if ((fp.optimalTilingFeatures & needed) != needed) throw std::runtime_error("R32_SFLOAT lacks required sampled/storage/transfer features");
        vkGetPhysicalDeviceMemoryProperties(physical, &memory);
        float priority = 1.0f; VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; qi.queueFamilyIndex = family; qi.queueCount = 1; qi.pQueuePriorities = &priority;
        VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; di.queueCreateInfoCount = 1; di.pQueueCreateInfos = &qi;
        VK_CHECK(vkCreateDevice(physical, &di, nullptr, &device)); vkGetDeviceQueue(device, family, 0, &queue);
        VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; cp.queueFamilyIndex = family;
        VK_CHECK(vkCreateCommandPool(device, &cp, nullptr, &commands));
        VkDescriptorSetLayoutBinding b[2]{};
        b[0].binding = 0; b[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; b[0].descriptorCount = 1; b[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        b[1].binding = 1; b[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; b[1].descriptorCount = 1; b[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; si.bindingCount = 2; si.pBindings = b;
        VK_CHECK(vkCreateDescriptorSetLayout(device, &si, nullptr, &sets));
        VkPushConstantRange pc{VK_SHADER_STAGE_COMPUTE_BIT, 0, 2 * sizeof(float)};
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; li.setLayoutCount = 1; li.pSetLayouts = &sets; li.pushConstantRangeCount = 1; li.pPushConstantRanges = &pc;
        VK_CHECK(vkCreatePipelineLayout(device, &li, nullptr, &layout));
        std::ifstream f(path, std::ios::binary | std::ios::ate); if (!f) throw std::runtime_error(std::string("cannot open SPIR-V: ") + path);
        auto size = f.tellg(); if (size <= 0 || size % 4 != 0) throw std::runtime_error("invalid SPIR-V size");
        std::vector<uint32_t> words(static_cast<size_t>(size) / 4); f.seekg(0); f.read(reinterpret_cast<char*>(words.data()), size); if (!f) throw std::runtime_error("cannot read SPIR-V");
        // Specialization constants absent from a module are silently ignored by
        // Vulkan. Refuse to claim a gather comparison for the old scalar shader.
        if (words.size() < 5 || words[0] != 0x07230203u) throw std::runtime_error("invalid SPIR-V header");
        uint32_t specId = 0; bool hasGather = false;
        std::vector<uint32_t> boolSpecs;
        for (size_t i = 5; i < words.size();) {
            uint32_t count = words[i] >> 16, op = words[i] & 0xffff;
            if (!count || i + count > words.size()) throw std::runtime_error("invalid SPIR-V instruction");
            if (op == 71 && count >= 4 && words[i+2] == 1 && words[i+3] == 0) specId = words[i+1]; // OpDecorate SpecId 0
            if ((op == 48 || op == 49) && count >= 3) boolSpecs.push_back(words[i+2]); // OpSpecConstantTrue/False
            if (op == 96) hasGather = true; // OpImageGather
            i += count;
        }
        if (!specId || std::find(boolSpecs.begin(), boolSpecs.end(), specId) == boolSpecs.end() || !hasGather)
            throw std::runtime_error("SPIR-V lacks boolean specialization ID 0 or image gather; candidate was not tested");
        VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; sm.codeSize = static_cast<size_t>(size); sm.pCode = words.data();
        VK_CHECK(vkCreateShaderModule(device, &sm, nullptr, &shader));
        VkSpecializationMapEntry entry{0, 0, sizeof(VkBool32)};
        for (VkBool32 value = 0; value < 2; ++value) {
            VkSpecializationInfo spec{1, &entry, sizeof(value), &value};
            VkComputePipelineCreateInfo pi{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO}; pi.layout = layout;
            pi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO; pi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; pi.stage.module = shader; pi.stage.pName = "main"; pi.stage.pSpecializationInfo = &spec;
            VK_CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr, &pipelines[value]));
        }
        VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; sci.magFilter = sci.minFilter = VK_FILTER_NEAREST; sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; sci.maxLod = VK_LOD_CLAMP_NONE;
        VK_CHECK(vkCreateSampler(device, &sci, nullptr, &sampler));
    }
};

struct Buffer {
    Context& c; VkBuffer handle{}; VkDeviceMemory mem{}; void* mapped{};
    explicit Buffer(Context& c_) : c(c_) {}
    ~Buffer() { if (mapped) vkUnmapMemory(c.device, mem); if (handle) vkDestroyBuffer(c.device, handle, nullptr); if (mem) vkFreeMemory(c.device, mem, nullptr); }
    void create(VkDeviceSize size, VkBufferUsageFlags usage) {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = size; bi.usage = usage; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VK_CHECK(vkCreateBuffer(c.device, &bi, nullptr, &handle)); VkMemoryRequirements req{}; vkGetBufferMemoryRequirements(c.device, handle, &req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = c.memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VK_CHECK(vkAllocateMemory(c.device, &ai, nullptr, &mem)); VK_CHECK(vkBindBufferMemory(c.device, handle, mem, 0)); VK_CHECK(vkMapMemory(c.device, mem, 0, size, 0, &mapped));
    }
};
struct Image {
    Context& c; VkImage handle{}; VkDeviceMemory mem{}; std::vector<VkImageView> views;
    explicit Image(Context& c_) : c(c_) {}
    ~Image() { for (auto v : views) if (v) vkDestroyImageView(c.device, v, nullptr); if (handle) vkDestroyImage(c.device, handle, nullptr); if (mem) vkFreeMemory(c.device, mem, nullptr); }
    void create(uint32_t w, uint32_t h, uint32_t levels, VkImageUsageFlags usage) {
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; ii.imageType = VK_IMAGE_TYPE_2D; ii.format = VK_FORMAT_R32_SFLOAT; ii.extent = {w,h,1}; ii.mipLevels = levels; ii.arrayLayers = 1; ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.tiling = VK_IMAGE_TILING_OPTIMAL; ii.usage = usage; ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VK_CHECK(vkCreateImage(c.device, &ii, nullptr, &handle)); VkMemoryRequirements req{}; vkGetImageMemoryRequirements(c.device, handle, &req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = c.memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VK_CHECK(vkAllocateMemory(c.device, &ai, nullptr, &mem)); VK_CHECK(vkBindImageMemory(c.device, handle, mem, 0));
        views.resize(levels);
        for (uint32_t m = 0; m < levels; ++m) { VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image = handle; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = VK_FORMAT_R32_SFLOAT; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,m,1,0,1}; VK_CHECK(vkCreateImageView(c.device, &vi, nullptr, &views[m])); }
    }
};
struct RunResources {
    Context& c; VkDescriptorPool pool{}; VkCommandBuffer cmd{}; VkQueryPool queries{};
    explicit RunResources(Context& c_) : c(c_) {}
    ~RunResources() { if (cmd) vkFreeCommandBuffers(c.device, c.commands, 1, &cmd); if (queries) vkDestroyQueryPool(c.device, queries, nullptr); if (pool) vkDestroyDescriptorPool(c.device, pool, nullptr); }
};
static void barrier(VkCommandBuffer cmd, VkImage image, uint32_t base, uint32_t count, VkImageLayout oldLayout, VkImageLayout newLayout,
                    VkPipelineStageFlags srcStage, VkAccessFlags src, VkPipelineStageFlags dstStage, VkAccessFlags dst) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; b.oldLayout = oldLayout; b.newLayout = newLayout; b.srcAccessMask = src; b.dstAccessMask = dst;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = image; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,base,count,0,1};
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
}
struct Level { uint32_t w,h; std::vector<float> values; };
static Level reference(const Level& in, uint32_t w, uint32_t h) {
    Level out{w,h,std::vector<float>(size_t(w)*h)};
    for (uint32_t y=0; y<h; ++y) for (uint32_t x=0; x<w; ++x) {
        // Rational overlap of normalized source and destination intervals, with
        // inclusive first and exclusive ceil end; deliberately independent of shader quotient arithmetic.
        uint32_t x0=uint64_t(x)*in.w/w, x1=(uint64_t(x+1)*in.w+w-1)/w;
        uint32_t y0=uint64_t(y)*in.h/h, y1=(uint64_t(y+1)*in.h+h-1)/h;
        float v=0.0f; for (uint32_t iy=y0;iy<y1;++iy) for (uint32_t ix=x0;ix<x1;++ix) {
            float d=in.values[size_t(iy)*in.w+ix]; v=std::max(v,std::isfinite(d)?d:1.0f);
        } out.values[size_t(y)*w+x]=v;
    } return out;
}
static double run(Context& c, const Level& source, bool direct, bool gather, const std::string& name, bool timing = false) {
    uint32_t w = direct ? std::max(1u,source.w/2) : source.w, h = direct ? std::max(1u,source.h/2) : source.h;
    std::vector<Level> expected; Level prev = source;
    while (true) { expected.push_back(reference(prev,w,h)); prev=expected.back(); if (w==1 && h==1) break; w=std::max(1u,w/2); h=std::max(1u,h/2); }
    uint32_t n=uint32_t(expected.size());
    Buffer upload(c), download(c); upload.create(source.values.size()*sizeof(float),VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    std::memcpy(upload.mapped,source.values.data(),source.values.size()*sizeof(float));
    size_t total=0; std::vector<VkDeviceSize> offsets; for (auto& l:expected) { offsets.push_back(total); total+=l.values.size()*sizeof(float); }
    download.create(total,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    Image input(c), pyramid(c); input.create(source.w,source.h,1,VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    pyramid.create(expected[0].w,expected[0].h,n,VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    RunResources r(c);
    if (timing) {
        if (!c.timestampBits || c.timestampPeriod <= 0) throw std::runtime_error("compute queue does not support timestamps");
        VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO}; qi.queryType=VK_QUERY_TYPE_TIMESTAMP; qi.queryCount=2;
        VK_CHECK(vkCreateQueryPool(c.device,&qi,nullptr,&r.queries));
    }
    VkDescriptorPoolSize ps[2]={{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,n},{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,n}};
    VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; dpi.maxSets=n; dpi.poolSizeCount=2; dpi.pPoolSizes=ps; VK_CHECK(vkCreateDescriptorPool(c.device,&dpi,nullptr,&r.pool));
    std::vector<VkDescriptorSetLayout> layouts(n,c.sets); std::vector<VkDescriptorSet> sets(n);
    VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; dai.descriptorPool=r.pool; dai.descriptorSetCount=n; dai.pSetLayouts=layouts.data(); VK_CHECK(vkAllocateDescriptorSets(c.device,&dai,sets.data()));
    for (uint32_t m=0;m<n;++m) {
        VkDescriptorImageInfo src{c.sampler,m ? pyramid.views[m-1] : input.views[0],VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo dst{VK_NULL_HANDLE,pyramid.views[m],VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet writes[2]{}; for (auto& wr:writes) { wr.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; wr.dstSet=sets[m]; wr.descriptorCount=1; }
        writes[0].dstBinding=0; writes[0].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; writes[0].pImageInfo=&src;
        writes[1].dstBinding=1; writes[1].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; writes[1].pImageInfo=&dst; vkUpdateDescriptorSets(c.device,2,writes,0,nullptr);
    }
    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; cai.commandPool=c.commands; cai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY; cai.commandBufferCount=1; VK_CHECK(vkAllocateCommandBuffers(c.device,&cai,&r.cmd));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT; VK_CHECK(vkBeginCommandBuffer(r.cmd,&begin));
    barrier(r.cmd,input.handle,0,1,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,0,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{}; copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}; copy.imageExtent={source.w,source.h,1}; vkCmdCopyBufferToImage(r.cmd,upload.handle,input.handle,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
    barrier(r.cmd,input.handle,0,1,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT);
    barrier(r.cmd,pyramid.handle,0,n,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,0,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT);
    if (timing) { vkCmdResetQueryPool(r.cmd,r.queries,0,2); vkCmdWriteTimestamp(r.cmd,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,r.queries,0); }
    vkCmdBindPipeline(r.cmd,VK_PIPELINE_BIND_POINT_COMPUTE,c.pipelines[gather ? 1 : 0]);
    for (uint32_t m=0;m<n;++m) {
        vkCmdBindDescriptorSets(r.cmd,VK_PIPELINE_BIND_POINT_COMPUTE,c.layout,0,1,&sets[m],0,nullptr);
        float inv[2]={1.0f/expected[m].w,1.0f/expected[m].h}; vkCmdPushConstants(r.cmd,c.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(inv),inv);
        vkCmdDispatch(r.cmd,(expected[m].w+15)/16,(expected[m].h+15)/16,1);
        barrier(r.cmd,pyramid.handle,m,1,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT);
    }
    if (timing) vkCmdWriteTimestamp(r.cmd,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,r.queries,1);
    barrier(r.cmd,pyramid.handle,0,n,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);
    for (uint32_t m=0;m<n;++m) { VkBufferImageCopy out{}; out.bufferOffset=offsets[m]; out.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,m,0,1}; out.imageExtent={expected[m].w,expected[m].h,1}; vkCmdCopyImageToBuffer(r.cmd,pyramid.handle,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,download.handle,1,&out); }
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask=VK_ACCESS_HOST_READ_BIT; vkCmdPipelineBarrier(r.cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);
    VK_CHECK(vkEndCommandBuffer(r.cmd)); VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.commandBufferCount=1; submit.pCommandBuffers=&r.cmd; VK_CHECK(vkQueueSubmit(c.queue,1,&submit,VK_NULL_HANDLE)); VK_CHECK(vkQueueWaitIdle(c.queue));
    for (uint32_t m=0;m<n;++m) { const float* actual=reinterpret_cast<const float*>(static_cast<const char*>(download.mapped)+offsets[m]);
        for (size_t i=0;i<expected[m].values.size();++i) if (actual[i]!=expected[m].values[i])
            throw std::runtime_error(name+" "+(gather?"gather":"scalar")+" mip="+std::to_string(m)+" pixel=("+std::to_string(i%expected[m].w)+","+std::to_string(i/expected[m].w)+") expected="+std::to_string(expected[m].values[i])+" actual="+std::to_string(actual[i]));
    }
    if (!timing) return 0;
    uint64_t ticks[2]{}; VK_CHECK(vkGetQueryPoolResults(c.device,r.queries,0,2,sizeof(ticks),ticks,sizeof(uint64_t),VK_QUERY_RESULT_64_BIT));
    const uint64_t mask = c.timestampBits >= 64 ? ~uint64_t(0) : (uint64_t(1) << c.timestampBits) - 1;
    return double((ticks[1]-ticks[0]) & mask) * double(c.timestampPeriod) / 1e6;
}
int main(int argc,char** argv) {
    try {
        if (argc < 2 || argc > 3 || (argc == 3 && std::string(argv[2]) != "--benchmark")) throw std::runtime_error("usage: oracle path/to/production-hzb_reduce.comp.spv [--benchmark]");
        Context c; c.init(argv[1]); uint32_t cases=0;
        if (argc == 3) {
            Level l{2560,1440,std::vector<float>(size_t(2560)*1440)};
            std::mt19937 rng(0x485a42u); std::uniform_real_distribution<float> dist(0.0f,0.999f);
            for (auto& v:l.values) v=dist(rng);
            std::vector<double> times[2];
            for (int i=0;i<24;++i) for (int j=0;j<2;++j) {
                bool gather=(j+(i&1))&1;
                double ms=run(c,l,false,gather,"benchmark",true);
                if (i>=4) times[gather].push_back(ms);
            }
            for (auto& t:times) std::sort(t.begin(),t.end());
            auto median=[](const std::vector<double>& t) { return (t[9]+t[10])*0.5; };
            std::cout << "2560x1440 full pyramid, 4 warmup + 20 alternating samples per variant; GPU median ms: scalar="
                      << median(times[0]) << " gather=" << median(times[1]) << '\n';
            return 0;
        }
        auto exercise=[&](const Level& l,const std::string& name,bool direct=false) { for (bool g:{false,true}) run(c,l,direct,g,name); ++cases; };
        // Check the oracle itself catches losing the shared source texel of 5 -> 2.
        Level shared{5,1,{0,0,1,0,0}}; auto overlap=reference(shared,2,1);
        if (overlap.values != std::vector<float>({1,1})) throw std::runtime_error("CPU overlap negative control failed");
        // An incorrect disjoint floor-boundary partition loses the shared texel
        // from the first bin and must disagree with the oracle.
        float brokenFirst = std::max(shared.values[0], shared.values[1]);
        if (brokenFirst == overlap.values[0]) throw std::runtime_error("overlap negative control did not detect omitted texel");
        std::mt19937 rng(0x485a42u); std::uniform_real_distribution<float> dist(0.0f,0.999f);
        const std::vector<std::pair<uint32_t,uint32_t>> sizes={{1,1},{1,2},{2,1},{1,17},{17,1},{2,2},{3,2},{2,3},{3,3},{5,3},{3,5},{5,7},{7,5},{8,8},{16,4},{31,18},{32,32},{63,33},{127,70}};
        for (auto [w,h]:sizes) {
            Level l{w,h,std::vector<float>(size_t(w)*h)};
            std::fill(l.values.begin(),l.values.end(),1.0f); exercise(l,"clear "+std::to_string(w)+"x"+std::to_string(h));
            std::fill(l.values.begin(),l.values.end(),0.25f); exercise(l,"covered "+std::to_string(w)+"x"+std::to_string(h));
            for (auto& v:l.values) v=dist(rng);
            exercise(l,"random "+std::to_string(w)+"x"+std::to_string(h));
            if (l.values.size() >= 4) { l.values[0]=std::numeric_limits<float>::quiet_NaN(); l.values[1]=std::numeric_limits<float>::infinity(); l.values[2]=-std::numeric_limits<float>::infinity(); l.values.back()=1.0f; exercise(l,"nonfinite-copy "+std::to_string(w)+"x"+std::to_string(h)); exercise(l,"nonfinite-direct "+std::to_string(w)+"x"+std::to_string(h),true); }
        }
        // Sweep isolated far texels to expose omitted edge and odd-overlap samples.
        for (auto [w,h]:std::vector<std::pair<uint32_t,uint32_t>>{{5,3},{3,5},{8,8},{1,9},{9,1}}) for (size_t i=0;i<size_t(w)*h;++i) {
            Level l{w,h,std::vector<float>(size_t(w)*h,0.125f)}; l.values[i]=1.0f;
            exercise(l,"far "+std::to_string(w)+"x"+std::to_string(h)+" at "+std::to_string(i));
        }
        // Hit every gathered component separately with each nonfinite value.
        for (size_t i=0;i<4;++i) for (float unknown:{std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity(),-std::numeric_limits<float>::infinity()}) {
            Level l{2,2,std::vector<float>(4,0.125f)}; l.values[i]=unknown;
            exercise(l,"nonfinite gather component "+std::to_string(i),true);
        }
        std::cout << "PASS: " << cases << " cases, scalar and gather, every mip compared exactly\n"; return 0;
    } catch (const std::exception& e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
}
