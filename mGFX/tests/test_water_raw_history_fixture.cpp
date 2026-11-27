// The history implementation is production code included below. Only the
// device, frame-slot cache, graph and external transport boundaries are fakes.
// This checks control flow and byte ranges, not native Vulkan synchronization.
#include "water/WaterFieldContract.h"
#include "water/WaterRawCopyReceipt.h"
#include "ExperimentClearwaterRoomAbi.h"
#include <vulkan/vulkan.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

void require(bool condition, const char* why) {
    if (!condition) throw std::runtime_error(why);
}
struct FakeBytes { explicit FakeBytes(std::size_t n):bytes(n) {} std::vector<std::uint8_t> bytes; };
static VkBuffer handle(FakeBytes* value) { return reinterpret_cast<VkBuffer>(value); }
static FakeBytes& bytes(VkBuffer value) { return *reinterpret_cast<FakeBytes*>(value); }

extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo*) {}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdCopyBuffer(VkCommandBuffer, VkBuffer src, VkBuffer dst,
                                                       std::uint32_t count, const VkBufferCopy* regions) {
    for (std::uint32_t i=0;i<count;++i) {
        const auto& r=regions[i];
        require(r.srcOffset+r.size<=bytes(src).bytes.size() && r.dstOffset+r.size<=bytes(dst).bytes.size(),
                "copy range exceeds fake allocation");
        std::copy_n(bytes(src).bytes.begin()+r.srcOffset, r.size, bytes(dst).bytes.begin()+r.dstOffset);
    }
}

