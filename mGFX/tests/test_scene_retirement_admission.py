#!/usr/bin/env python3
"""Run the extracted Engine retirement method with a controlled CPU sink.

This checks method ordering and ownership against the modeled queue and frame
loop. It does not run a native Engine, Vulkan submission, or GPU completion.
"""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
ENGINE = ROOT / "mGFX/src/Engine.cpp"


def run(command, environment, expected=None):
    result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                            text=True, timeout=90, check=False)
    output = result.stdout + result.stderr
    if expected is None:
        if result.returncode:
            raise AssertionError(f"command failed ({result.returncode}):\n{output}")
    elif result.returncode == 0 or expected not in output:
        raise AssertionError(f"control missed named runtime failure ({result.returncode}):\n{output}")
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", action="store_true")
    args = parser.parse_args()
    source = ENGINE.read_text()
    start, end = "bool Engine::tryRetireScene(scene::SceneHandle& handle) {", "bool Engine::enqueueGraphicsImports("
    if source.count(start) != 1 or source.count(end) != 1:
        raise AssertionError("production retirement extraction boundary changed")
    begin, finish = source.index(start), source.index(end)
    if finish <= begin:
        raise AssertionError("production retirement boundaries out of order")
    method = source[begin:finish]

    prefix = r'''#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>
struct Material {};
struct Payload { int id; explicit Payload(int value) : id(value) {} };
namespace scene {
struct SceneHandle { Material* m_matLib; std::shared_ptr<Payload> payload; };
}
namespace vk {
struct FrameLoop {
    enum class SubmissionCompletionPoll { Complete, Pending, DeviceLost, InvalidSerial, Unavailable };
    bool active = false;
    SubmissionCompletionPoll completion = SubmissionCompletionPoll::Pending;
    std::uint64_t last = 17, completed = 16, polled = 0;
    unsigned polls = 0;
    bool frameActive() const { return active; }
    std::uint64_t lastSubmittedSerial() const { return last; }
    std::uint64_t completedSubmissionSerial() const { return completed; }
    SubmissionCompletionPoll pollSubmissionCompletion(std::uint64_t serial) {
        ++polls; polled = serial; return completion;
    }
};
}
struct RetiredScenes {
    struct Entry { std::uint64_t serial; scene::SceneHandle handle; };
    std::vector<Entry> entries;
    bool available = true;
    unsigned retireCalls = 0;
    bool canRetire() const { return available; }
    void retire(unsigned, std::uint64_t serial, scene::SceneHandle&& handle) {
        ++retireCalls; entries.push_back({serial, std::move(handle)});
    }
};
struct Engine {
    vk::FrameLoop* m_loop;
    std::unique_ptr<Material> m_materialLibrary = std::make_unique<Material>();
    RetiredScenes m_retiredScenes{};
    unsigned collections = 0;
    void collectRetiredSceneResources(std::uint64_t completed) {
        ++collections;
        auto& entries = m_retiredScenes.entries;
        std::erase_if(entries, [completed](const auto& e) { return e.serial <= completed; });
    }
    bool tryRetireScene(scene::SceneHandle&);
};
'''
    checks = r'''
void require(bool condition, const char* message) {
    if (!condition) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
int main() {
    using Poll = vk::FrameLoop::SubmissionCompletionPoll;
    for (auto status : {Poll::DeviceLost, Poll::InvalidSerial, Poll::Unavailable}) {
        vk::FrameLoop loop; loop.completion = status; loop.completed = 17;
        Engine engine{&loop};
        scene::SceneHandle old{engine.m_materialLibrary.get(), std::make_shared<Payload>(1)};
        std::weak_ptr<Payload> oldOwner = old.payload;
        engine.m_retiredScenes.retire(0, 17, std::move(old));
        engine.m_retiredScenes.retireCalls = 0;
        scene::SceneHandle candidate{engine.m_materialLibrary.get(), std::make_shared<Payload>(2)};
        const auto* original = candidate.payload.get();
        require(!engine.tryRetireScene(candidate) && candidate.payload.get() == original &&
                engine.collections == 0 && engine.m_retiredScenes.retireCalls == 0 &&
                engine.m_retiredScenes.entries.size() == 1 && !oldOwner.expired(),
                "unsafe completion must retain every owner before collecting");
        require(loop.polls == 1 && loop.polled == loop.last, "unsafe poll checks accepted serial");
    }
    {
        vk::FrameLoop loop; Engine engine{&loop};
        scene::SceneHandle candidate{engine.m_materialLibrary.get(), std::make_shared<Payload>(3)};
        std::weak_ptr<Payload> owner = candidate.payload;
        require(engine.tryRetireScene(candidate) && !candidate.payload && !owner.expired() &&
                loop.polls == 1 && loop.polled == loop.last && engine.collections == 2 &&
                engine.m_retiredScenes.retireCalls == 1 && engine.m_retiredScenes.entries.size() == 1 &&
                engine.m_retiredScenes.entries[0].serial == loop.last,
                "pending submission queues transferred owner under accepted serial");
        loop.completed = loop.last;
        engine.collectRetiredSceneResources(loop.completed);
        require(owner.expired(), "simulated completion releases queued owner");
    }
    {
        vk::FrameLoop loop; loop.completion = Poll::Complete; loop.completed = loop.last;
        Engine engine{&loop};
        scene::SceneHandle candidate{engine.m_materialLibrary.get(), std::make_shared<Payload>(4)};
        std::weak_ptr<Payload> owner = candidate.payload;
        require(engine.tryRetireScene(candidate) && !candidate.payload && owner.expired() &&
                engine.collections == 2 && engine.m_retiredScenes.retireCalls == 1,
                "complete submission permits immediate modeled collection");
    }
    {
        vk::FrameLoop loop; Engine engine{&loop}; engine.m_retiredScenes.available = false;
        scene::SceneHandle candidate{engine.m_materialLibrary.get(), std::make_shared<Payload>(5)};
        const auto* original = candidate.payload.get();
        require(!engine.tryRetireScene(candidate) && candidate.payload.get() == original &&
                engine.collections == 1 && engine.m_retiredScenes.retireCalls == 0,
                "backpressure preserves candidate owner");
    }
    {
        vk::FrameLoop loop; loop.active = true; Engine engine{&loop};
        scene::SceneHandle candidate{engine.m_materialLibrary.get(), std::make_shared<Payload>(6)};
        bool caught = false;
        try { (void)engine.tryRetireScene(candidate); } catch (const std::logic_error&) { caught = true; }
        require(caught && loop.polls == 0 && engine.collections == 0 && candidate.payload,
                "active frame throws before polling or ownership effects");
        loop.active = false;
        Material other;
        candidate.m_matLib = &other;
        caught = false;
        try { (void)engine.tryRetireScene(candidate); } catch (const std::invalid_argument&) { caught = true; }
        require(caught && loop.polls == 0 && engine.collections == 0 && candidate.payload,
                "foreign engine throws before polling or ownership effects");
    }
    std::cout << "extracted Engine retirement admission passed controlled CPU ownership checks\n";
}
'''
    with tempfile.TemporaryDirectory(prefix="scene-retirement-", dir=ROOT / ".work") as temporary:
        work = Path(temporary)
        fixture, binary = work / "fixture.cpp", work / "fixture"
        environment = dict(os.environ, TMPDIR=str(work))

        def compile_and_run(extracted, expected=None):
            fixture.write_text(prefix + extracted + checks)
            run(shlex.split(args.compiler) + ["-std=c++23", "-O0", "-g0", "-Wall", "-Wextra", "-Werror",
                                              "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                                              str(fixture), "-o", str(binary)], environment)
            return run([str(binary)], environment, expected)

        print(compile_and_run(method).strip())
        if args.control:
            guard = "if (completion != Completion::Complete && completion != Completion::Pending) return false;"
            if method.count(guard) != 1:
                raise AssertionError("completion guard mutation boundary changed")
            compile_and_run(method.replace(guard, guard.replace("return false;", "{}"), 1),
                            "unsafe completion must retain every owner before collecting")
            print("removed completion refusal: expected runtime failure observed")
    print("No native Engine, retirement queue, Vulkan submission, or GPU completion tested.")


if __name__ == "__main__":
    main()
