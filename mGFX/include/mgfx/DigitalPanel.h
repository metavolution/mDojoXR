#pragma once

#include "mgfx/DigitalPanelTypes.h"
#include "mgfx/scene/TexturePayload.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/Image.h"
#include <array>
#include <cstddef>
#include <memory>
#include <span>

namespace mgfx {
class Engine;
class DrawQueue;
class MaterialLibrary;

// Cheap, allocation-free recipe gate; payload admission additionally verifies
// complete linear coverage mips, dimensions and alpha before native allocation.
[[nodiscard]] bool validDigitalPanelDescription(const DigitalPanelDescription&) noexcept;
[[nodiscard]] bool validDigitalPanelCells(const DigitalPanelDescription&,std::span<const DigitalPanelCell>) noexcept;
[[nodiscard]] bool validDigitalPanelAtlas(const DigitalPanelDescription&,const scene::TexturePayload&) noexcept;

class DigitalPanel {
public:
    ~DigitalPanel();
    DigitalPanel(const DigitalPanel&)=delete;
    DigitalPanel& operator=(const DigitalPanel&)=delete;
    [[nodiscard]] const DigitalPanelDescription& description() const noexcept {return m_description;}
    [[nodiscard]] const vk::Image& atlasImage() const noexcept {return *m_atlas;}
    [[nodiscard]] std::size_t cellCount() const noexcept {return std::size_t(m_description.columns)*m_description.rows;}
    [[nodiscard]] std::size_t frameStateBytes() const noexcept {return sizeof(DigitalPanelHeader)+cellCount()*sizeof(DigitalPanelCell);}
    [[nodiscard]] std::size_t residentStateBytes() const noexcept {return m_frames*frameStateBytes();}

private:
    friend class Engine;
    friend class DrawQueue;
    friend class MaterialLibrary;
    DigitalPanel(vk::Context&,const DrawQueue*,VkDescriptorSetLayout,std::uint32_t frames,
                 const DigitalPanelDescription&,const scene::TexturePayload&);
    // Only DrawQueue's post-fence frame callback may write a slot. A serial
    // binds one upload to this queue frame, shared by every view and draw.
    void writeFrame(std::uint32_t slot,std::uint64_t serial,std::span<const DigitalPanelCell>,
                    double sampledSeconds,float scanPhase,float pulse);
    [[nodiscard]] VkDescriptorSet frameSet(std::uint32_t slot,std::uint64_t serial) const;
    [[nodiscard]] bool belongsTo(const vk::Context* context) const noexcept {return context==m_context;}

    vk::Context* m_context;
    const DrawQueue* m_owner;
    DigitalPanelDescription m_description;
    DigitalPanelHeader m_header{};
    std::uint32_t m_frames=0;
    std::shared_ptr<vk::Image> m_atlas;
    std::array<std::unique_ptr<vk::Buffer>,4> m_buffers;
    std::unique_ptr<vk::DescriptorAllocator> m_descriptors;
    std::array<VkDescriptorSet,4> m_sets{};
    std::array<std::uint64_t,4> m_serials{};
    std::array<double,4> m_sampledSeconds{};
};
} // namespace mgfx