namespace mgfx {
class Engine;
namespace vk {
using ResourceID=std::size_t;
struct ResourceState { VkImageLayout layout; VkPipelineStageFlags2 stage; VkAccessFlags2 access; unsigned aspect; };
class Buffer {
public:
    explicit Buffer(std::size_t size):storage(std::make_shared<FakeBytes>(size)) {}
    VkBuffer handle() const { return ::handle(storage.get()); }
    std::shared_ptr<FakeBytes> storage;
};
class RenderGraph {
public:
    struct Pass {
        RenderGraph& graph;
        Pass& readBuffer(ResourceID, VkPipelineStageFlags2, VkAccessFlags2) { return *this; }
        Pass& writeBuffer(ResourceID, VkPipelineStageFlags2, VkAccessFlags2) { return *this; }
        Pass& execute(std::function<void(VkCommandBuffer)> callback) { graph.commands.push_back(std::move(callback)); return *this; }
        void build() {}
    };
    ResourceID registerBuffer(const std::string& name, VkBuffer b, ResourceState, VkDeviceSize, VkDeviceSize n) {
        auto [it,inserted]=resources.emplace(name,std::pair{b,n});
        require(inserted || it->second==std::pair{b,n}, "graph resource/descriptor mismatch");
        return std::hash<std::string>{}(name);
    }
    Pass addPass(const std::string&) { return {*this}; }
    std::unordered_map<std::string,std::pair<VkBuffer,VkDeviceSize>> resources;
    std::vector<std::function<void(VkCommandBuffer)>> commands;
};
}
class NativeBufferReadView {
public:
    std::shared_ptr<FakeBytes> owner;
    Engine* engine=nullptr;
    std::uint64_t attempt=0;
    bool validFor(Engine& engine) const;
    bool retain(Engine& engine) const;
    VkDescriptorBufferInfo binding() const;
};
class Engine {
public:
    struct Loop {
        bool active=true;
        unsigned slots=2;
        std::size_t callbackLimit=100;
        std::vector<std::function<void(bool)>> callbacks;
        bool frameActive() const { return active; }
        unsigned framesInFlight() const { return slots; }
        template<class F> bool enqueueSubmitCommit(F callback) {
            if (callbacks.size()>=callbackLimit) { callback(false); return false; }
            callbacks.emplace_back(std::move(callback)); return true;
        }
    } loop;
    struct Device {
        VkDevice logical() const { return reinterpret_cast<VkDevice>(1); }
        struct Properties { struct Limits { VkDeviceSize maxStorageBufferRange=1024ull*1024*1024; } limits; } properties_;
        const Properties& properties() const { return properties_; }
    } device;
    struct Context { Device* device_; Device& device() { return *device_; } } context_{&device};
    std::uint64_t attempt=1;
    std::uint32_t slot=0;
    bool refuseRetain=false, throwDefer=false;
    std::vector<std::function<void(vk::RenderGraph&)>> declarations;
    std::array<std::vector<std::shared_ptr<const void>>,2> retained;
    Loop& frameLoop() { return loop; }
    Context& context() { return context_; }
    std::uint64_t activeFrameAttempt() const { return attempt; }
    std::uint32_t activeFrameIndex() const { return slot; }
    bool canRetainAdditionalFramePayloadResources(std::uint64_t) const { return !refuseRetain; }
    bool retain(std::shared_ptr<const void> owner) {
        if (refuseRetain) return false;
        retained[slot].push_back(std::move(owner)); return true;
    }
    void deferGraphPass(std::function<void(vk::RenderGraph&)> declaration) {
        if (throwDefer) throw std::bad_alloc();
        declarations.push_back(std::move(declaration));
    }
    void finish(bool submitted, bool record) {
        vk::RenderGraph graph;
        for (auto& d:declarations) d(graph);
        declarations.clear();
        if (record) for (auto& command:graph.commands) command(VK_NULL_HANDLE);
        auto callbacks=std::move(loop.callbacks); loop.callbacks.clear();
        for (auto& callback:callbacks) callback(submitted);
        loop.active=false;
    }
    void next(unsigned nextSlot) {
        slot=nextSlot; ++attempt; retained[slot].clear(); loop.active=true;
    }
};
bool NativeBufferReadView::validFor(Engine& e) const { return owner && engine==&e && attempt==e.attempt && e.loop.active; }
bool NativeBufferReadView::retain(Engine& e) const { return validFor(e) && e.retain(owner); }
VkDescriptorBufferInfo NativeBufferReadView::binding() const {
    return engine && validFor(*engine) ? VkDescriptorBufferInfo{::handle(owner.get()),0,owner->bytes.size()} : VkDescriptorBufferInfo{};
}

class FrameSlotBufferCache {
public:
    enum class StagingPolicy { Allowed, Disabled };
    struct Slot { std::shared_ptr<vk::Buffer> buffer; std::uint64_t generation=0; VkDeviceSize valid=0; };
    struct State { std::vector<Slot> slots; std::string name; };
    std::shared_ptr<State> state;
    bool ensure(Engine& engine,VkDeviceSize size,VkBufferUsageFlags,const char* prefix,StagingPolicy) {
        state=std::make_shared<State>(); state->name=prefix;
        for (unsigned i=0;i<engine.loop.slots;++i) state->slots.push_back({std::make_shared<vk::Buffer>(size)});
        return true;
    }
    bool retainCurrentPair(Engine& engine,FrameSlotBufferCache& other) { return engine.retain(state) && engine.retain(other.state); }
    bool reserveCurrentGeneration(Engine&,std::uint64_t,VkDeviceSize) { return true; }
    vk::Buffer* buffer(std::uint32_t slot) { return state->slots.at(slot).buffer.get(); }
    VkDeviceSize capacityBytes() const { return state ? state->slots.front().buffer->storage->bytes.size() : 0; }
    std::uint32_t slotCount() const { return state ? static_cast<std::uint32_t>(state->slots.size()) : 0; }
    std::shared_ptr<vk::Buffer> currentBufferOwner(Engine& engine,std::uint64_t,VkDeviceSize) {
        return std::shared_ptr<vk::Buffer>(state,state->slots.at(engine.slot).buffer.get());
    }
    std::string resourceName(std::uint32_t slot) const {
        return state->name+"."+std::to_string(reinterpret_cast<std::uintptr_t>(state.get()))+"."+std::to_string(slot);
    }
    void markGeneration(std::uint32_t slot,std::uint64_t generation,VkDeviceSize size) {
        state->slots.at(slot).generation=generation;state->slots.at(slot).valid=size;
    }
    void invalidateGeneration(std::uint32_t slot,std::uint64_t generation) {
        auto& s=state->slots.at(slot);if(s.generation==generation){s.generation=0;s.valid=0;}
    }
    bool ensureCurrentGeneration(Engine& engine,std::uint64_t generation,VkDeviceSize size,VkPipelineStageFlags2,VkAccessFlags2) {
        auto& dst=state->slots.at(engine.slot);
        if(dst.generation==generation && dst.valid>=size) return engine.retain(state);
        for (const auto& src:state->slots) if(src.generation==generation && src.valid>=size) {
            auto input=src.buffer, output=dst.buffer;
            engine.deferGraphPass([input,output,size](vk::RenderGraph& graph) {
                graph.addPass("fake propagation").execute([input,output,size](VkCommandBuffer) {
                    VkBufferCopy copy{0,0,size};vkCmdCopyBuffer(VK_NULL_HANDLE,input->handle(),output->handle(),1,&copy);
                }).build();
            });
            dst.generation=generation;dst.valid=size;
            auto keep=state; const auto slot=engine.slot;
            engine.loop.enqueueSubmitCommit([keep,slot,generation](bool ok) noexcept {
                if(!ok && keep->slots[slot].generation==generation) keep->slots[slot].generation=0;
            });
            return engine.retain(state);
        }
        return false;
    }
    NativeBufferReadView currentNativeReadView(Engine& engine,std::uint64_t generation,VkDeviceSize size,
                                               VkPipelineStageFlags2,VkAccessFlags2) {
        auto& s=state->slots.at(engine.slot);
        if(s.generation!=generation || s.valid<size) return {};
        return {s.buffer->storage,&engine,engine.attempt};
    }
};
} // namespace mgfx

