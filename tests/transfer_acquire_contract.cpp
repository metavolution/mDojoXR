// Execute the production queue against isolated native-owner doubles. They
// expose only immutable handle/range facts; no Vulkan behavior is simulated.
#include "mgfx/TransferAcquireQueue.h"
#include "mgfx/TransferAcquireBarrier.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Image.h"

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <thread>

namespace {
std::atomic<bool> watchAllocations{false};
std::atomic<unsigned> allocations{0};

bool require(bool value, const char* message) {
    if (!value) std::cerr << "FAIL: " << message << '\n';
    return value;
}

template<class Exception, class F>
bool rejects(F&& function) {
    try { function(); }
    catch (const Exception&) { return true; }
    return false;
}

mgfx::ImageAcquire image(std::uintptr_t id) {
    return {std::make_shared<mgfx::vk::Image>(reinterpret_cast<VkImage>(id)),
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
}
mgfx::BufferAcquire buffer(std::uintptr_t id) {
    return {std::make_shared<mgfx::vk::Buffer>(reinterpret_cast<VkBuffer>(id), 64),
            0, 64, VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT, VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT};
}
struct FrameStorage {
    std::vector<mgfx::ImageAcquire> images;
    std::vector<mgfx::BufferAcquire> buffers;
    explicit FrameStorage(mgfx::TransferAcquireCapacity capacity) {
        images.reserve(capacity.images);
        buffers.reserve(capacity.buffers);
    }
};
}

void* operator new(std::size_t size) {
    if (watchAllocations.load()) ++allocations;
    if (void* memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

int main() {
    using namespace mgfx;
    bool ok = true;
    constexpr TransferAcquireCapacity capacity{2, 2};
    TransferAcquireQueue queue(capacity);
    FrameStorage frame(capacity);
    ok &= require(!queue.drain(frame.images, frame.buffers), "empty queue has no lease");

    // The second resource kind rejects a complete mixed producer batch. No
    // image prefix or moved-from caller record can leak into the queue.
    std::vector<ImageAcquire> firstImages{image(1)};
    std::vector<BufferAcquire> tooManyBuffers{buffer(2), buffer(3), buffer(4)};
    try {
        queue.publish(std::move(firstImages), std::move(tooManyBuffers));
        ok = require(false, "mixed overflow must reject") && ok;
    } catch (const TransferAcquireCapacityError& error) {
        ok &= require(error.kind() == TransferAcquireCapacityError::Kind::Buffers &&
                      error.requested() == 3 && error.available() == 2,
                      "overflow retains typed demand facts");
    }
    ok &= require(firstImages[0].image && tooManyBuffers[0].buffer &&
                  !queue.drain(frame.images, frame.buffers),
                  "mixed rejection preserves both caller and queue");

    auto invalidImage = image(7);
    invalidImage.dstAccessMask = VK_ACCESS_2_NONE;
    std::vector<ImageAcquire> invalidImages{image(6), invalidImage};
    ok &= require(rejects<std::invalid_argument>([&] {
        queue.publish(std::move(invalidImages), {});
    }) && invalidImages[0].image && !queue.drain(frame.images, frame.buffers),
    "invalid trailing scope cannot publish an earlier valid image");
    // Two releases of one buffer must stay separate, including an untouched gap.
    auto owner = buffer(20).buffer;
    std::vector<BufferAcquire> slices{
        {owner, 4, 12, VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT, VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT},
        {owner, 32, 8, VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT, VK_ACCESS_2_INDEX_READ_BIT}};
    queue.publish({}, std::move(slices));
    ok &= require(queue.drain(frame.images, frame.buffers) && frame.buffers.size() == 2,
                  "distinct same-owner ranges remain separate");
    const auto a = bufferAcquireBarrier(frame.buffers[0], 2, 3);
    const auto b = bufferAcquireBarrier(frame.buffers[1], 2, 3);
    ok &= require(a.buffer == b.buffer && a.offset == 4 && a.size == 12 &&
                  b.offset == 32 && b.size == 8 && a.srcQueueFamilyIndex == 2 &&
                  b.dstQueueFamilyIndex == 3 && a.dstAccessMask == VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT &&
                  b.dstAccessMask == VK_ACCESS_2_INDEX_READ_BIT,
                  "graphics barriers preserve exact ranges and scopes");
    queue.resolve(false, frame.images, frame.buffers);
    ok &= require(queue.drain(frame.images, frame.buffers) &&
                  frame.buffers[0].offset == 4 && frame.buffers[1].offset == 32,
                  "failed submission retries both exact ranges");
    queue.resolve(true, frame.images, frame.buffers);
    frame.buffers.clear();

    auto invalidBuffer = buffer(8);
    invalidBuffer.size = 65;
    std::vector<BufferAcquire> invalidBuffers{invalidBuffer};
    ok &= require(rejects<std::invalid_argument>([&] {
        queue.publish({}, std::move(invalidBuffers));
    }), "buffer range cannot exceed native owner");
    invalidBuffers[0] = buffer(8);
    invalidBuffers[0].offset = 60;
    invalidBuffers[0].size = 5;
    ok &= require(rejects<std::invalid_argument>([&] {
        queue.publish({}, std::move(invalidBuffers));
    }), "offset and size cannot exceed owner");
    invalidBuffers[0].offset = std::numeric_limits<std::size_t>::max();
    invalidBuffers[0].size = 2;
    ok &= require(rejects<std::invalid_argument>([&] {
        queue.publish({}, std::move(invalidBuffers));
    }), "overflowing range is rejected");
    invalidBuffers[0] = buffer(8);
    invalidBuffers[0].dstStageMask = VK_PIPELINE_STAGE_2_NONE;
    ok &= require(rejects<std::invalid_argument>([&] {
        queue.publish({}, std::move(invalidBuffers));
    }), "buffer consumer stage must be explicit");
    std::vector<ImageAcquire> nullImages{ImageAcquire{}};
    ok &= require(rejects<std::invalid_argument>([&] {
        queue.publish(std::move(nullImages), {});
    }), "missing owned image is rejected");

    std::vector<BufferAcquire> firstBuffers{buffer(9)};
    auto retainedImage = firstImages[0].image;
    queue.publish(std::move(firstImages), std::move(firstBuffers));
    std::vector<ImageAcquire> unpreparedImages;
    std::vector<BufferAcquire> unpreparedBuffers;
    ok &= require(rejects<std::logic_error>([&] {
        (void)queue.drain(unpreparedImages, unpreparedBuffers);
    }), "unprepared drain cannot consume queued work");
    ok &= require(queue.drain(frame.images, frame.buffers) && frame.images.size() == 1 &&
                  frame.buffers.size() == 1, "mixed lease is complete");
    FrameStorage secondFrame(capacity);
    ok &= require(rejects<std::logic_error>([&] {
        (void)queue.drain(secondFrame.images, secondFrame.buffers);
    }), "a second outstanding lease cannot alias the recording");

    // Another producer can publish during recording, but failed submission
    // still has room to restore the ENTIRE earlier lease without allocating.
    bool producerAccepted = false;
    std::thread producer([&] {
        std::vector<ImageAcquire> images{image(10)};
        std::vector<BufferAcquire> buffers{buffer(11)};
        queue.publish(std::move(images), std::move(buffers));
        producerAccepted = true;
    });
    producer.join();
    std::vector<ImageAcquire> overLease{image(12)};
    ok &= require(producerAccepted && rejects<TransferAcquireCapacityError>([&] {
        queue.publish(std::move(overLease), {});
    }) && overLease[0].image, "recording demand remains charged to capacity");
    allocations = 0;
    watchAllocations = true;
    queue.resolve(false, frame.images, frame.buffers);
    const bool retried = queue.drain(frame.images, frame.buffers);
    queue.resolve(true, frame.images, frame.buffers);
    watchAllocations = false;
    ok &= require(retried && frame.images.size() == 2 && frame.buffers.size() == 2 &&
                  allocations == 0, "rollback/retry/commit allocate nothing and lose no resource");
    ok &= require(frame.images[0].image->handle() == reinterpret_cast<VkImage>(10) &&
                  frame.images[1].image == retainedImage,
                  "new producer and rejected recording both survive");
    ok &= require(!queue.drain(secondFrame.images, secondFrame.buffers),
                  "accepted acquires are not replayed");

    // Queue acceptance is NOT GPU retirement. A frame slot keeps the last
    // strong owner until the test supplies its explicit retirement boundary.
    retainedImage.reset();
    std::weak_ptr<vk::Image> weak = frame.images[1].image;
    ok &= require(!weak.expired(), "accepted frame retains native owner");
    secondFrame.images.clear();
    ok &= require(!weak.expired(), "another frame slot cannot retire submitted owners");
    frame.images.clear();
    frame.buffers.clear();
    ok &= require(weak.expired(), "selected retired slot releases its owner");

    // Publication itself and a fresh successful lease use preallocated stores.
    std::vector<ImageAcquire> nextImages{image(13), image(14)};
    std::vector<BufferAcquire> nextBuffers{buffer(15), buffer(16)};
    allocations = 0;
    watchAllocations = true;
    queue.publish(std::move(nextImages), std::move(nextBuffers));
    const bool accepted = queue.drain(secondFrame.images, secondFrame.buffers);
    queue.resolve(true, secondFrame.images, secondFrame.buffers);
    watchAllocations = false;
    ok &= require(accepted && allocations == 0, "publication and handoff do not allocate");

    TransferAcquireQueue disabled({0, 0});
    FrameStorage empty({0, 0});
    disabled.publish({}, {});
    std::vector<ImageAcquire> disabledImages{image(17)};
    ok &= require(!disabled.drain(empty.images, empty.buffers) &&
                  rejects<TransferAcquireCapacityError>([&] {
                      disabled.publish(std::move(disabledImages), {});
                  }), "zero capacity admits only empty producers");
    if (!ok) return 1;
    std::cout << "transfer acquire transaction contract: OK\n";
}
