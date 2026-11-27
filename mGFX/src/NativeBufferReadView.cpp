#include "mgfx/NativeBufferReadView.h"

#include "mgfx/Engine.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"

#include <utility>

namespace mgfx {

NativeBufferReadLease::NativeBufferReadLease(
        Engine& engine, const vk::Buffer& buffer,
        std::shared_ptr<const void> allocationOwner, std::uint64_t retainedBytes,
        NativeBufferReadIdentity identity) noexcept
    : engine_(&engine), device_(engine.context().device().logical()),
      buffer_(buffer.belongsTo(engine.context()) ? buffer.handle() : VK_NULL_HANDLE),
      bytes_(buffer.size()), frameSlot_(engine.activeFrameIndex()),
      attempt_(engine.activeFrameAttempt()), owner_(std::move(allocationOwner)),
      retainedBytes_(retainedBytes), identity_(identity) {}

bool NativeBufferReadLease::validFor(Engine& engine) const noexcept {
    return engine_ == &engine && owner_ && buffer_ != VK_NULL_HANDLE && bytes_ != 0U
        && retainedBytes_ >= bytes_ && identity_.allocation != 0U
        && identity_.handoff != 0U && identity_.publication != 0U && identity_.slot != ~0U
        && device_ == engine.context().device().logical()
        && engine.frameLoop().frameActive() && attempt_ != 0U
        && engine.activeFrameAttempt() == attempt_ && engine.activeFrameIndex() == frameSlot_
        && authorized();
}

NativeBufferReadView NativeBufferReadLease::view(Engine& engine) const noexcept {
    NativeBufferReadView result;
    if (validFor(engine)) {
        result.lease_ = weak_from_this().lock();
        result.bytes_ = bytes_;
    }
    return result;
}

bool NativeBufferReadView::validFor(Engine& engine) const noexcept {
    return lease_ && lease_->validFor(engine) && bytes_ != 0U
        && offset_ <= lease_->bytes_ && bytes_ <= lease_->bytes_ - offset_;
}

bool NativeBufferReadView::retain(Engine& engine) const {
    return validFor(engine)
        && engine.retainFramePayloadResources(lease_->owner_, lease_->retainedBytes_);
}

NativeBufferReadIdentity NativeBufferReadView::identity() const noexcept {
    return lease_ ? lease_->identity_ : NativeBufferReadIdentity{};
}

NativeBufferReadView NativeBufferReadView::subview(
        VkDeviceSize offset, VkDeviceSize bytes) const noexcept {
    if (!lease_ || !validFor(*lease_->engine_) || bytes == 0U
        || offset > bytes_ || bytes > bytes_ - offset) return {};
    NativeBufferReadView result = *this;
    result.offset_ += offset;
    result.bytes_ = bytes;
    return result;
}

VkDescriptorBufferInfo NativeBufferReadView::binding() const noexcept {
    if (!lease_ || !validFor(*lease_->engine_)) return {};
    return {lease_->buffer_, offset_, bytes_};
}
} // namespace mgfx
