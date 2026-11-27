#!/usr/bin/env python3
"""Check the minimal sample's extracted shader path handoff without Vulkan.

The fixture compiles the actual sample initializer and Context path resolver
into a controlled filesystem-only sink. It does not load SPIR-V, instantiate a
production Context, or exercise a native pipeline.
"""

import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
SAMPLE = ROOT / "mGFX/demo/engine_minimal/main.cpp"
CONTEXT = ROOT / "mGFX/src/vk/Context.cpp"


def extract(text, start, end):
    if text.count(start) != 1 or text.count(end) != 1:
        raise AssertionError(f"production extraction boundary changed: {start!r}, {end!r}")
    begin = text.index(start)
    finish = text.index(end)
    if finish <= begin:
        raise AssertionError("production extraction boundaries are out of order")
    return text[begin:finish]


def invoke(command, cwd, environment, success=True, diagnostic=None):
    result = subprocess.run(command, cwd=cwd, env=environment, text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            timeout=90, check=False)
    if (result.returncode == 0) != success or (diagnostic and diagnostic not in result.stdout):
        raise AssertionError(f"unexpected exit {result.returncode}: {command}\n{result.stdout}")
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    args = parser.parse_args()

    sample = SAMPLE.read_text()
    startup = extract(sample, "    vk::Context ctx(vk::Context::CreateInfo{", "    vk::Swapchain swap(ctx);")
    assignment = re.compile(r"^[ \t]*\.shaderBinaryDirectory\s*=\s*MGFX_DEMO_SHADER_BIN_DIR\s*,[ \t]*\n", re.MULTILINE)
    if len(assignment.findall(startup)) != 1:
        raise AssertionError("sample must assign the binary macro once in the actual context initializer")
    if not re.search(r"\.shaderSourceDir\s*=\s*MGFX_DEMO_SHADER_DIR\s*,", sample):
        raise AssertionError("sample no longer configures its shader source directory separately")
    resolver = extract(CONTEXT.read_text(),
                       "std::filesystem::path Context::resolveShaderPath(",
                       "VkSurfaceKHR Context::createPlatformSurface() const {")

    prefix = r'''#include <filesystem>
#include <iostream>
#include <string>
#include <utility>
namespace vk {
class Context {
public:
    struct CreateInfo { const char* title = nullptr; std::filesystem::path shaderBinaryDirectory{}; };
    explicit Context(CreateInfo info) : m_shaderBinaryDirectory(std::move(info.shaderBinaryDirectory)) {}
    std::filesystem::path resolveShaderPath(const std::filesystem::path& requested) const;
    const std::filesystem::path& shaderBinaryDirectory() const { return m_shaderBinaryDirectory; }
private:
    std::filesystem::path m_shaderBinaryDirectory;
};
'''
    checks = r'''
    const std::filesystem::path binaries = MGFX_DEMO_SHADER_BIN_DIR;
    const std::filesystem::path sources = MGFX_DEMO_SHADER_DIR;
    auto require = [](bool ok, const char* message) {
        if (!ok) { std::cerr << "FAIL: " << message << '\n'; return false; }
        return true;
    };
    if (!require(ctx.shaderBinaryDirectory() == binaries, "binary directory passed to context")) return 1;
    if (!require(binaries != sources, "shader source and binary directories stay distinct")) return 1;
    if (!require(ctx.resolveShaderPath("shaders/mesh.vert.spv") == binaries / "mesh.vert.spv",
                 "logical shader prefix stripped once")) return 1;
    if (!require(ctx.resolveShaderPath("mesh.vert.spv") == binaries / "mesh.vert.spv",
                 "unprefixed shader uses binary directory")) return 1;
    if (!require(ctx.resolveShaderPath("shaders/mobile/sky.spv") == binaries / "mobile/sky.spv",
                 "nested shader path preserved")) return 1;
    const auto absolute = binaries / "absolute.spv";
    if (!require(ctx.resolveShaderPath(absolute) == absolute, "absolute path unchanged")) return 1;
    if (!require(ctx.resolveShaderPath({}).empty(), "empty path unchanged")) return 1;
    std::cout << ctx.resolveShaderPath("shaders/mesh.vert.spv").generic_string() << '\n';
    return 0;
}
'''
    with tempfile.TemporaryDirectory(prefix="minimal-shader-", dir=ROOT / ".work") as temp:
        work = Path(temp)
        source = work / "startup.cpp"
        binary = work / "startup-check"
        binary_dir = work / "shader binaries with spaces"
        source_dir = work / "shader sources with spaces"
        environment = dict(os.environ, TMPDIR=str(work))

        def compile_fixture(initializer):
            source.write_text(prefix + resolver + "}\nint main() {\n" + initializer + checks)
            command = shlex.split(args.compiler) + [
                "-std=c++23", "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined",
                "-fno-sanitize-recover=undefined", "-g0", "-O0",
                f'-DMGFX_DEMO_SHADER_BIN_DIR="{binary_dir}"',
                f'-DMGFX_DEMO_SHADER_DIR="{source_dir}"',
                str(source), "-o", str(binary)]
            invoke(command, ROOT, environment)

        compile_fixture(startup)
        root_result = invoke([str(binary)], ROOT, environment)
        other_result = invoke([str(binary)], ROOT / "mGFX", environment)
        if root_result != other_result:
            raise AssertionError("same startup resolved different shader paths across working directories")
        compile_fixture(assignment.sub("", startup, count=1))
        invoke([str(binary)], ROOT, environment, success=False,
               diagnostic="FAIL: binary directory passed to context")
    print("Extracted sample startup and Context resolver: two working directories passed; "
          "omitted-assignment control failed as expected. No Vulkan or SPIR-V load tested.")


if __name__ == "__main__":
    main()
