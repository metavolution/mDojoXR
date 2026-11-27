"""Qualify the real post descriptor borrowing boundary without a Vulkan device.

The runner compiles the production header and the extracted updater body into a
host fixture. Controlled mutants must compile and fail at a named runtime check;
the accessor mutant must fail the explicit type assertion, not arbitrary parsing.
"""
from pathlib import Path
import os
import resource
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
TESTS = ROOT / "mGFX/tests"
SOURCE = ROOT / "mGFX/src/PostProcessPass.cpp"
HEADER = ROOT / "mGFX/src/PostProcessPass.h"


def function(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 1
    for end in range(opening + 1, len(source)):
        depth += (source[end] == "{") - (source[end] == "}")
        if depth == 0:
            return source[start:end + 1]
    raise AssertionError("unclosed production updater")


def replace_once(source, before, after):
    if source.count(before) != 1:
        raise AssertionError(f"mutation anchor changed: {before!r}")
    return source.replace(before, after, 1)


def run(command, directory):
    def disable_core_dumps():
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))

    return subprocess.run(command, cwd=ROOT, env={**os.environ, "TMPDIR": str(directory)},
                          text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60,
                          preexec_fn=disable_core_dumps)


def main():
    updater = function(SOURCE.read_text(), "void PostProcessPass::updateDepthAndNormalsDescriptor(")
    fixture = (TESTS / "test_post_descriptor_borrowing.cpp").read_text()
    # Each case alters one guard or index only; diagnostic stages distinguish an
    # intended detection from startup/link failures or unrelated test assertions.
    mutants = {
        "set storage": (replace_once(updater, "idx >= m_postSets.size() || ", ""),
                        "POST_TEST_STAGE: short set"),
        "cache storage": (replace_once(updater, "idx >= m_boundHandles.size() ||\n        ", ""),
                          "POST_TEST_STAGE: short cache"),
        "null destination": (replace_once(updater, " ||\n        m_postSets[idx] == VK_NULL_HANDLE", ""),
                             "POST_TEST_FAILURE: invalid key or null destination wrote descriptors"),
        "null-input cache predicate": (replace_once(updater, "        depthSampler != VK_NULL_HANDLE &&\n", ""),
                                       "POST_TEST_FAILURE: null-input repeat/payload/cache"),
        "slot index": (replace_once(updater, "PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight)",
                                    "PresentationResourceKey{m_postSets.size() >= 4 && m_boundHandles.size() >= 4 ? 0u : frameIndex, viewSlot}.index(m_framesInFlight)"),
                       "POST_TEST_FAILURE: independent frame/view writes missing"),
    }
    with tempfile.TemporaryDirectory(prefix="post-borrow-", dir=TESTS) as temp:
        directory = Path(temp)
        base = shlex.split(os.environ.get("CXX", "c++")) + ["-std=c++23", "-D_GLIBCXX_ASSERTIONS", "-I", str(directory),
                "-I", str(TESTS / "buffer_fixture"), "-I", str(ROOT / "mGFX/src"),
                "-I", str(ROOT / "mGFX/include"), "-I", str(ROOT / "mGFX/build/_deps/glm-src")]
        cpp, exe = directory / "fixture.cpp", directory / "fixture"

        def compile_fixture(body):
            cpp.write_text(replace_once(fixture, "// ACTUAL_UPDATER", body))
            result = run(base + [str(cpp), "-o", str(exe)], directory)
            if result.returncode:
                raise AssertionError(f"fixture compilation failed:\n{result.stderr}")

        compile_fixture(updater)
        result = run([str(exe)], directory)
        if result.returncode:
            raise AssertionError(f"baseline failed ({result.returncode}):\n{result.stderr}")
        print(result.stdout.strip(), flush=True)
        for label, (mutant, diagnostic) in mutants.items():
            compile_fixture(mutant)
            result = run([str(exe)], directory)
            if result.returncode == 0 or diagnostic not in result.stderr:
                raise AssertionError(f"{label} control did not fail at expected check:\n{result.stderr}")
            if label.endswith("storage") and "__n < this->size()" not in result.stderr:
                raise AssertionError(f"{label} control lacked checked-vector diagnostic:\n{result.stderr}")
            print(f"detected {label} control", flush=True)

        altered_header = replace_once(HEADER.read_text(),
            "const std::vector<VkDescriptorSet>& descriptorSets() const noexcept",
            "std::vector<VkDescriptorSet>& descriptorSets() noexcept")
        (directory / "PostProcessPass.h").write_text(altered_header)
        cpp.write_text(replace_once(fixture, "// ACTUAL_UPDATER", updater))
        result = run(base + [str(cpp), "-o", str(exe)], directory)
        if result.returncode == 0 or "static assertion failed: POST_BORROW_TYPE_CONTRACT" not in result.stderr:
            raise AssertionError(f"mutable-accessor control missed explicit type assertion:\n{result.stderr}")
        print("detected mutable accessor type control", flush=True)


if __name__ == "__main__":
    main()
