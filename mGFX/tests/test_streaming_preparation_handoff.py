#!/usr/bin/env python3
"""Exercise the showcase's actual preparation handoff on CPU."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
MAIN = ROOT / "mGFX/demo/streaming_showcase/main.cpp"


def extract(text, start):
    position = text.index(start)
    brace = text.index("{", position)
    depth = 1
    end = brace + 1
    while depth:
        if text[end] == "{":
            depth += 1
        elif text[end] == "}":
            depth -= 1
        end += 1
    return text[position:end]


FIXTURE = r'''
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <future>
#include <iostream>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

@ENUM@;
struct PreparedChunk {
    struct { bool success = true; } outcome;
    bool fit = true;
    std::shared_ptr<int> owner;
};
namespace streaming_showcase {
std::string preparationFailureMessage(const PreparedChunk& prepared) {
    return prepared.outcome.success ? "fit diagnostic" : "load diagnostic";
}
}
struct StreamedChunk {
    StreamState state = StreamState::Pending;
    std::future<std::unique_ptr<PreparedChunk>> futurePrepared;
    std::chrono::steady_clock::time_point preparationStarted =
        std::chrono::steady_clock::now() - std::chrono::seconds(1);
    double preparationWaitMs = -42;
    std::string failureReason = "original";
    std::string label = "fixture";
    int handle = 17;
    int cost = 23;
};
@HELPER@

void require(bool condition, const char* message) {
    if (!condition) { std::cerr << message << '\n'; std::exit(1); }
}
using Promise = std::promise<std::unique_ptr<PreparedChunk>>;
struct EmptyError : std::exception {
    const char* what() const noexcept override { return ""; }
};
void attach(StreamedChunk& chunk, Promise& promise) {
    chunk.futurePrepared = promise.get_future();
}
void untouched(const StreamedChunk& chunk) {
    require(chunk.preparationWaitMs == -42 && chunk.failureReason == "original" &&
            chunk.handle == 17 && chunk.cost == 23, "untouched fields changed");
}
void failed(const StreamedChunk& chunk, const char* diagnostic) {
    require(chunk.state == StreamState::Failed, "failure state not published");
    require(chunk.failureReason == diagnostic, "wrong failure diagnostic");
    require(chunk.preparationWaitMs >= 900, "failure wait time not recorded");
    require(chunk.handle == 17 && chunk.cost == 23, "failure changed resident data");
}
int main() {
    using S = StreamState;
    for (const S state : std::array{S::Waiting, S::Loaded, S::Dormant, S::Released, S::Failed}) {
        StreamedChunk chunk;
        chunk.state = state;
        Promise promise;
        attach(chunk, promise);
        promise.set_value(std::make_unique<PreparedChunk>());
        require(!takeReadyPreparation(chunk), "nonpending result consumed");
        require(chunk.state == state && chunk.futurePrepared.valid(), "nonpending state changed");
        untouched(chunk);
    }
    {
        StreamedChunk chunk;
        bool caught = false;
        try { (void)takeReadyPreparation(chunk); }
        catch (const std::logic_error&) { caught = true; }
        require(caught && chunk.state == S::Pending, "invalid future accepted");
        untouched(chunk);
    }
    {
        StreamedChunk chunk;
        Promise promise;
        attach(chunk, promise);
        require(!takeReadyPreparation(chunk), "unfinished future consumed");
        require(chunk.state == S::Pending && chunk.futurePrepared.valid(), "unfinished future changed");
        untouched(chunk);
    }
    {
        StreamedChunk chunk;
        Promise promise;
        attach(chunk, promise);
        auto source = std::make_unique<PreparedChunk>();
        source->owner = std::make_shared<int>(42);
        std::weak_ptr<int> weak = source->owner;
        auto* expected = source.get();
        promise.set_value(std::move(source));
        auto result = takeReadyPreparation(chunk);
        require(result.get() == expected && chunk.state == S::Pending &&
                !chunk.futurePrepared.valid() && chunk.preparationWaitMs >= 900 &&
                chunk.failureReason == "original" && chunk.handle == 17 && chunk.cost == 23,
                "successful handoff changed publication state");
        require(!weak.expired(), "successful result lost ownership");
        result.reset();
        require(weak.expired(), "successful result retained ownership");
    }
    {
        StreamedChunk chunk;
        Promise promise;
        attach(chunk, promise);
        promise.set_value(nullptr);
        require(!takeReadyPreparation(chunk), "null result returned");
        failed(chunk, "preparation returned no result");
    }
    for (bool fitFailure : {false, true}) {
        StreamedChunk chunk;
        Promise promise;
        attach(chunk, promise);
        auto source = std::make_unique<PreparedChunk>();
        source->outcome.success = fitFailure;
        source->fit = false;
        source->owner = std::make_shared<int>(42);
        std::weak_ptr<int> weak = source->owner;
        promise.set_value(std::move(source));
        require(!takeReadyPreparation(chunk), "failed result returned");
        failed(chunk, fitFailure ? "fit diagnostic" : "load diagnostic");
        require(weak.expired(), "failed result retained ownership");
    }
    {
        std::array<StreamedChunk, 2> chunks;
        Promise first, second;
        attach(chunks[0], first);
        attach(chunks[1], second);
        first.set_exception(std::make_exception_ptr(std::runtime_error("worker exploded")));
        second.set_value(std::make_unique<PreparedChunk>());
        int successes = 0;
        for (auto& chunk : chunks) {
            auto prepared = takeReadyPreparation(chunk);
            if (!prepared) continue;
            ++successes;
        }
        failed(chunks[0], "worker exploded");
        require(successes == 1 && chunks[1].state == S::Pending &&
                chunks[1].preparationWaitMs >= 900 &&
                chunks[1].handle == 17 && chunks[1].cost == 23,
                "later successful chunk not consumed");
    }
    {
        StreamedChunk chunk;
        Promise promise;
        attach(chunk, promise);
        promise.set_exception(std::make_exception_ptr(EmptyError()));
        require(!takeReadyPreparation(chunk), "empty exception returned a result");
        require(chunk.state == S::Failed && !chunk.failureReason.empty() &&
                chunk.preparationWaitMs >= 900 && chunk.handle == 17 && chunk.cost == 23,
                "empty exception missing failure diagnostic");
    }
    {
        StreamedChunk chunk;
        Promise promise;
        attach(chunk, promise);
        promise.set_exception(std::make_exception_ptr(std::bad_alloc()));
        bool caught = false;
        try { (void)takeReadyPreparation(chunk); }
        catch (const std::bad_alloc&) { caught = true; }
        require(caught && chunk.state == S::Pending && chunk.preparationWaitMs >= 900 &&
                chunk.failureReason == "original", "bad_alloc did not propagate");
    }
    {
        StreamedChunk chunk;
        Promise promise;
        attach(chunk, promise);
        promise.set_exception(std::make_exception_ptr(37));
        bool caught = false;
        try { (void)takeReadyPreparation(chunk); }
        catch (int value) { caught = value == 37; }
        require(caught && chunk.state == S::Pending && chunk.preparationWaitMs >= 900 &&
                chunk.failureReason == "original", "unknown exception did not propagate");
    }
    std::cout << "preparation handoff contract passed\n";
}
'''


def run(command, env, label, expected=None):
    result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, text=True, timeout=30)
    output = result.stdout + result.stderr
    if expected is not None:
        if result.returncode == 0 or expected not in output:
            raise AssertionError(f"{label} missed its named assertion:\n{output}")
        print(f"{label}: expected runtime failure observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", action="store_true")
    args = parser.parse_args()
    text = MAIN.read_text()
    enum = extract(text, "enum class StreamState")
    helper = extract(text, "std::unique_ptr<PreparedChunk> takeReadyPreparation(")
    completion = text.index("// Check for completed streams")
    handoff = text.index("auto prepared = takeReadyPreparation(chunk);", completion)
    skip = text.index("if (!prepared) continue;", handoff)
    dismiss = text.index("prepared->sources.dismiss();", skip)
    adopt = text.index("engine.adopt(", dismiss)
    if not completion < handoff < skip < dismiss < adopt:
        raise AssertionError("preparation handoff is not wired before native adoption")
    if "engine.adopt(" in helper or "sources.dismiss()" in helper:
        raise AssertionError("native adoption moved into preparation helper")
    if text.count("futurePrepared.get()") != 1 or "futurePrepared.get()" not in helper:
        raise AssertionError("preparation future consumed outside handoff helper")
    output = ROOT / "build-slice-checks/streaming-preparation-handoff"
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="handoff-", dir=output) as temporary:
        work = Path(temporary)
        env = dict(os.environ, TMPDIR=str(work))
        fixture = work / "fixture.cpp"
        binary = work / "fixture"
        flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                 "-fsanitize=undefined", "-fno-sanitize-recover=undefined", "-pthread"]

        def execute(selected_helper, label, expected=None):
            fixture.write_text(FIXTURE.replace("@ENUM@", enum).replace("@HELPER@", selected_helper))
            run(shlex.split(args.compiler) + flags + [str(fixture), "-o", str(binary)], env,
                "compile " + label)
            run([str(binary)], env, label, expected)

        execute(helper, "production")
        if args.control:
            old = "chunk.state = StreamState::Failed;"
            if helper.count(old) != 1:
                raise AssertionError("failure publication mutation boundary changed")
            execute(helper.replace(old, "chunk.state = StreamState::Pending;", 1),
                    "missing-failure-publication", "failure state not published")


if __name__ == "__main__":
    main()