namespace epi_sculpt::water {
struct WaterNativeRead {
    mgfx::NativeBufferReadView view;
    std::string graphName;
    std::uint32_t regionOffset=0,regionBytes=0,allocationBytes=0;
};
struct FakeExternal final : WaterExternalResourceOwner {
    explicit FakeExternal(std::size_t size):allocation(std::make_shared<FakeBytes>(size)) {}
    std::shared_ptr<FakeBytes> allocation;
    bool ready=true;
    std::uint64_t acquiredAttempt=0;
    unsigned acquisitions=0;
};
std::optional<WaterNativeRead> acquireWaterExternal(mgfx::Engine& engine,const WaterExternalField& field) {
    auto owner=std::dynamic_pointer_cast<const FakeExternal>(field.owner);
    if (!owner) return {};
    auto mutableOwner=std::const_pointer_cast<FakeExternal>(owner);
    if (mutableOwner->acquiredAttempt!=engine.attempt) {
        if (!mutableOwner->ready) return {};
        mutableOwner->acquiredAttempt=engine.attempt;++mutableOwner->acquisitions;
        if (!engine.loop.enqueueSubmitCommit([mutableOwner](bool) noexcept { mutableOwner->ready=false; })) return {};
    }
    return WaterNativeRead{{mutableOwner->allocation,&engine,engine.attempt},
                           "fake.external."+std::to_string(reinterpret_cast<std::uintptr_t>(mutableOwner.get())),field.region.byteOffset,
                           field.region.byteSize,field.allocationBytes};
}
#include "raw_history_class.inc"
}
#include "raw_history_impl.inc"

using namespace epi_sculpt::water;
struct Input { WaterPublication publication; std::shared_ptr<FakeExternal> owner; };
Input makeInput(std::uint64_t identity, std::uint32_t axis=2) {
    using Descriptor=epi_sculpt::experiment_clearwater_room_gpu_abi::ClearwaterRoomDescriptorGpu;
    Descriptor d; d.spectrumAxis=axis;d.rippleAxis=axis;
    const std::uint32_t spectralBytes=axis*axis*12u, rippleBytes=axis*axis*8u;
    const std::uint32_t rippleOffset=16u+spectralBytes, allocationSize=rippleOffset+rippleBytes+32u;
    Input result; result.owner=std::make_shared<FakeExternal>(allocationSize);
    for (std::size_t i=0;i<allocationSize;++i) result.owner->allocation->bytes[i]=std::uint8_t((i+identity)%256);
    auto& p=result.publication;
    p.provenance.bodyId="ocean";p.provenance.implementationId="gallery.clearwater";
    p.provenance.instanceId=1;p.provenance.resetEpoch=1;p.provenance.domainGeneration=1;
    p.provenance.publicationGeneration=identity;p.provenance.deviceGeneration=1;p.provenance.transportGeneration=1;
    p.provenance.acceptedTimeSeconds=double(identity);
    WaterExternalField field{{0,1,identity},{16,spectralBytes},allocationSize,result.owner};
    WaterField spectral; spectral.role=FieldRole::SpectralSurface;spectral.schema=FieldSchema::GallerySpectralHeightF32x3V1;
    spectral.width=axis;spectral.height=3u*axis;spectral.external=field;
    WaterField ripple; ripple.role=FieldRole::SolverState;ripple.schema=FieldSchema::GalleryRippleF32x2V1;
    ripple.width=axis;ripple.height=axis;field.region={rippleOffset,rippleBytes};ripple.external=field;
    WaterField metadata;metadata.role=FieldRole::Metadata;metadata.schema=FieldSchema::GalleryClearwaterDescriptorV1;
    auto descriptor=std::make_shared<std::vector<std::uint8_t>>(sizeof d);
    std::memcpy(descriptor->data(),&d,sizeof d);metadata.bytes=descriptor;metadata.width=1;metadata.height=1;
    p.fields={spectral,ripple,metadata};
    return result;
}

