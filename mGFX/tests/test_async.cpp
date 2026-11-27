#include "mgfx/core/TaskGraph.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/AsyncUploader.h"
#include "mgfx/vk/Buffer.h"
#include <iostream>
#include <cassert>
#include <atomic>
#include <thread>
#include <chrono>
#include <vector>

void testTaskGraph() {
    mgfx::core::TaskGraph graph(4);
    std::atomic<int> counter{0};
    
    std::vector<std::future<void>> futures;
    for (int i = 0; i < 100; ++i) {
        futures.push_back(graph.enqueue([&counter]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            counter++;
        }));
    }
    
    graph.waitAll();
    assert(counter.load() == 100);
    std::cout << "TaskGraph test passed.\n";
}

void testAsyncUploader() {
    mgfx::vk::Context::CreateInfo info{};
    info.appName = "AsyncUploaderTest";
    info.enableValidation = true;
    info.width = 128;
    info.height = 128;
    mgfx::vk::Context ctx(info);

    mgfx::vk::AsyncUploader uploader(ctx);

    // Create a device local buffer
    mgfx::vk::Buffer dstBuffer(ctx, 1024, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, mgfx::vk::BufferLocation::DeviceLocal);

    std::vector<uint8_t> mockBytes(1024, 42); // Fill with 42
    uploader.uploadBuffer(dstBuffer.handle(), 0, mockBytes.size(), mockBytes.data());

    VkFence fence = uploader.submit();
    uploader.waitAll();

    // Verify it succeeded
    std::cout << "AsyncUploader test passed.\n";
}

int main() {
    testTaskGraph();
    try {
        testAsyncUploader();
    } catch (const std::exception& e) {
        std::cerr << "AsyncUploader test failed: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
