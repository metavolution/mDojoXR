"""Exercise the actual Engine extent observer with the real target lifecycle."""
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "build-slice-checks/scene-render-extent-observation"
ENGINE = ROOT / "mGFX/include/mgfx/Engine.h"
SIGNATURE = "[[nodiscard]] VkExtent2D sceneRenderExtent(std::uint32_t viewSlot = 0) const noexcept"


def extract_method(source):
    if source.count(SIGNATURE) != 1:
        raise ValueError("sceneRenderExtent signature is not unique")
    start = source.index(SIGNATURE)
    opening = source.index("{", start + len(SIGNATURE))
    depth = 0
    for pos in range(opening, len(source)):
        if source[pos] == "{":
            depth += 1
        elif source[pos] == "}":
            depth -= 1
            if depth == 0:
                return source[start:pos + 1]
    raise ValueError("sceneRenderExtent body is not closed")


FIXTURE = r'''
#include "mgfx/SceneTargetLifecycle.h"
#include <cstdint>
#include <iostream>
#include <limits>

namespace mgfx {
struct Observer {
    mgfx::SceneTargetLifecycle m_sceneTargets{};
    VkExtent2D m_sceneExtent{900, 901};
    // METHOD
};
}

bool equal(VkExtent2D a, VkExtent2D b) {
    return a.width == b.width && a.height == b.height;
}

int main() {
    bool ok = true;
    auto check = [&](bool condition, const char* message) {
        if (!condition) { std::cerr << message << '\n'; ok = false; }
    };
    mgfx::Observer observer;
    check(equal(observer.sceneRenderExtent(), {900, 901}), "uninitialized fallback changed");
    mgfx::SceneTargetShape mono{};
    mono.viewCount = 1;
    mono.viewExtents[0] = {640, 480};
    observer.m_sceneTargets.initialize(1.0f, mono, 1, {});
    auto checkShape = [&](const mgfx::SceneTargetShape& expected) {
        const auto& shape = observer.m_sceneTargets.shape();
        check(shape == expected, "observation changed the lifecycle shape");
        for (std::uint32_t i = 0; i < 2; ++i) {
            check(equal(shape.storageExtent(i), expected.storageExtent(i)),
                  "observation changed lifecycle storage extent");
        }
        check(equal(shape.storageExtent(2), {}), "out-of-range shape storage changed");
    };
    auto checkOutOfCapacity = [&]() {
        for (auto slot : {2u, 3u, std::numeric_limits<std::uint32_t>::max()}) {
            check(equal(observer.sceneRenderExtent(slot), {1, 1}),
                  "out-of-capacity scene extent was not 1x1");
        }
    };
    check(equal(observer.sceneRenderExtent(0), {640, 480}), "mono active extent incorrect");
    check(equal(observer.sceneRenderExtent(1), {1, 1}), "mono dormant extent was not 1x1");
    checkOutOfCapacity();
    checkShape(mono);

    mgfx::SceneTargetShape stereo{};
    stereo.viewCount = 2;
    stereo.viewExtents[0] = {800, 600};
    stereo.viewExtents[1] = {1024, 768};
    observer.m_sceneTargets.initialize(1.0f, stereo, 2, {});
    check(equal(observer.sceneRenderExtent(0), {800, 600}), "stereo first extent incorrect");
    check(equal(observer.sceneRenderExtent(1), {1024, 768}), "stereo second extent incorrect");
    checkOutOfCapacity();
    checkShape(stereo);

    stereo.viewExtents[0] = {320, 240};
    stereo.viewExtents[1] = {512, 384};
    observer.m_sceneTargets.publish(stereo, 3);
    check(equal(observer.sceneRenderExtent(0), {320, 240}), "published first extent incorrect");
    check(equal(observer.sceneRenderExtent(1), {512, 384}), "published second extent incorrect");
    checkOutOfCapacity();
    checkShape(stereo);
    if (ok) std::cout << "scene render extent observation passed\n";
    return ok ? 0 : 1;
}
'''


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run():
    OUT.mkdir(parents=True, exist_ok=True)
    results_file = OUT / "results.json"
    history = json.loads(results_file.read_text())[-1:] if results_file.exists() else []
    result = {"sources_sha256": {}, "commands": [], "status": "failed"}
    history.append(result)
    try:
        sources = [ENGINE, ROOT / "mGFX/include/mgfx/SceneTargetLifecycle.h",
                   ROOT / "mGFX/include/mgfx/SceneTargetShape.h", Path(__file__).resolve()]
        result["sources_sha256"] = {str(path.relative_to(ROOT)): digest(path) for path in sources}
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        generated = OUT / "scene_render_extent_fixture.cpp"
        generated.write_text(FIXTURE.replace("// METHOD", extract_method(ENGINE.read_text())))
        result["sources_sha256"]["generated fixture"] = digest(generated)
        binary = OUT / "scene_render_extent_fixture"
        env = dict(os.environ, TMPDIR=str(OUT))
        commands = [
            (compiler + ["-std=c++23", "-O0", "-DNDEBUG", "-Wall", "-Wextra", "-Werror",
              "-pedantic", "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
              f"-I{ROOT / 'mGFX/include'}", str(generated), "-o", str(binary)], 45),
            ([str(binary)], 10),
        ]
        for command, timeout in commands:
            entry = {"argv": command, "timeout_seconds": timeout}
            result["commands"].append(entry)
            try:
                process = subprocess.run(command, cwd=ROOT, env=env, capture_output=True,
                                         text=True, timeout=timeout)
            except subprocess.TimeoutExpired as exc:
                entry["error"] = str(exc)
                raise RuntimeError(f"command timed out after {timeout} seconds") from exc
            entry.update(returncode=process.returncode, stdout=process.stdout, stderr=process.stderr)
            if process.stdout:
                print(process.stdout, end="")
            if process.stderr:
                print(process.stderr, end="", file=sys.stderr)
            if process.returncode:
                raise RuntimeError(f"command exited {process.returncode}: {command[0]}")
        result["status"] = "passed"
    except (OSError, RuntimeError, ValueError) as exc:
        result["error"] = str(exc)
        print(str(exc), file=sys.stderr)
    finally:
        results_file.write_text(json.dumps(history, indent=2) + "\n")
    return 0 if result["status"] == "passed" else 1


if __name__ == "__main__":
    sys.exit(run())
