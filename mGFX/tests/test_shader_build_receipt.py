"""Exercise shader receipts through the CLI with a project-local fake compiler.

The fixture intentionally reuses one directory and paths. It never invokes a
real shader compiler or configures the project.
"""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
TOOL = ROOT / "mGFX/tools/shader_build_receipt.py"
WORK = ROOT / ".work/shader-build-receipt-r16a3"

FAKE_COMPILER = r'''#!/usr/bin/env python3
import json
import os
import pathlib
import sys

if sys.argv[1:] == ["--version"]:
    print("fake glslc version", os.environ.get("FAKE_VERSION", "1"))
    raise SystemExit(0)

args = sys.argv[1:]
source = pathlib.Path(args[args.index("-o") - 1])
output = pathlib.Path(args[args.index("-o") + 1])
depfile = pathlib.Path(args[args.index("-MF") + 1])
target = args[args.index("-MT") + 1]
text = source.read_text(encoding="utf-8")
if os.environ.get("FAKE_COMPILE_FAIL"):
    print("requested compiler failure", file=sys.stderr)
    raise SystemExit(1)
include = source.parent / ("include.glsl" if "INCLUDE_SIMPLE" in text else
                           "inc space#back\\slash$dollar.glsl")

def escape(path):
    return str(path).replace("\\", "\\\\").replace(" ", "\\ ").replace("#", "\\#").replace("$", "$$")

output.write_bytes(b"fake SPIR-V module\x00" + text.encode("utf-8") +
                   b"\x00" + json.dumps(args).encode("utf-8"))
if "MALFORMED_DEPFILE" in text:
    depfile.write_text("this has no rule separator\n", encoding="utf-8")
elif "WRONG_TARGET" in text:
    depfile.write_text("wrong-target: " + escape(source) + "\n", encoding="utf-8")
elif "OMIT_SOURCE" in text:
    depfile.write_text(target + ": " + escape(include) + "\n", encoding="utf-8")
else:
    depfile.write_text(target + ": " + escape(source) + " \\\n  " + escape(include) + "\n", encoding="utf-8")
if "MUTATE_SOURCE" in text:
    source.write_text(text + "// changed during compile\n", encoding="utf-8")
if "MUTATE_COMPILER" in text:
    compiler = pathlib.Path(__file__)
    compiler.write_text(compiler.read_text(encoding="utf-8") + "\n# changed during compile\n", encoding="utf-8")
'''


