#!/usr/bin/env python3
"""Exercise the showcase's actual nearest-selection state publication on CPU."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
DEMO = ROOT / "mGFX/demo/streaming_showcase"
MAIN = DEMO / "main.cpp"


def run(command, env, label, expected=None):
    result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, text=True, timeout=120)
    output = result.stdout + result.stderr
    if expected is not None:
        if result.returncode == 0 or expected not in output:
            raise AssertionError(f"{label} missed its named assertion:\n{output}")
        print(f"{label}: expected runtime failure observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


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
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include "NearestReplay.h"
#include "ReplayBounds.h"
namespace scene = mgfx::scene;
namespace math { struct vec3 { float x, y, z; }; }
static bool countAllocations = false;
static std::size_t allocationCount = 0;
void* operator new(std::size_t size) {
    if (countAllocations) ++allocationCount;
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
@ENUM@;
struct StreamedChunk {
    math::vec3 position{};
    StreamState state{};
    scene::SceneReplayCost replayCost{};
    std::shared_ptr<int> owner;
    std::optional<streaming_showcase::ReplayBounds> replayBounds;
};
@HELPER@
void require(bool ok, const char* message) {
    if (!ok) { std::cerr << message << '\n'; std::exit(1); }
}
int main() {
    using S = StreamState;
    std::array<StreamedChunk, 8> chunks{};
    const std::array<S, 8> initial{S::Loaded, S::Dormant, S::Dormant, S::Loaded,
                                    S::Waiting, S::Pending, S::Failed, S::Released};
    for (std::size_t i = 0; i < chunks.size(); ++i) {
        chunks[i].state = initial[i];
        chunks[i].position = {float(i), 0, 0};
        chunks[i].owner = std::make_shared<int>(int(i));
    }
    chunks[0].replayCost = {4, 1}; // Nearest, but too many queue items.
    chunks[1].replayCost = {1, 8}; // Next nearest, but too many bytes.
    chunks[2].replayCost = {1, 3};
    chunks[3].replayCost = {2, 2};
    std::array<int*, 8> owners{};
    for (std::size_t i = 0; i < chunks.size(); ++i) owners[i] = chunks[i].owner.get();
    std::array<streaming_showcase::NearestReplayCandidate, 8> scratch{};
    std::array<std::size_t, 8> output{};
    const auto checkOwners = [&] {
        for (std::size_t i = 0; i < chunks.size(); ++i)
            require(chunks[i].owner.get() == owners[i] && chunks[i].owner.use_count() == 1 &&
                    *chunks[i].owner == int(i), "owner changed");
    };
    const auto checkNonresident = [&] {
        for (std::size_t i = 4; i < chunks.size(); ++i)
            require(chunks[i].state == initial[i], "nonresident state changed");
    };
    countAllocations = true;
    const auto total = selectNearestChunks(chunks, {0, 0, 0}, {3, 5}, 2, scratch, output);
    countAllocations = false;
    require(allocationCount == 0, "valid selection allocated");
    require(total.queueItems == 3 && total.dynamicInstanceBytes == 5 &&
            chunks[0].state == S::Dormant && chunks[1].state == S::Dormant &&
            chunks[2].state == S::Loaded && chunks[3].state == S::Loaded,
            "nearest affordable residents not published");
    checkNonresident(); checkOwners();
    const auto moved = selectNearestChunks(chunks, {0, 0, 0}, {4, 1}, 1, scratch, output);
    require(moved.queueItems == 4 && moved.dynamicInstanceBytes == 1 &&
            chunks[0].state == S::Loaded && chunks[2].state == S::Dormant &&
            chunks[3].state == S::Dormant, "dormant resident not reactivated");
    const auto movedAgain = selectNearestChunks(chunks, {3, 0, 0}, {2, 2}, 1, scratch, output);
    require(movedAgain.queueItems == 2 && chunks[3].state == S::Loaded &&
            chunks[0].state == S::Dormant, "camera move did not reactivate nearest resident");
    checkNonresident(); checkOwners();
    const auto empty = selectNearestChunks(chunks, {0, 0, 0}, {0, 0}, 2, scratch, output);
    require(empty.queueItems == 0 && empty.dynamicInstanceBytes == 0 &&
            chunks[0].state == S::Dormant && chunks[1].state == S::Dormant &&
            chunks[2].state == S::Dormant && chunks[3].state == S::Dormant,
            "empty budget did not deactivate residents");
    checkNonresident(); checkOwners();
    (void)selectNearestChunks(chunks, {3, 0, 0}, {2, 2}, 1, scratch, output);
    require(chunks[3].state == S::Loaded, "resident not reactivated after empty plan");
    allocationCount = 0;
    countAllocations = true;
    const auto outOfRange = selectNearestChunks(chunks, {100, 0, 0}, {5, 8}, 4, scratch, output, 50, 4.0);
    require(outOfRange.queueItems == 0 && outOfRange.dynamicInstanceBytes == 0 &&
            chunks[0].state == S::Dormant && chunks[1].state == S::Dormant &&
            chunks[2].state == S::Dormant && chunks[3].state == S::Dormant,
            "radius move did not deactivate all residents");
    const auto back = selectNearestChunks(chunks, {3, 0, 0}, {2, 2}, 1, scratch, output, 50, 1.0);
    require(back.queueItems == 2 && chunks[3].state == S::Loaded,
            "radius return did not reactivate resident");
    countAllocations = false;
    require(allocationCount == 0, "radius selection allocated");
    checkNonresident(); checkOwners();
    const auto rejected = [&](math::vec3 eye, std::size_t capacity,
                              std::span<streaming_showcase::NearestReplayCandidate> work,
                              std::span<std::size_t> result, unsigned hysteresis = 0,
                              double radius = std::numeric_limits<double>::infinity()) {
        std::array<S, 8> before{};
        for (std::size_t i = 0; i < chunks.size(); ++i) before[i] = chunks[i].state;
        bool threw = false;
        try { (void)selectNearestChunks(chunks, eye, {3, 5}, capacity, work, result, hysteresis, radius); }
        catch (const std::invalid_argument&) { threw = true; }
        require(threw, "invalid selection accepted");
        for (std::size_t i = 0; i < chunks.size(); ++i)
            require(chunks[i].state == before[i], "invalid selection changed states");
        checkOwners();
    };
    chunks[3].position.x = std::numeric_limits<float>::quiet_NaN();
    rejected({0, 0, 0}, 2, scratch, output);
    chunks[3].position.x = 3;
    rejected({0, 0, 0}, 2, std::span(scratch).first(7), output);
    rejected({0, 0, 0}, 2, scratch, std::span(output).first(1));
    rejected({0, 0, 0}, 0, scratch, output);
    rejected({0, 0, 0}, 2, scratch, output,
             streaming_showcase::kMaxNearestReplayHysteresisPercent + 1);
    rejected({0, 0, 0}, 2, scratch, output, 0, -1.0);
    rejected({0, 0, 0}, 2, scratch, output, 0, std::numeric_limits<double>::quiet_NaN());

    std::array<StreamedChunk, 2> bounded{};
    for (std::size_t i = 0; i < bounded.size(); ++i) {
        bounded[i].state = S::Dormant;
        bounded[i].replayCost = {1, 1};
        bounded[i].owner = std::make_shared<int>(int(i));
    }
    bounded[0].position = {20, 0, 0};
    bounded[1].position = {0.5f, 0, 0};
    bounded[0].replayBounds = streaming_showcase::ReplayBounds{{-1, -1, -1}, {21, 1, 1}};
    bounded[1].replayBounds = streaming_showcase::ReplayBounds{{0.5, -0.1, -0.1}, {0.8, 0.1, 0.1}};
    std::array<streaming_showcase::NearestReplayCandidate, 2> boundScratch{};
    std::array<std::size_t, 2> boundOutput{};
    const auto checkBoundOwners = [&] {
        for (std::size_t i = 0; i < bounded.size(); ++i)
            require(bounded[i].owner.use_count() == 1 && *bounded[i].owner == int(i),
                    "bounds selection changed owners");
    };
    allocationCount = 0;
    countAllocations = true;
    (void)selectNearestChunks(bounded, {0, 0, 0}, {1, 1}, 1, boundScratch, boundOutput);
    require(bounded[1].state == S::Loaded, "default ranking still uses chunk origin");
    (void)selectNearestChunks(bounded, {0, 0, 0}, {1, 1}, 1, boundScratch, boundOutput, 0, 0.0625, true);
    require(bounded[0].state == S::Loaded && bounded[1].state == S::Dormant,
            "bounds ranking uses geometry instead of distant origin");
    (void)selectNearestChunks(bounded, {22, 0, 0}, {1, 1}, 1, boundScratch, boundOutput, 50, 1.0, true);
    require(bounded[0].state == S::Loaded, "bounds radius includes touching boundary");
    (void)selectNearestChunks(bounded, {22.01f, 0, 0}, {1, 1}, 1, boundScratch, boundOutput, 50, 1.0, true);
    require(bounded[0].state == S::Dormant && bounded[1].state == S::Dormant,
            "bounds hard radius overrides active hysteresis");
    (void)selectNearestChunks(bounded, {0, 0, 0}, {1, 1}, 1, boundScratch, boundOutput, 50, 1.0, true);
    require(bounded[0].state == S::Loaded, "bounds return reactivates resident");
    bounded[0].replayCost = {2, 1};
    const auto boundedCost = selectNearestChunks(bounded, {0, 0, 0}, {1, 1}, 1, boundScratch, boundOutput, 0, 1.0, true);
    require(boundedCost.queueItems == 1 && bounded[1].state == S::Loaded && bounded[0].state == S::Dormant,
            "bounds ranking still skips unaffordable chunks");
    countAllocations = false;
    require(allocationCount == 0, "bounds selection allocated");
    checkBoundOwners();
    const auto rejectBounds = [&](math::vec3 eye) {
        const std::array before{bounded[0].state, bounded[1].state};
        boundOutput = {41, 42};
        bool threw = false;
        try { (void)selectNearestChunks(bounded, eye, {1, 1}, 1, boundScratch, boundOutput, 0, 1.0, true); }
        catch (const std::invalid_argument&) { threw = true; }
        require(threw && bounded[0].state == before[0] && bounded[1].state == before[1] &&
                boundOutput == std::array<std::size_t, 2>{41, 42},
                "invalid bounds preserve selection and output");
        checkBoundOwners();
    };
    const auto validBounds = *bounded[0].replayBounds;
    bounded[0].replayBounds.reset();
    rejectBounds({0, 0, 0});
    bounded[0].replayBounds = validBounds;
    bounded[0].replayBounds->minimum[0] = 22;
    rejectBounds({0, 0, 0});
    bounded[0].replayBounds = validBounds;
    bounded[0].replayBounds->maximum[0] = std::numeric_limits<double>::infinity();
    rejectBounds({0, 0, 0});
    bounded[0].replayBounds = validBounds;
    rejectBounds({std::numeric_limits<float>::quiet_NaN(), 0, 0});
    bounded[0].state = S::Waiting;
    bounded[0].replayBounds.reset();
    (void)selectNearestChunks(bounded, {0, 0, 0}, {1, 1}, 1, boundScratch, boundOutput, 0, 1.0, true);
    require(bounded[0].state == S::Waiting && bounded[1].state == S::Loaded,
            "nonresident bounds are ignored");
    checkBoundOwners();

    std::array<StreamedChunk, 2> stable{};
    for (std::size_t i = 0; i < stable.size(); ++i) {
        stable[i].position = {float(i * 2), 0, 0};
        stable[i].state = i == 0 ? S::Loaded : S::Dormant;
        stable[i].replayCost = {1, 1};
        stable[i].owner = std::make_shared<int>(int(i));
    }
    std::array<streaming_showcase::NearestReplayCandidate, 2> stableScratch{};
    std::array<std::size_t, 2> stableOutput{};
    allocationCount = 0;
    countAllocations = true;
    for (float x : std::array{0.99f, 1.01f, 0.99f, 1.01f}) {
        const auto cost = selectNearestChunks(stable, {x, 0, 0}, {1, 1}, 1,
                                              stableScratch, stableOutput, 15);
        require(cost.queueItems == 1 && cost.dynamicInstanceBytes == 1 &&
                stable[0].state == S::Loaded && stable[1].state == S::Dormant,
                "boundary hysteresis lost active chunk");
    }
    (void)selectNearestChunks(stable, {1.3f, 0, 0}, {1, 1}, 1, stableScratch, stableOutput, 15);
    require(stable[1].state == S::Loaded, "closer challenger did not replace incumbent");
    (void)selectNearestChunks(stable, {0.99f, 0, 0}, {1, 1}, 1, stableScratch, stableOutput, 15);
    require(stable[1].state == S::Loaded, "reverse boundary jitter lost incumbent");
    (void)selectNearestChunks(stable, {0.7f, 0, 0}, {1, 1}, 1, stableScratch, stableOutput, 15);
    require(stable[0].state == S::Loaded, "reverse challenger did not replace incumbent");
    (void)selectNearestChunks(stable, {1.01f, 0, 0}, {1, 1}, 1, stableScratch, stableOutput, 0);
    require(stable[1].state == S::Loaded, "zero hysteresis changed exact nearest behavior");
    countAllocations = false;
    require(allocationCount == 0, "hysteresis selection allocated");
    for (std::size_t i = 0; i < stable.size(); ++i)
        require(stable[i].owner.use_count() == 1 && *stable[i].owner == int(i),
                "hysteresis changed owner");
    std::cout << "nearest selection contract passed\n";
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", action="store_true")
    args = parser.parse_args()
    text = MAIN.read_text()
    enum = extract(text, "enum class StreamState")
    helper = extract(text, "scene::SceneReplayCost selectNearestChunks(")
    orbit = text.index("// Camera orbit")
    selection = text.index("admittedReplayCost = selectNearestChunks(", orbit)
    frame = text.index("engine.runFrame(cam", selection)
    if not orbit < text.index("cam.eye =", orbit) < selection < frame:
        raise AssertionError("selection not wired after camera orbit and before frame")
    publication = text.index("chunk.handle = std::move(handle);")
    state = text.index("chunk.state = nearestReplayCapacity != 0 ? StreamState::Dormant : StreamState::Loaded;")
    if not publication < state < orbit:
        raise AssertionError("nearest candidate state published before handle")
    if 'options->nearestReplayHysteresisPercent' not in text or \
       'nearestReplayHysteresisPercent, nearestReplayRadiusSquared, replayBoundsEnabled);' not in text[selection:frame]:
        raise AssertionError("hysteresis option not wired to frame selection")
    if 'options->nearestReplayRadiusSquared' not in text or \
       'hysteresisPercent, maxDistanceSquared)' not in helper:
        raise AssertionError("radius option not wired through selection to planner")
    if ('options->replayBounds' not in text or
            'progress.get(), replayBoundsEnabled)' not in text or
            'chunk.replayBounds = prepared->replayBounds;' not in text or
            text.index('chunk.replayBounds = prepared->replayBounds;') > state):
        raise AssertionError("bounds option or prepared metadata not wired before publication")
    glm = (ROOT / "build/mgfx-core-system/_deps/glm-src").resolve()
    if not (glm / "glm/glm.hpp").is_file():
        raise SystemExit("project-local GLM headers unavailable")
    output = ROOT / "build-slice-checks/streaming-nearest-selection"
    output.mkdir(parents=True, exist_ok=True)
    compiler = shlex.split(args.compiler)
    with tempfile.TemporaryDirectory(prefix="selection-", dir=output) as temporary:
        work = Path(temporary)
        env = dict(os.environ, TMPDIR=str(work))
        flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                 "-Wno-missing-field-initializers", "-Wno-class-memaccess",
                 "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                 "-I" + str(DEMO), "-I" + str(ROOT / "mGFX/include")]
        fixture = work / "fixture.cpp"
        binary = work / "fixture"
        def execute(selected_helper, label, expected=None):
            fixture.write_text(FIXTURE.replace("@ENUM@", enum).replace("@HELPER@", selected_helper))
            run(compiler + flags + [str(fixture), "-o", str(binary)], env, "compile " + label)
            run([str(binary)], env, label, expected)
        execute(helper, "production")
        if args.control:
            old = "const bool resident = chunk.state == StreamState::Loaded || chunk.state == StreamState::Dormant;"
            if helper.count(old) != 1:
                raise AssertionError("resident mutation boundary changed")
            execute(helper.replace(old, "const bool resident = chunk.state == StreamState::Loaded;", 1),
                    "exclude-dormant", "nearest affordable residents not published")
            margin = "candidates.first(chunks.size()), limits, capacity, selected, hysteresisPercent, maxDistanceSquared)"
            if helper.count(margin) != 1:
                raise AssertionError("hysteresis forwarding mutation boundary changed")
            ignored = '(hysteresisPercent > streaming_showcase::kMaxNearestReplayHysteresisPercent ? hysteresisPercent : 0u)'
            execute(helper.replace(margin, margin.replace('hysteresisPercent,', ignored + ','), 1),
                    "ignore-hysteresis", "boundary hysteresis lost active chunk")
            ignored_radius = ('(std::isnan(maxDistanceSquared) || maxDistanceSquared < 0 ? '
                              'maxDistanceSquared : std::numeric_limits<double>::infinity())')
            execute(helper.replace(margin, margin.replace('maxDistanceSquared)', ignored_radius + ')'), 1),
                    "ignore-radius", "radius move did not deactivate all residents")
            bounds = "if (useReplayBounds) {"
            if helper.count(bounds) != 1:
                raise AssertionError("bounds forwarding mutation boundary changed")
            execute(helper.replace(bounds, "if (useReplayBounds && false) {", 1),
                    "ignore-bounds", "bounds ranking uses geometry instead of distant origin")
        run(compiler + flags + ["-DGLM_ENABLE_EXPERIMENTAL", "-DMGFX_HAS_USD=0", "-isystem", str(glm),
                                "-fsyntax-only", str(MAIN)], env, "main syntax")
        print("showcase source wiring and syntax passed", flush=True)


if __name__ == "__main__":
    main()
