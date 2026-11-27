#!/usr/bin/env python3
"""Compile and run the real transport with device-free native doubles.

Pass --mutation-controls to check that two targeted regressions are detected.
"""
import argparse
import os
from pathlib import Path
import resource
import shlex
import signal
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "epiC/src/presentation/vulkan_feedback_external_transport.cpp"


def disable_core_dumps():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mutation-controls", action="store_true")
    args = parser.parse_args()
    # Place build products inside the project and remove them on every exit.
    with tempfile.TemporaryDirectory(prefix=".transport-fd-test-", dir=ROOT) as tmp:
        tmp = Path(tmp)
        stub = tmp / "mgfx/vk/Context.h"
        stub.parent.mkdir(parents=True)
        stub.write_text('''#pragma once
#include <vulkan/vulkan.h>
namespace mgfx::vk {
struct Device {
  VkPhysicalDevice physical() const { return reinterpret_cast<VkPhysicalDevice>(1); }
  bool supportsExternalMemoryFd() const { return true; }
  bool supportsExternalSemaphoreFd() const { return true; }
  bool supportsExternalImageFd(VkFormat, VkImageType, VkImageTiling, VkImageUsageFlags) const { return true; }
};
struct Context { Device dev; Device& device() { return dev; } };
}
''')

        def compile_source(source, name):
            exe = tmp / name
            cmd = shlex.split(os.environ.get("CXX", "c++")) + [
                "-std=c++23", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                "-Wno-missing-field-initializers", "-Wno-unknown-pragmas",
                "-Wno-unused-parameter", "-fsanitize=undefined",
                "-fno-sanitize-recover=all", "-ffunction-sections", "-fdata-sections",
                "-I", str(tmp), "-I", str(ROOT / "epiC/src"),
                "-I", str(ROOT / "mGFX/include"),
                str(ROOT / "mGFX/tests/test_epi_transport_fd_export.cpp"), str(source),
                "-Wl,--gc-sections", "-Wl,--wrap=close", "-o", str(exe)]
            subprocess.run(cmd, cwd=ROOT, check=True, timeout=60)
            return exe

        exe = compile_source(SOURCE, "test")
        subprocess.run([str(exe)], cwd=ROOT, check=True, timeout=10,
                       preexec_fn=disable_core_dumps)
        print("real transport FD export checks passed", flush=True)

        if args.mutation_controls:
            original = SOURCE.read_text()
            controls = [
                ("leak", "if (readyFd.openClReady() < 0) return std::nullopt;",
                 "if (readyFd.openClReady() < 0) { (void)result.texture.fds.releaseMemory(); return std::nullopt; }",
                 "fcntl(fd, F_GETFD) == -1"),
                ("size", "result.texture.allocation_size = slot->image->allocationSize();",
                 "result.texture.allocation_size = static_cast<std::uint32_t>(slot->image->allocationSize());",
                 "result->texture.allocation_size == allocation_size"),
            ]
            for name, old, new, expected in controls:
                if original.count(old) != 1:
                    raise RuntimeError(f"{name} mutation anchor changed")
                mutant = tmp / f"{name}.cpp"
                mutant.write_text(original.replace(old, new, 1))
                exe = compile_source(mutant, name)
                result = subprocess.run([str(exe)], cwd=ROOT, timeout=10,
                                        preexec_fn=disable_core_dumps,
                                        capture_output=True, text=True)
                if result.returncode != -signal.SIGABRT or expected not in result.stderr:
                    raise RuntimeError(f"{name} mutation did not hit expected assertion:\n{result.stderr}")
                print(f"{name} mutation hit expected assertion", flush=True)


if __name__ == "__main__":
    main()
