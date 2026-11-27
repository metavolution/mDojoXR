"""Exercise actual Forest bridge LOD methods with controlled CPU packing."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
FOREST = ROOT / "3dEpiSculpTMorph/forest_opus"
SOURCE = FOREST / "ForestOpusRenderBridge.cpp"
FIXTURE = ROOT / "mGFX/tests/test_forest_bridge_lod_uncertainty.cpp"


def block(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise AssertionError("unclosed production method: " + signature)


def run(command, label, expected=None):
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=180)
    output = result.stdout + result.stderr
    if expected is not None:
        if result.returncode == 0 or expected not in output:
            raise AssertionError(f"{label} did not detect intended defect:\n{output}")
        print(f"{label}: expected failure observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", choices=["empty-view", "invalid-eye", "oversized-span", "invalid-family"],
                        action="append", default=[])
    args = parser.parse_args()
    paths = [Path(p) for p in os.environ.get("MGFX_TEST_GLM_INCLUDE", "").split(";") if p]
    if not paths:
        paths = [ROOT / "build/mgfx-core-system/_deps/glm-src"]
    if not any((p / "glm/glm.hpp").is_file() for p in paths):
        raise SystemExit("GLM headers unavailable; set MGFX_TEST_GLM_INCLUDE")
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
             "-Wno-class-memaccess", "-fsanitize=undefined", "-fno-sanitize=vptr",
             "-fno-sanitize-recover=undefined", "-ffunction-sections", "-fdata-sections",
             "-pthread", "-I" + str(FOREST), "-I" + str(ROOT / "mGFX/include")]
    for path in paths:
        flags += ["-isystem", str(path)]
    compiler = shlex.split(args.compiler)
    output = ROOT / "build-slice-checks/forest-bridge-lod-uncertainty"
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="forest-lod-", dir=output) as temp:
        work = Path(temp)
        os.environ["TMPDIR"] = str(work)
        flags += ["-I" + str(work)]
        source = SOURCE.read_text()
        helpers = ("bool sameFiniteFloat(", "bool sameFiniteLodConfig(",
                   "float horizontalLength(", "std::optional<bool> uniformNearState(")
        (work / "forest_lod_helpers.inc").write_text("\n\n".join(block(source, x) for x in helpers))
        signatures = (
            "ForestOpusRenderBridge::LodGroupSelection ForestOpusRenderBridge::resolveLodGroupSelection(",
            "ForestOpusRenderBridge::RecordSelection ForestOpusRenderBridge::selectRecord(",
            "ForestOpusRenderBridge::StaticSelection ForestOpusRenderBridge::selectStaticRecord(",
            "ForestOpusRenderBridge::DynamicBloomSelection ForestOpusRenderBridge::selectDynamicBloomRecord(",
            "void ForestOpusRenderBridge::markStaticSlotsDirty(",
            "bool ForestOpusRenderBridge::updateView(V3 eye, bool force)",
            "bool ForestOpusRenderBridge::updateViews(const mgfx::FrameViews& views, bool force)",
            "bool ForestOpusRenderBridge::updateViews(std::span<const V3> eyes, bool force)",
        )
        policy = work / "policy.o"
        run(compiler + flags + ["-c", str(FOREST / "ForestOpusLod.cpp"), "-o", str(policy)],
            "compile production forest policy")

        def execute(name, text, argument=None, expected=None):
            (work / "forest_lod_methods.inc").write_text("\n\n".join(block(text, x) for x in signatures))
            obj, binary = work / (name + ".o"), work / name
            run(compiler + flags + ["-c", str(FIXTURE), "-o", str(obj)], "compile " + name)
            run(compiler + flags + [str(obj), str(policy), "-Wl,--gc-sections", "-o", str(binary)],
                "link " + name)
            run([str(binary)] + ([argument] if argument else []), name, expected)

        execute("production", source)
        if "empty-view" in args.control:
            start = source.index(signatures[-2])
            end = source.index(signatures[-1], start)
            branch = source[start:end]
            anchor = "    std::array<V3, kMaxLodEyes> eyes{};"
            if branch.count(anchor) != 1:
                raise AssertionError("empty view control boundary changed")
            branch = branch.replace(anchor, "    if (count == 0U) return false;\n" + anchor, 1)
            execute("empty-view", source[:start] + branch + source[end:], "empty",
                    "empty frame did not restore fine detail")
        if "invalid-eye" in args.control:
            start = source.index(signatures[-1])
            branch = source[start:]
            anchor = "            uncertainEyes = true;"
            if branch.count(anchor) != 1:
                raise AssertionError("invalid eye control boundary changed")
            branch = branch.replace(anchor, "            uncertainEyes = false;", 1)
            execute("invalid-eye", source[:start] + branch, "invalid",
                    "invalid eye did not restore fine detail")
        if "oversized-span" in args.control:
            start = source.index(signatures[-1])
            branch = source[start:]
            anchor = ("    const std::span<const V3> activeEyes = eyes.size() > kMaxLodEyes\n"
                      "        ? std::span<const V3>{} : eyes;")
            if branch.count(anchor) != 1:
                raise AssertionError("oversized span control boundary changed")
            branch = branch.replace(anchor, "    const std::span<const V3> activeEyes = "
                                    "eyes.first(std::min<std::size_t>(eyes.size(), kMaxLodEyes));", 1)
            execute("oversized-span", source[:start] + branch, "oversized-span",
                    "oversized span did not restore fine detail")
        if "invalid-family" in args.control:
            original = block(source, signatures[-2])
            clamped = """bool ForestOpusRenderBridge::updateViews(const mgfx::FrameViews& views, bool force) {
    const std::size_t count = std::min<std::size_t>(
        views.count, std::min<std::size_t>(views.views.size(), kMaxLodEyes));
    std::array<V3, kMaxLodEyes> eyes{};
    for (std::size_t i = 0; i < count; ++i) {
        eyes[i] = V3{views.views[i].eye.x, views.views[i].eye.y, views.views[i].eye.z};
    }
    return updateViews(std::span<const V3>(eyes.data(), count), force);
}"""
            if source.count(original) != 1:
                raise AssertionError("invalid family control boundary changed")
            execute("invalid-family", source.replace(original, clamped, 1), "invalid-family",
                    "invalid family did not restore fine detail")


if __name__ == "__main__":
    main()
