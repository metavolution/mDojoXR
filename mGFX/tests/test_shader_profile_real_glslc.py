"""Exercise receipt-verified shader staging with real glslc, without a renderer."""

import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import unittest


ROOT = Path(__file__).resolve().parents[2]
CMAKE = ROOT / "mGFX/cmake"
TOOL = ROOT / "mGFX/tools/shader_build_receipt.py"
WORK = ROOT / ".work/shader-profile-real-glslc"


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


class RealShaderProfileStaging(unittest.TestCase):
    def exercise_generator(self, generator, generator_tool):
        missing = [name for name in ("cmake", "glslc", generator_tool) if not shutil.which(name)]
        if missing:
            self.skipTest("missing required tool(s): " + ", ".join(missing))
        compiler = Path(shutil.which("glslc")).resolve()
        validator = shutil.which("spirv-val")
        if not validator:
            print(f"{generator}: spirv-val unavailable; SPIR-V validation skipped", flush=True)
        WORK.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="fixture with spaces ", dir=WORK) as temporary:
            root = Path(temporary)
            source = root / "src"
            shaders = source / "shaders"
            shaders.mkdir(parents=True)
            (source / "include").mkdir()
            main = shaders / "main.frag"
            outer = shaders / "outer.glsl"
            nested = shaders / "nested.glsl"
            main.write_text('''#version 450
#extension GL_GOOGLE_include_directive : require
#include "outer.glsl"
#if FIXTURE_DEFINE != 1
#error missing fixture definition
#endif
layout(location=0) out vec4 color;
void main() { color = vec4(SHARED_VALUE); }
''')
            outer.write_text('#include "nested.glsl"\n')
            nested.write_text('#define SHARED_VALUE 0.25\n')
            (source / "bundle.txt").write_text("shaders/main.frag.spv\n")
            sources = "shaders/main.frag\nshaders/outer.glsl\nshaders/nested.glsl\n"
            (source / "sources.txt").write_text(sources)
            (source / "probes.txt").write_text(
                "".join("present " + path + "\n" for path in sources.splitlines())
                + "absent include/missing.glsl\n")
            (source / "CMakeLists.txt").write_text(r'''cmake_minimum_required(VERSION 3.24)
project(RealShaderProfileFixture NONE)
set(MGFX_ENABLE_SHADER_BUILD_RECEIPTS ON)
set(Vulkan_GLSLC_EXECUTABLE "${COMPILER}")
include("${HELPER_DIR}/MgfxShader.cmake")
include("${HELPER_DIR}/MgfxShaderProfileStage.cmake")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/shaders")
set(output "${CMAKE_CURRENT_BINARY_DIR}/shaders/main.frag.spv")
mgfx_compile_shader(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/main.frag"
  OUTPUT "${output}" DEFINITIONS FIXTURE_DEFINE=1
  INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/shaders" COMMENT "Compile fixture")
mgfx_add_shader_bundle(TARGET selected MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/bundle.txt"
  ARTIFACTS "${output}")
mgfx_add_shader_profile_stage(TARGET stage BUNDLE_TARGET selected
  SOURCE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}"
  SOURCE_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/sources.txt"
  PROBE_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/probes.txt"
  DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/stage" REQUIRE_BUILD_RECEIPTS)
''')
            build = root / "build"
            env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1", TMPDIR=str(root))

            def run(*args, ok=True):
                result = subprocess.run([str(arg) for arg in args], cwd=root, env=env,
                                        text=True, capture_output=True, timeout=60)
                detail = f"{args!r}\n{result.stdout}{result.stderr}"
                if ok:
                    self.assertEqual(result.returncode, 0, detail)
                else:
                    self.assertNotEqual(result.returncode, 0, detail)
                return result

            def build_stage(ok=True):
                return run("cmake", "--build", build, "--target", "stage", ok=ok)

            def stage_direct(ok=True):
                return run("cmake", f"-DMGFX_SHADER_PROFILE_STAGE_CONFIG={build / 'stage.stage-config.cmake'}",
                           "-P", CMAKE / "MgfxShaderProfileStage.cmake", ok=ok)

            def verify(request_path, receipt_path, module_path, expected, ok=True):
                return run(sys.executable, TOOL, "verify", "--request", request_path,
                           "--receipt", receipt_path, "--module", module_path,
                           "--expected-output", expected, ok=ok)

            run("cmake", "-S", source, "-B", build, "-G", generator,
                f"-DCOMPILER={compiler}", f"-DHELPER_DIR={CMAKE}")
            build_stage()
            module = build / "shaders/main.frag.spv"
            request = Path(str(module) + ".request.json")
            receipt = Path(str(module) + ".build.json")
            depfile = Path(str(module) + ".d")
            stage = build / "stage"
            staged_module = stage / "shaders/main.frag.spv"
            staged_request = Path(str(staged_module) + ".request.json")
            staged_receipt = Path(str(staged_module) + ".build.json")
            complete = stage / ".mgfx-stage-complete"

            def check_evidence():
                self.assertEqual(module.read_bytes()[:4], b"\x03\x02\x23\x07")
                if validator:
                    run(validator, "--target-env", "vulkan1.3", module)
                spec = json.loads(request.read_text())
                evidence = json.loads(receipt.read_text())
                self.assertEqual(spec["compiler"], str(compiler))
                self.assertEqual(spec["working_directory"], str(build))
                self.assertEqual(spec["source"], str(main))
                self.assertEqual(spec["output"], str(module))
                self.assertEqual(spec["depfile"], str(depfile))
                self.assertIn("-O", spec["arguments"])
                self.assertIn("--target-env=vulkan1.3", spec["arguments"])
                self.assertIn("-DFIXTURE_DEFINE=1", spec["arguments"])
                self.assertIn("-MD", spec["arguments"])
                for flag, value in (("-I", "../src/shaders"), ("-MF", str(depfile)),
                                    ("-o", str(module))):
                    index = spec["arguments"].index(flag)
                    self.assertEqual(spec["arguments"][index + 1], value)
                self.assertIn("-MT", spec["arguments"])
                self.assertEqual(evidence["invocation"]["arguments"], spec["arguments"])
                self.assertEqual(evidence["compiler"]["path"], str(compiler))
                self.assertEqual(evidence["compiler"]["sha256"], sha(compiler))
                self.assertEqual(evidence["compiler"]["version_stdout"],
                                 run(compiler, "--version").stdout)
                self.assertEqual(evidence["request_sha256"], sha(request))
                self.assertEqual(evidence["module"]["sha256"], sha(module))
                self.assertEqual(evidence["depfile"]["sha256"], sha(depfile))
                dependencies = {item["path"]: item["sha256"] for item in evidence["dependencies"]}
                self.assertEqual(dependencies, {str(path.resolve()): sha(path)
                                                for path in (main, outer, nested)})
                verify(request, receipt, module, module)
                verify(staged_request, staged_receipt, staged_module, module)
                for original, copy in ((module, staged_module), (request, staged_request),
                                       (receipt, staged_receipt)):
                    self.assertEqual(original.read_bytes(), copy.read_bytes())
                for path in (main, outer, nested):
                    self.assertEqual(path.read_bytes(), (stage / path.relative_to(source)).read_bytes())
                for name in ("artifacts.manifest", "binaries.manifest"):
                    self.assertEqual((stage / "manifests" / name).read_text(), "shaders/main.frag.spv\n")
                self.assertEqual((stage / "manifests/modules.sha256").read_text(),
                                 f"{sha(module)} shaders/main.frag.spv\n")
                sidecars = (staged_request, staged_receipt)
                self.assertEqual((stage / "manifests/build-receipts.sha256").read_text(),
                    "".join(f"{sha(path)} {path.relative_to(stage).as_posix()}\n" for path in sidecars))
                self.assertTrue(complete.is_file())
                return dependencies

            original_deps = check_evidence()
            original_module_hash = sha(module)
            tracked = (module, request, receipt, depfile, staged_module, staged_request, staged_receipt)
            stamps = [path.stat().st_mtime_ns for path in tracked]
            build_stage()
            self.assertEqual(stamps, [path.stat().st_mtime_ns for path in tracked])

            # Calling the staging script directly avoids rebuilding a deliberately
            # stale input before the verifier sees it.
            for path in (nested, module, receipt):
                with self.subTest(generator=generator, tampered=path.name):
                    data, stat = path.read_bytes(), path.stat()
                    path.write_bytes(data + b"\nchanged\n")
                    result = stage_direct(ok=False)
                    self.assertIn("build receipt verification failed", result.stderr)
                    self.assertFalse(complete.exists())
                    path.write_bytes(data)
                    os.utime(path, ns=(stat.st_atime_ns, stat.st_mtime_ns))
                    stage_direct()
                    self.assertTrue(complete.is_file())
            check_evidence()

            def change_after_build(path, text):
                # Permit coarse-timestamp generators to notice the change.
                delay = (module.stat().st_mtime_ns + 1_100_000_000 - time.time_ns()) / 1e9
                if delay > 0:
                    time.sleep(delay)
                path.write_text(text)

            change_after_build(nested, '#define SHARED_VALUE 0.75\n')
            build_stage()
            rebuilt_deps = check_evidence()
            self.assertNotEqual(original_deps[str(nested.resolve())], rebuilt_deps[str(nested.resolve())])
            self.assertNotEqual(original_module_hash, sha(module))

            old_marker = complete.read_bytes()
            old_stage = [path.read_bytes() for path in (staged_module, staged_request, staged_receipt)]
            old_request = request.read_bytes()
            valid_main = main.read_text()
            change_after_build(main, valid_main + "\nthis is invalid GLSL;\n")
            failed = build_stage(ok=False)
            self.assertIn("error", (failed.stdout + failed.stderr).lower())
            for path in (module, depfile, receipt):
                self.assertFalse(path.exists(), f"failed compilation left {path}")
            self.assertEqual(request.read_bytes(), old_request)
            # The failed prerequisite prevented the stage script from running;
            # its previous snapshot therefore remains complete but is not fresh.
            self.assertEqual(complete.read_bytes(), old_marker)
            self.assertEqual([path.read_bytes() for path in (staged_module, staged_request, staged_receipt)],
                             old_stage)
            main.write_text(valid_main)
            build_stage()
            check_evidence()

    def test_ninja(self):
        self.exercise_generator("Ninja", "ninja")

    def test_unix_makefiles(self):
        self.exercise_generator("Unix Makefiles", "make")


if __name__ == "__main__":
    unittest.main()