class ShaderBuildReceiptTests(unittest.TestCase):
    def setUp(self):
        WORK.mkdir(parents=True, exist_ok=True)
        self.compiler = WORK / "fake-glslc"
        self.source = WORK / "main.frag"
        self.include = WORK / "inc space#back\\slash$dollar.glsl"
        self.module = WORK / "main.spv"
        self.depfile = WORK / "main.spv.d"
        self.receipt = WORK / "main.spv.build.json"
        self.request = WORK / "request.json"
        self.compiler.write_text(FAKE_COMPILER, encoding="utf-8")
        self.compiler.chmod(0o755)
        self.source.write_text("#version 450\n// fixture\n", encoding="utf-8")
        self.include.write_text("// included fixture\n", encoding="utf-8")
        for path in (self.module, self.depfile, self.receipt):
            path.unlink(missing_ok=True)
        self.spec = {
            "version": 1,
            "compiler": str(self.compiler),
            "working_directory": str(WORK),
            "source": str(self.source),
            "output": str(self.module),
            "depfile": str(self.depfile),
            "arguments": ["-O", "--target-env=vulkan1.3", "-MD", "-MF",
                          str(self.depfile), "-MT", str(self.module), str(self.source),
                          "-o", str(self.module)],
        }
        self.write_request()

    def write_request(self):
        self.request.write_text(json.dumps(self.spec), encoding="utf-8")

    def cli(self, command, *args, ok=True, extra_env=None):
        env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1", TMPDIR=str(WORK))
        env.pop("FAKE_COMPILE_FAIL", None)
        env.pop("FAKE_VERSION", None)
        if extra_env:
            env.update(extra_env)
        result = subprocess.run([sys.executable, str(TOOL), command, "--request",
                                 str(self.request), *map(str, args)],
                                cwd=ROOT, env=env, capture_output=True, text=True,
                                timeout=15)
        details = result.stdout + result.stderr
        if ok:
            self.assertEqual(result.returncode, 0, details)
        else:
            self.assertNotEqual(result.returncode, 0, details)
        return result

    def compile(self):
        self.cli("compile")
        self.assertTrue(self.receipt.is_file())

    def test_round_trip_and_escaped_dependencies(self):
        self.compile()
        self.cli("verify")
        self.cli("verify", "--receipt", self.receipt, "--module", self.module)
        self.cli("verify", "--module", self.source, ok=False)
        self.cli("verify", ok=False, extra_env={"FAKE_VERSION": "2"})
        receipt = json.loads(self.receipt.read_text(encoding="utf-8"))
        self.assertEqual({entry["path"] for entry in receipt["dependencies"]},
                         {str(self.source), str(self.include)})
        self.assertEqual(receipt["invocation"]["arguments"], self.spec["arguments"])
        self.assertEqual(receipt["invocation"]["working_directory"], str(WORK))
        self.assertIn("fake glslc version 1", receipt["compiler"]["version_stdout"])

    def test_selected_output_binding(self):
        self.compile()
        self.cli("verify", "--expected-output", self.module)
        result = self.cli("verify", "--module", self.module,
                          "--expected-output", self.source, ok=False)
        self.assertIn("does not match selected build output", result.stderr)
        self.cli("verify", "--expected-output", "main.spv", ok=False)
        alias = WORK / "selected-alias.spv"
        alias.unlink(missing_ok=True)
        alias.symlink_to(self.module)
        self.addCleanup(alias.unlink, missing_ok=True)
        self.cli("verify", "--module", self.module, "--expected-output", alias, ok=False)

    def test_detects_changed_content_and_request(self):
        self.compile()
        for path in (self.source, self.include, self.module, self.depfile, self.compiler):
            with self.subTest(changed=str(path)):
                original = path.read_bytes()
                path.write_bytes(original + b"\nchanged\n")
                self.cli("verify", ok=False)
                path.write_bytes(original)
                self.cli("verify")
        self.spec["arguments"][0] = "-O0"
        self.write_request()
        self.cli("verify", ok=False)
        self.spec["arguments"][0] = "-O"
        self.write_request()
        self.cli("verify")

    def test_receipt_tampering_and_missing_receipt(self):
        self.compile()
        original = self.receipt.read_text(encoding="utf-8")
        receipt = json.loads(original)
        for field in ("request_sha256", "invocation", "compiler", "module", "depfile", "dependencies"):
            with self.subTest(field=field):
                altered = dict(receipt)
                del altered[field]
                self.receipt.write_text(json.dumps(altered), encoding="utf-8")
                self.cli("verify", ok=False)
        for section, field in (("compiler", "sha256"), ("compiler", "version_stdout"),
                               ("module", "sha256"), ("depfile", "sha256")):
            with self.subTest(section=section, field=field):
                altered = json.loads(original)
                altered[section][field] = "tampered"
                self.receipt.write_text(json.dumps(altered), encoding="utf-8")
                self.cli("verify", ok=False)
        self.receipt.write_text("{invalid json", encoding="utf-8")
        self.cli("verify", ok=False)
        self.receipt.unlink()
        self.cli("verify", ok=False)
        self.receipt.write_text(original, encoding="utf-8")
        self.cli("verify")

    def test_compile_failure_cannot_leave_valid_stale_receipt(self):
        self.compile()
        self.cli("compile", ok=False, extra_env={"FAKE_COMPILE_FAIL": "1"})
        self.assertFalse(self.receipt.exists(), "failed compile left a stale receipt")
        self.assertFalse(self.module.exists(), "failed compile left a stale module")
        self.cli("verify", ok=False)

    def test_rejects_bad_depfiles_and_inputs_changed_during_compile(self):
        for marker in ("MALFORMED_DEPFILE", "WRONG_TARGET", "OMIT_SOURCE",
                       "MUTATE_SOURCE", "MUTATE_COMPILER"):
            with self.subTest(marker=marker):
                self.compiler.write_text(FAKE_COMPILER, encoding="utf-8")
                self.include.write_text("// included fixture\n", encoding="utf-8")
                self.source.write_text(marker + "\n", encoding="utf-8")
                self.cli("compile", ok=False)
                self.assertFalse(self.module.exists(), "failed compile left a module")
                self.cli("verify", ok=False)

    def test_cmake_receipt_outputs_and_bundle(self):
        if not shutil.which("cmake"):
            self.skipTest("cmake is not installed")
        generators = [("Ninja", "ninja"), ("Unix Makefiles", "make")]
        generators = [(name, executable) for name, executable in generators
                      if shutil.which(executable)]
        if not generators:
            self.skipTest("neither ninja nor make is installed")

        env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1", TMPDIR=str(WORK))
        env.pop("FAKE_COMPILE_FAIL", None)
        env.pop("FAKE_VERSION", None)

        def run(*args):
            result = subprocess.run(args, cwd=WORK, env=env, text=True,
                                    capture_output=True, timeout=30)
            self.assertEqual(result.returncode, 0,
                             f"{args!r}\n{result.stdout}{result.stderr}")
            return result

        with tempfile.TemporaryDirectory(prefix="cmake @NAME@ with spaces ", dir=WORK) as temp:
            fixture = Path(temp)
            source = fixture / "src"
            source.mkdir()
            (source / "main.frag").write_text("#version 450\n// INCLUDE_SIMPLE\n", encoding="utf-8")
            (source / "include.glsl").write_text("// include\n", encoding="utf-8")
            (source / "bundle.txt").write_text("shaders/main.spv\n", encoding="utf-8")
            (source / "CMakeLists.txt").write_text(r'''cmake_minimum_required(VERSION 3.24)
project(ShaderReceiptFixture NONE)
set(MGFX_ENABLE_SHADER_BUILD_RECEIPTS "${RECEIPTS}")
set(Vulkan_GLSLC_EXECUTABLE "${COMPILER}")
include("${HELPER}")
include("${BUNDLE}")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/shaders")
set(output "${CMAKE_CURRENT_BINARY_DIR}/shaders/main.spv")
mgfx_compile_shader(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/main.frag" OUTPUT "${output}"
  COMMENT "Compile shader fixture" OUT_RECEIPT receipt
  DEFINITIONS [=[QUOTED="A B"]=] [=[BACKSLASH=path\part]=])
add_custom_target(shader_fixture DEPENDS "${output}" ${receipt})
mgfx_add_shader_bundle(TARGET shader_bundle MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/bundle.txt"
  ARTIFACTS "${output}")
''', encoding="utf-8")

            for index, (generator, _) in enumerate(generators):
                with self.subTest(generator=generator):
                    build = fixture / ("build" + str(index))
                    run("cmake", "-S", str(source), "-B", str(build), "-G", generator,
                        "-DRECEIPTS=ON", "-DCOMPILER=" + str(self.compiler),
                        "-DHELPER=" + str(ROOT / "mGFX/cmake/MgfxShader.cmake"),
                        "-DBUNDLE=" + str(ROOT / "mGFX/cmake/MgfxShaderBundle.cmake"))
                    module = build / "shaders/main.spv"
                    receipt = Path(str(module) + ".build.json")
                    request = Path(str(module) + ".request.json")

                    def build_target(target):
                        run("cmake", "--build", str(build), "--target", target)

                    def verify():
                        run(sys.executable, str(TOOL), "verify", "--request", str(request))

                    build_target("shader_fixture")
                    verify()
                    spec = json.loads(request.read_text(encoding="utf-8"))
                    self.assertIn('-DQUOTED="A B"', spec["arguments"])
                    self.assertIn(r"-DBACKSLASH=path\part", spec["arguments"])
                    actual_args = json.loads(module.read_bytes().split(b"\x00")[-1])
                    self.assertEqual(actual_args, spec["arguments"])
                    self.assertIn("@NAME@", spec["working_directory"])
                    self.assertEqual((build / "shader_bundle.manifest").read_text(),
                                     "shaders/main.spv\n")
                    previous = (module.stat().st_mtime_ns, receipt.stat().st_mtime_ns)
                    build_target("shader_fixture")
                    build_target("shader_bundle")
                    self.assertEqual(previous, (module.stat().st_mtime_ns,
                                                receipt.stat().st_mtime_ns))
                    before = receipt.read_bytes()
                    before_deps = {entry["path"]: entry["sha256"] for entry in
                                   json.loads(before)["dependencies"]}
                    include = source / "include.glsl"
                    include.write_text(f"// changed include for {generator}\n", encoding="utf-8")
                    build_target("shader_fixture")
                    verify()
                    after = receipt.read_bytes()
                    after_deps = {entry["path"]: entry["sha256"] for entry in
                                  json.loads(after)["dependencies"]}
                    self.assertNotEqual(before, after)
                    self.assertNotEqual(before_deps[str(include)], after_deps[str(include)])
                    for target, missing in (("shader_fixture", receipt),
                                            ("shader_bundle", module),
                                            ("shader_bundle", receipt),
                                            ("shader_fixture", module)):
                        with self.subTest(target=target, missing=missing.name):
                            missing.unlink()
                            build_target(target)
                            self.assertTrue(module.is_file())
                            self.assertTrue(receipt.is_file())
                            verify()

            build = fixture / "disabled"
            run("cmake", "-S", str(source), "-B", str(build), "-G", generators[0][0],
                "-DRECEIPTS=OFF", "-DCOMPILER=" + str(self.compiler),
                "-DHELPER=" + str(ROOT / "mGFX/cmake/MgfxShader.cmake"),
                "-DBUNDLE=" + str(ROOT / "mGFX/cmake/MgfxShaderBundle.cmake"))
            run("cmake", "--build", str(build), "--target", "shader_fixture")
            module = build / "shaders/main.spv"
            self.assertTrue(module.is_file())
            self.assertFalse(Path(str(module) + ".build.json").exists())
            self.assertFalse(Path(str(module) + ".request.json").exists())


if __name__ == "__main__":
    unittest.main()