int main() try {
    mgfx::Engine engine;
    WaterRawInputHistory history;
    auto held=makeInput(1);
    auto first=history.read(engine,held.publication);
    require(bool(first),"initial raw read");
    auto same=history.read(engine,held.publication);
    require(bool(same) && held.owner->acquisitions==1,"same attempt must share declared copy");
    require(history.observation().acceptedEntries==0,"declaration is not accepted copy");
    const auto firstSpectrum=(*first)[0].view.binding(),firstRipple=(*first)[1].view.binding();
    engine.finish(true,true);
    require(history.observation().acceptedEntries==1 && !held.owner->ready,"recorded copy acceptance");
    for(unsigned i=0;i<2;++i) {
        const auto view=i?firstRipple:firstSpectrum;
        const auto offset=i?64u:16u, count=i?32u:48u;
        require(std::equal(bytes(view.buffer).bytes.begin(),bytes(view.buffer).bytes.end(),
                           held.owner->allocation->bytes.begin()+offset),"pair copied wrong source region");
        require(view.range==count,"copy range");
    }
    engine.next(1);
    auto cached=history.read(engine,held.publication);
    require(bool(cached) && held.owner->acquisitions==1,"accepted snapshot must survive consumed external lease");
    const auto cachedSpectrum=(*cached)[0].view.binding();
    engine.finish(true,true);
    require(bytes(cachedSpectrum.buffer).bytes[0]==held.owner->allocation->bytes[16],"slot propagation");
    engine.next(0);
    auto wrong=held.publication;wrong.provenance.resetEpoch++;
    require(!history.read(engine,wrong),"wrong reset cannot hit retained snapshot");
    wrong=held.publication;wrong.provenance.deviceGeneration++;
    require(!history.read(engine,wrong),"wrong device generation cannot hit retained snapshot");
    wrong=held.publication;wrong.fields[0].external->region.byteOffset+=4;
    require(!history.read(engine,wrong),"wrong source region cannot hit retained snapshot");
    wrong=held.publication;
    auto altered=std::make_shared<std::vector<std::uint8_t>>(*wrong.fields[2].bytes);
    altered->back()^=1;wrong.fields[2].bytes=altered;
    require(!history.read(engine,wrong),"wrong descriptor cannot hit retained snapshot");
    engine.finish(true,true);

    engine.next(1);
    auto failed=makeInput(2);
    auto notRecorded=history.read(engine,failed.publication);
    require(bool(notRecorded),"unrecorded candidate admission");
    engine.finish(true,false);
    engine.next(1);
    require(!history.read(engine,failed.publication),"unrecorded copy must not become reusable");
    auto fresh=makeInput(3);
    require(bool(history.read(engine,fresh.publication)),"fresh source should progress after failed copy");
    engine.finish(true,true);
    engine.next(0);
    const std::array<const WaterPublication*,2> heldAndNew{&held.publication,&fresh.publication};
    history.protect(heldAndNew);
    require(bool(history.read(engine,held.publication)) && bool(history.read(engine,fresh.publication)),
            "held and newer exact sources must coexist after both handoffs are consumed");
    engine.finish(true,true);

    // An ordinary budget refusal happens before external acquisition and is
    // retryable in this same attempt while the original handoff remains ready.
    {
        mgfx::Engine e; WaterRawInputHistory h; auto source=makeInput(19);
        e.refuseRetain=true;
        require(!h.read(e,source.publication) && source.owner->acquisitions==0 && source.owner->ready,
                "pre-acquire budget refusal must retain source");
        e.refuseRetain=false;
        require(bool(h.read(e,source.publication)),"pre-acquire refusal should be retryable");
        e.finish(true,true);
    }
    // Once acquisition consumed a handoff, failed callback admission must not
    // certify a copy or promise exact-source recovery; a new source progresses.
    {
        mgfx::Engine e; WaterRawInputHistory h; auto source=makeInput(20);
        e.loop.callbackLimit=1;
        require(!h.read(e,source.publication),"post-acquire callback refusal must fail");
        e.finish(true,true);e.next(1);e.loop.callbackLimit=100;
        require(!h.read(e,source.publication),"consumed source must not be reacquired");
        auto replacement=makeInput(21);
        require(bool(h.read(e,replacement.publication)),"fresh publication after post-acquire refusal");
        e.finish(true,true);
    }
    // An allocation exception while enqueuing the deferred graph declaration
    // can be caught by a draw alternative. Even when unrelated work submits,
    // the unrecorded candidate is never certified; a fresh source can advance.
    {
        mgfx::Engine e; WaterRawInputHistory h; auto source=makeInput(22);
        e.throwDefer=true;bool caught=false;
        try { (void)h.read(e,source.publication); } catch(const std::bad_alloc&) { caught=true; }
        require(caught && source.owner->acquisitions==1,"post-acquire graph declaration exception");
        e.throwDefer=false;e.finish(true,true);e.next(1);
        require(!h.read(e,source.publication),"unrecorded graph exception cannot restore consumed source");
        auto replacement=makeInput(23);
        require(bool(h.read(e,replacement.publication)),"fresh source after graph declaration exception");
        e.finish(true,true);
    }
    // A rejected submission invalidates the raw candidate even if its copy
    // command was recorded; another publication may still be admitted.
    {
        mgfx::Engine e; WaterRawInputHistory h; auto source=makeInput(30);
        require(bool(h.read(e,source.publication)),"rejected submission preparation");
        e.finish(false,true);e.next(1);
        require(!h.read(e,source.publication),"rejected submission retained no raw copy");
        auto replacement=makeInput(31);
        require(bool(h.read(e,replacement.publication)),"fresh source after rejected submit");
        e.finish(true,true);
    }
    // Pinning too many distinct sources refuses eviction; clearing protection
    // makes the same fresh candidate admissible on a later recording.
    {
        mgfx::Engine e; WaterRawInputHistory h;
        std::vector<Input> inputs;inputs.reserve(9);
        for(std::uint64_t i=40;i<48;++i) {
            inputs.push_back(makeInput(i));require(bool(h.read(e,inputs.back().publication)),"fill history");
            e.finish(true,true);e.next(static_cast<unsigned>(i%2));
        }
        inputs.push_back(makeInput(48));
        std::array<const WaterPublication*,9> protectedInputs{};
        for(unsigned i=0;i<9;++i) protectedInputs[i]=&inputs[i].publication;
        h.protect(protectedInputs);
        require(!h.read(e,inputs.back().publication),"protection overflow must fail closed");
        h.protect({});
        require(bool(h.read(e,inputs.back().publication)),"unprotected entry should be evictable");
        e.finish(true,true);
    }
    // 1024-axis pairs consume 40 MiB for a two-slot ring. A protected A and
    // in-flight B leave insufficient live budget for C even after B is evicted.
    // Once B's fake fence retires, the still-ready C can be admitted.
    {
        mgfx::Engine e; WaterRawInputHistory h;
        auto a=makeInput(70,1024),b=makeInput(71,1024),c=makeInput(72,1024);
        require(bool(h.read(e,a.publication)),"large source A admission");e.finish(true,true);e.next(1);
        require(bool(h.read(e,b.publication)),"large source B admission");e.finish(true,true);e.next(0);
        const std::array<const WaterPublication*,1> protectedA{&a.publication};h.protect(protectedA);
        require(!h.read(e,c.publication),"in-flight retired backing must remain budgeted");
        const auto during=h.observation();
        require(during.retiredRingBytes>0 && during.liveRingBytes==during.residentRingBytes+during.retiredRingBytes &&
                during.liveRingBytes<=WaterRawInputHistory::kMaxResidentBytes,"retired bytes accounting");
        e.finish(true,true);e.next(1);
        require(bool(h.read(e,c.publication)),"retired backing should release after frame completion");
        e.finish(true,true);
    }
    std::cout << "production raw history: identity, copy, retention, admission and failure passed\n";
    return 0;
} catch(const std::exception& e) { std::cerr << e.what() << '\n';return 1; }
