#include "mgfx/DigitalPanel.h"
#include "mgfx/vk/AsyncUploader.h"
#include "mgfx/vk/Context.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace mgfx {
DigitalPanel::DigitalPanel(vk::Context& context,const DrawQueue* owner,VkDescriptorSetLayout layout,std::uint32_t frames,
                           const DigitalPanelDescription& d,const scene::TexturePayload& payload)
    :m_context(&context),m_owner(owner),m_description(d),m_frames(frames) {
    if(!validDigitalPanelDescription(d)||!owner||!layout||frames==0||frames>m_sets.size())
        throw std::invalid_argument("digital panel description/layout/frame count");
    if(!validDigitalPanelAtlas(d,payload))
        throw std::invalid_argument("digital panel requires admitted complete linear coverage atlas");
    double sum=0;
    for(std::size_t i=0;i<std::size_t(payload.width())*payload.height()*4;i+=4)sum+=payload.bytes()[i];
    if(frameStateBytes()>context.device().properties().limits.maxStorageBufferRange)
        throw std::invalid_argument("digital panel frame exceeds device storage buffer range");
    m_header.grid={d.columns,d.rows,d.atlasColumns,d.atlasRows};
    m_header.atlas={float(d.gutterPixels)/d.cellPixels,1.f-float(d.gutterPixels)/d.cellPixels,d.safeMaxLod,
        float(sum/(255.0*payload.width()*payload.height()))};
    m_header.foreground=math::vec4(d.foreground,1);m_header.background=math::vec4(d.background,1);

    vk::Image::CreateInfo image;
    image.width=payload.width();image.height=payload.height();image.format=VK_FORMAT_R8G8B8A8_UNORM;
    image.addressU=image.addressV=image.addressW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    image.maxAnisotropy=0;image.explicitMipLevels=payload.mipLevels();image.maxLod=d.safeMaxLod;
    m_atlas=std::make_shared<vk::Image>(context,image);
    std::vector<vk::ImageUploadRegion> regions;regions.reserve(payload.mips().size());
    for(std::size_t i=0;i<payload.mips().size();++i) {
        const auto& mip=payload.mips()[i];
        regions.push_back({mip.offset,mip.size,{mip.width,mip.height,1},static_cast<std::uint32_t>(i),0,1});
    }
    // One cold upload, retired even when construction fails; no frame upload.
    vk::AsyncUploader uploader(context);
    uploader.uploadImageRegions(*m_atlas,payload.bytes().data(),payload.bytes().size(),regions);
    uploader.flushAndWait();
    m_descriptors=std::make_unique<vk::DescriptorAllocator>(context,frames,std::vector<VkDescriptorPoolSize>{
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,frames},{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,frames}});
    for(std::uint32_t i=0;i<frames;++i) {
        m_buffers[i]=std::make_unique<vk::Buffer>(context,frameStateBytes(),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,vk::BufferLocation::HostVisible);
        m_sets[i]=m_descriptors->allocate(layout);
        const VkDescriptorBufferInfo buffer{m_buffers[i]->handle(),0,frameStateBytes()};
        const auto sampler=m_atlas->descriptorInfo();
        std::array<VkWriteDescriptorSet,2> writes{};
        writes[0].sType=writes[1].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet=writes[1].dstSet=m_sets[i];
        writes[0].descriptorCount=writes[1].descriptorCount=1;
        writes[0].dstBinding=0;writes[0].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;writes[0].pBufferInfo=&buffer;
        writes[1].dstBinding=1;writes[1].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;writes[1].pImageInfo=&sampler;
        vkUpdateDescriptorSets(context.device().logical(),writes.size(),writes.data(),0,nullptr);
    }
}
DigitalPanel::~DigitalPanel()=default;
void DigitalPanel::writeFrame(std::uint32_t slot,std::uint64_t serial,std::span<const DigitalPanelCell> cells,
                              double seconds,float scan,float pulse) {
    if(slot>=m_frames||serial==0||serial<=m_serials[slot]||!std::isfinite(seconds)||std::abs(seconds)>1099511627776.0||
       !std::isfinite(scan)||scan<0||scan>1||!std::isfinite(pulse)||pulse<0||pulse>1||!validDigitalPanelCells(m_description,cells))
        throw std::invalid_argument("digital panel invalid or duplicate frame packet");
    auto header=m_header;header.motion={scan,pulse,0,0};
    // Buffer::HostVisible requires HOST_COHERENT memory. The frame owner has
    // retired this slot before the callback; no flush, descriptor or heap work.
    m_buffers[slot]->write(&header,sizeof(header));
    m_buffers[slot]->write(cells.data(),cells.size_bytes(),sizeof(header));
    m_sampledSeconds[slot]=seconds;m_serials[slot]=serial;
}
VkDescriptorSet DigitalPanel::frameSet(std::uint32_t slot,std::uint64_t serial) const {
    if(slot>=m_frames||serial==0||m_serials[slot]!=serial)
        throw std::logic_error("digital panel has no packet for the active frame");
    return m_sets[slot];
}
} // namespace mgfx
