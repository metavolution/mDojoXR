"""Exercise IslandCapture's real callback against native-free capture lifecycle refusals."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class IslandCaptureFailures(unittest.TestCase):
    def test_failure_reasons_and_retry(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler unavailable")
        fake = r'''
#pragma once
#include <mgfx/vk/CaptureLifecycle.h>
namespace mgfx::vk {
class FrameLoop {
public:
    CaptureLifecycle captures{1};
    CaptureAdmission requestCaptureOutcome(CaptureOutcomeFn fn) { return captures.request(std::move(fn)); }
    VkResult finishCaptures() noexcept { return VK_SUCCESS; }
};
}
'''
        harness = r'''
#include <mgfx/vk/FrameLoop.h>
#include "3dEpiSculpTMorph/island01/IslandCapture.cpp"
extern "C" int stbi_write_png(const char*,int,int,int,const void*,int) { return 0; }
#include <iostream>
using namespace mgfx::vk;
using epi::island01::IslandCapture;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
int main() {
    FrameLoop loop;
    IslandCapture capture;
    CaptureResult valid{8, 8, VK_FORMAT_R8G8B8A8_UNORM, nullptr};
    auto request = [&] { check(capture.request(loop, "capture.png", 0), "request failed"); };
    auto retry = [&] { request(); check(loop.captures.prepareReadback(0, valid, 0, false)==0, "retry not settled"); };
    request();
    check(loop.captures.prepareReadback(0, valid, 0, false)==0, "missing transfer not refused");
    check(capture.lastError()=="swapchain lacks transfer-source usage", "missing transfer reason lost");
    retry();
    request();
    auto unsupported=valid; unsupported.format=VK_FORMAT_R16_SFLOAT;
    check(loop.captures.prepareReadback(0, unsupported, VK_IMAGE_USAGE_TRANSFER_SRC_BIT, false)==0, "format not refused");
    check(capture.lastError()=="capture requires RGBA8 or BGRA8", "format reason lost");
    request();
    check(loop.captures.prepareReadback(0, valid, VK_IMAGE_USAGE_TRANSFER_SRC_BIT, false)>0, "recording failed");
    check(loop.captures.failRecordedAllocation(0), "allocation failure not delivered");
    check(capture.lastError()=="capture readback allocation failed", "allocation reason lost");
    retry();
    request();
    check(loop.captures.prepareReadback(0, valid, VK_IMAGE_USAGE_TRANSFER_SRC_BIT, false)>0, "recording failed");
    loop.captures.markSubmitted(0, 12);
    loop.captures.complete(0, nullptr);
    check(capture.lastError()=="capture failed after submission", "submitted failure reason lost");
    request();
    loop.captures.stop();
    check(capture.lastError()=="capture cancelled before submission", "cancellation reason lost");
}
'''
        with tempfile.TemporaryDirectory(prefix="island-capture-", dir=ROOT / "mGFX/tests") as name:
            tmp = Path(name)
            header = tmp / "mgfx/vk/FrameLoop.h"
            header.parent.mkdir(parents=True)
            header.write_text(fake)
            source = tmp / "test.cpp"
            source.write_text(harness)
            binary = tmp / "test"
            subprocess.run([compiler, "-std=c++20", "-I", str(tmp), "-I", str(ROOT),
                            "-I", str(ROOT / "mGFX/include"), str(source), "-o", str(binary)],
                           env={**os.environ, "TMPDIR": str(tmp)}, check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
