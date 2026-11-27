"""Exercise receipt-verified profile staging with a tiny fake compiler project."""

import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

from test_shader_build_receipt import FAKE_COMPILER


ROOT = Path(__file__).resolve().parents[2]
CMAKE = ROOT / "mGFX/cmake"
TOOL = ROOT / "mGFX/tools/shader_build_receipt.py"
WORK = ROOT / ".work/receipt-stage-r16a3"


class ShaderProfileBuildReceiptTests(unittest.TestCase):
    def setUp(self):
        if not shutil.which("cmake"):
            self.skipTest("cmake is not installed")
        self.generators = [name for name, executable in
                           (("Ninja", "ninja"), ("Unix Makefiles", "make"))
                           if shutil.which(executable)]
        if not self.generators:
            self.skipTest("neither ninja nor make is installed")
        WORK.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(prefix="fixture-", dir=WORK)
        self.addCleanup(self.temp.cleanup)
        self.fixture = Path(self.temp.name)
        self.source = self.fixture / "src"
        (self.source / "shaders").mkdir(parents=True)
        (self.source / "include").mkdir()
        (self.source / "shaders/main.frag").write_text("#version 450\n// INCLUDE_SIMPLE\n")
        (self.source / "shaders/include.glsl").write_text("// fixture include\n")
        (self.source / "bundle.txt").write_text("shaders/main.spv\n")
        (self.source / "sources.txt").write_text("shaders/main.frag\nshaders/include.glsl\n")
        (self.source / "probes.txt").write_text(
            "present shaders/main.frag\npresent shaders/include.glsl\nabsent include/missing.glsl\n")
        self.compiler = self.fixture / "fake-glslc"
        self.compiler.write_text(FAKE_COMPILER)
        self.compiler.chmod(0o755)
        (self.source / "CMakeLists.txt").write_text(r'''cmake_minimum_required(VERSION 3.24)
project(ReceiptStageFixture NONE)
set(MGFX_ENABLE_SHADER_BUILD_RECEIPTS "${RECEIPTS}")
set(Vulkan_GLSLC_EXECUTABLE "${COMPILER}")
include("${HELPER_DIR}/MgfxShader.cmake")
include("${HELPER_DIR}/MgfxShaderProfileStage.cmake")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/shaders")
set(output "${CMAKE_CURRENT_BINARY_DIR}/shaders/main.spv")
mgfx_compile_shader(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/main.frag"
  OUTPUT "${output}" COMMENT "Compile fixture")
mgfx_add_shader_bundle(TARGET selected MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/bundle.txt"
  ARTIFACTS "${output}")
if(REQUIRE_RECEIPTS)
  set(stage_option REQUIRE_BUILD_RECEIPTS)
endif()
mgfx_add_shader_profile_stage(TARGET stage BUNDLE_TARGET selected
  SOURCE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}"
  SOURCE_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/sources.txt"
  PROBE_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/probes.txt"
  DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/stage" ${stage_option})
''')
        self.env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1", TMPDIR=str(self.fixture))
        self.env.pop("FAKE_VERSION", None)
        self.env.pop("FAKE_COMPILE_FAIL", None)

    def run_command(self, *args, ok=True, env=None):
        result = subprocess.run([str(arg) for arg in args], cwd=self.fixture,
                                env=env or self.env, text=True, capture_output=True,
                                timeout=30)
        details = f"{args!r}\n{result.stdout}{result.stderr}"
        if ok:
            self.assertEqual(result.returncode, 0, details)
        else:
            self.assertNotEqual(result.returncode, 0, details)
        return result

    def configure(self, build, generator, receipts=True, require=True, ok=True):
        return self.run_command("cmake", "-S", self.source, "-B", build, "-G", generator,
            f"-DRECEIPTS={'ON' if receipts else 'OFF'}",
            f"-DREQUIRE_RECEIPTS={'ON' if require else 'OFF'}",
            f"-DCOMPILER={self.compiler}", f"-DHELPER_DIR={CMAKE}", ok=ok)

    def build(self, build):
        self.run_command("cmake", "--build", build, "--target", "stage")

    def stage_script(self, build, ok=True, env=None):
        return self.run_command("cmake", f"-DMGFX_SHADER_PROFILE_STAGE_CONFIG={build / 'stage.stage-config.cmake'}",
                                "-P", CMAKE / "MgfxShaderProfileStage.cmake", ok=ok, env=env)

    def verify(self, request, receipt, module, output, ok=True):
        self.run_command(sys.executable, TOOL, "verify", "--request", request,
                         "--receipt", receipt, "--module", module,
                         "--expected-output", output, ok=ok)

    def test_verified_staging_and_tampering(self):
        for index, generator in enumerate(self.generators):
            with self.subTest(generator=generator):
                build = self.fixture / f"build-{index}"
                self.configure(build, generator)
                self.build(build)
                module = build / "shaders/main.spv"
                receipt = Path(str(module) + ".build.json")
                request = Path(str(module) + ".request.json")
                stage = build / "stage"
                staged_module = stage / "shaders/main.spv"
                staged_receipt = Path(str(staged_module) + ".build.json")
                staged_request = Path(str(staged_module) + ".request.json")
                complete = stage / ".mgfx-stage-complete"
                self.assertTrue(complete.is_file())
                self.verify(staged_request, staged_receipt, staged_module, module)
                self.assertEqual(staged_module.read_bytes(), module.read_bytes())
                self.assertEqual(staged_request.read_bytes(), request.read_bytes())
                self.assertEqual(staged_receipt.read_bytes(), receipt.read_bytes())
                for name in ("artifacts.manifest", "binaries.manifest"):
                    self.assertEqual((stage / "manifests" / name).read_text(), "shaders/main.spv\n")
                digest = hashlib.sha256(module.read_bytes()).hexdigest()
                self.assertEqual((stage / "manifests/modules.sha256").read_text(),
                                 f"{digest} shaders/main.spv\n")
                evidence = "".join(
                    f"{hashlib.sha256(path.read_bytes()).hexdigest()} "
                    f"{path.relative_to(stage).as_posix()}\n"
                    for path in (staged_request, staged_receipt))
                self.assertEqual((stage / "manifests/build-receipts.sha256").read_text(), evidence)
                before = (module.stat().st_mtime_ns, receipt.stat().st_mtime_ns,
                          staged_module.stat().st_mtime_ns, staged_receipt.stat().st_mtime_ns,
                          staged_request.stat().st_mtime_ns)
                self.build(build)
                self.assertEqual(before, (module.stat().st_mtime_ns, receipt.stat().st_mtime_ns,
                                          staged_module.stat().st_mtime_ns, staged_receipt.stat().st_mtime_ns,
                                          staged_request.stat().st_mtime_ns))
                receipt.unlink()
                self.build(build)
                self.assertTrue(receipt.is_file())
                self.verify(staged_request, staged_receipt, staged_module, module)

                for path in (module, receipt, request, self.source / "shaders/include.glsl", self.compiler):
                    with self.subTest(changed=str(path)):
                        original = path.read_bytes()
                        path.write_bytes(original + b"\nchanged\n")
                        self.stage_script(build, ok=False)
                        self.assertFalse(complete.exists())
                        path.write_bytes(original)
                        self.stage_script(build)
                        self.assertTrue(complete.is_file())
                env = dict(self.env, FAKE_VERSION="2")
                self.stage_script(build, ok=False, env=env)
                self.assertFalse(complete.exists())
                self.stage_script(build)
                for path in (request, receipt):
                    original = path.read_bytes()
                    path.unlink()
                    self.stage_script(build, ok=False)
                    self.assertFalse(complete.exists())
                    path.write_bytes(original)
                    self.stage_script(build)

                for sidecar in (staged_request, staged_receipt):
                    original = sidecar.read_bytes()
                    sidecar.unlink()
                    outside = self.fixture / "outside"
                    outside.write_bytes(b"unmodified")
                    sidecar.symlink_to(outside)
                    self.stage_script(build, ok=False)
                    self.assertFalse(complete.exists())
                    self.assertEqual(outside.read_bytes(), b"unmodified")
                    sidecar.unlink()
                    sidecar.write_bytes(original)
                    self.stage_script(build)

                # Reconfiguring the same destination with a different mode must fail.
                self.configure(build, generator, require=False, ok=False)

    def test_borrowed_receipt_is_bound_to_original_output(self):
        generator = self.generators[0]
        first, second = self.fixture / "first", self.fixture / "second"
        for build in (first, second):
            self.configure(build, generator)
            self.build(build)
        module = first / "shaders/main.spv"
        other = second / "shaders/main.spv"
        request = Path(str(module) + ".request.json")
        receipt = Path(str(module) + ".build.json")
        saved = {path: path.read_bytes() for path in (module, request, receipt)}
        for suffix in ("", ".request.json", ".build.json"):
            Path(str(module) + suffix).write_bytes(Path(str(other) + suffix).read_bytes())
        self.assertEqual(module.read_bytes(), other.read_bytes())
        self.verify(request, receipt, module, module, ok=False)
        self.stage_script(first, ok=False)
        self.assertFalse((first / "stage/.mgfx-stage-complete").exists())
        for path, contents in saved.items():
            path.write_bytes(contents)
        self.stage_script(first)
        self.assertTrue((first / "stage/.mgfx-stage-complete").is_file())

    def test_receipts_disabled_preserves_default_stage(self):
        build = self.fixture / "disabled"
        # Receipt-required stages reject a bundle without receipt-producing rules.
        self.configure(build, self.generators[0], receipts=False, require=True, ok=False)
        self.configure(build, self.generators[0], receipts=False, require=False)
        self.build(build)
        module = build / "shaders/main.spv"
        stage = build / "stage"
        self.assertEqual((stage / "shaders/main.spv").read_bytes(), module.read_bytes())
        self.assertFalse(Path(str(module) + ".request.json").exists())
        self.assertFalse(Path(str(module) + ".build.json").exists())
        self.assertTrue((stage / ".mgfx-stage-complete").is_file())
        self.configure(build, self.generators[0], receipts=False, require=True, ok=False)


if __name__ == "__main__":
    unittest.main()
