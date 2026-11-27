#!/usr/bin/env python3
"""Exercise the actual dormant-release helper with a CPU ownership sink.

This extracts the production enum and helper. The controlled Engine
models ownership transfer and completion; it does not execute Vulkan or prove
the native retirement queue or GPU completion.
"""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
MAIN = ROOT / "mGFX/demo/streaming_showcase/main.cpp"


def once(text, marker):
    if text.count(marker) != 1:
        raise AssertionError(f"production extraction marker changed: {marker!r}")
    return text.index(marker)


def run(command, environment):
    result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                            text=True, timeout=90, check=False)
    if result.returncode:
        raise AssertionError(f"command failed ({result.returncode}):\n{result.stdout}{result.stderr}")
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    args = parser.parse_args()
    text = MAIN.read_text()
    enum_start = once(text, "enum class StreamState {")
    enum_end = text.index("};", enum_start) + 2
    state_enum = text[enum_start:enum_end]
    helper_start = once(text, "void releaseDormantChunks(")
    helper_end = once(text, "\n\n}  // namespace")
    if helper_end <= helper_start:
        raise AssertionError("release helper extraction markers out of order")
    helper = text[helper_start:helper_end]
    call = once(text, "if (releaseDormant) releaseDormantChunks(chunks, engine);")
    loaded = once(text, "chunk.state = StreamState::Loaded;")
    frame = once(text, "engine.runFrame(cam, [&](Drawable& d)")
    if not loaded < call < frame:
        raise AssertionError("release call must follow adoption and precede frame recording")

    prefix = r'''#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>
'''
    stubs = r'''
struct Payload { int id; explicit Payload(int n) : id(n) {} };
struct StreamedChunk { StreamState state; std::shared_ptr<Payload> handle; };
struct Engine {
    std::array<unsigned, 16> attempts{};
    std::array<bool, 16> admit{};
    int throws = -1;
    std::vector<std::shared_ptr<Payload>> pending;
    bool tryRetireScene(std::shared_ptr<Payload>& handle) {
        if (!handle) throw std::runtime_error("empty handle retried");
        const int id = handle->id;
        ++attempts.at(static_cast<std::size_t>(id));
        if (id == throws) throw std::runtime_error("injected retirement error");
        if (!admit.at(static_cast<std::size_t>(id))) return false;
        pending.push_back(std::move(handle));
        return true;
    }
};
'''
    checks = r'''
void require(bool condition, const char* message) {
    if (!condition) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
std::shared_ptr<Payload> payload(int id) { return std::make_shared<Payload>(id); }

int main() {
    Engine engine;
    std::array<StreamedChunk, 6> chunks{{
        {StreamState::Waiting, payload(0)}, {StreamState::Pending, payload(1)},
        {StreamState::Loaded, payload(2)}, {StreamState::Failed, payload(3)},
        {StreamState::Released, payload(4)}, {StreamState::Dormant, payload(5)}
    }};
    std::weak_ptr<Payload> retained = chunks[5].handle;
    releaseDormantChunks(chunks, engine);
    require(chunks[5].state == StreamState::Dormant && retained.lock() == chunks[5].handle &&
            engine.attempts[5] == 1 && !retained.expired(), "backpressure retains same owner");
    engine.admit[5] = true;
    releaseDormantChunks(chunks, engine);
    require(chunks[5].state == StreamState::Released && !chunks[5].handle &&
            engine.attempts[5] == 2 && engine.pending.size() == 1 && !retained.expired(),
            "pending submission transfers ownership without early destruction");
    const std::array states{StreamState::Waiting, StreamState::Pending, StreamState::Loaded,
                            StreamState::Failed, StreamState::Released};
    for (int id = 0; id < 5; ++id)
        require(chunks[static_cast<std::size_t>(id)].state == states[static_cast<std::size_t>(id)] &&
                chunks[static_cast<std::size_t>(id)].handle->id == id && engine.attempts[id] == 0,
                "non-dormant chunks left untouched");
    releaseDormantChunks(chunks, engine);
    require(engine.attempts[5] == 2, "no dormant chunks skips retry");
    engine.pending.clear(); // Simulated completion, not a native fence.
    require(retained.expired(), "simulated completion releases queued payload");

    std::array<StreamedChunk, 2> later{{{StreamState::Dormant, payload(6)},
                                        {StreamState::Dormant, payload(7)}}};
    std::weak_ptr<Payload> first = later[0].handle;
    engine.admit[6] = true;
    engine.throws = 7;
    bool threw = false;
    try { releaseDormantChunks(later, engine); }
    catch (const std::runtime_error&) { threw = true; }
    require(threw && later[0].state == StreamState::Released && !later[0].handle &&
            !first.expired() && later[1].state == StreamState::Dormant && later[1].handle,
            "later exception leaves earlier transfer committed");
    engine.throws = -1;
    engine.admit[7] = true;
    releaseDormantChunks(later, engine);
    require(engine.attempts[6] == 1 && engine.attempts[7] == 2 &&
            later[1].state == StreamState::Released && !later[1].handle,
            "retry skips accepted chunk and completes later transfer");
    engine.pending.clear();
    require(first.expired(), "earlier transferred owner survives until simulated completion");
    std::cout << "extracted dormant-release adapter passed controlled CPU ownership checks\n";
}
'''
    with tempfile.TemporaryDirectory(prefix="streaming-dormant-", dir=ROOT / ".work") as temporary:
        work = Path(temporary)
        source, binary = work / "fixture.cpp", work / "fixture"
        source.write_text(prefix + state_enum + "\n" + stubs + helper + "\n" + checks)
        environment = dict(os.environ, TMPDIR=str(work))
        run(shlex.split(args.compiler) + ["-std=c++23", "-O0", "-g0", "-Wall", "-Wextra", "-Werror",
                                          "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                                          str(source), "-o", str(binary)], environment)
        print(run([str(binary)], environment).strip())
        print("No Vulkan, native retirement queue, or GPU completion tested.")


if __name__ == "__main__":
    main()
