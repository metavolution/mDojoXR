"""Exercise the real shader helper's compiler-discovered dependencies.

The fixture deliberately places source and binary directories under a shared
ancestor containing spaces. glslc does not escape spaces in individual input
filenames, so those names remain ordinary production-style paths.
"""

import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import unittest


ROOT = Path(__file__).resolve().parents[2]
HELPER = ROOT / "mGFX/cmake/MgfxShader.cmake"
OUTPUT = ROOT / "build-slice-checks/shader-deps41"


class ShaderDependencies(unittest.TestCase):
    def test_real_helper_incremental_dependencies(self):
        compiler = shutil.which("glslc")
        self.assertIsNotNone(compiler, "glslc is required")
        OUTPUT.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="fixture with spaces ", dir=OUTPUT) as folder:
            root = Path(folder)
            src, build = root / "src", root / "build"
            src.mkdir()
            build.mkdir()
            log = root / "compiler.jsonl"
            wrapper = root / "compiler"
            wrapper.write_text(
                "#!/usr/bin/env python3\n"
                "import json, os, subprocess, sys\n"
                "with open(os.environ['SHADER_TEST_LOG'], 'a', encoding='utf-8') as log:\n"
                "    log.write(json.dumps(sys.argv[1:]) + '\\n')\n"
                "result = subprocess.run([os.environ['SHADER_TEST_GLSLC'], *sys.argv[1:]])\n"
                "sys.exit(result.returncode)\n"
            )
            wrapper.chmod(0o755)
            (src / "CMakeLists.txt").write_text('''\
cmake_minimum_required(VERSION 3.24)
project(ShaderDependencies NONE)
include("${MGFX_HELPER}")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/out")
set(Vulkan_GLSLC_EXECUTABLE "${SHADER_COMPILER}")
foreach(output IN ITEMS base variant other shared)
  if(output STREQUAL "base" OR output STREQUAL "variant")
    set(source main.frag)
  elseif(output STREQUAL "other")
    set(source other.frag)
  else()
    set(source shared.frag)
  endif()
  set(definitions "")
  if(output STREQUAL "variant")
    set(definitions USE_CONDITIONAL=1)
  endif()
  mgfx_compile_shader(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/${source}"
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/out/${output}.spv"
    DEFINITIONS ${definitions} INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "fixture ${output}")
  list(APPEND outputs "${CMAKE_CURRENT_BINARY_DIR}/out/${output}.spv")
endforeach()
add_custom_target(shaders ALL DEPENDS ${outputs})
''')
            main = '''\
#version 450
#extension GL_GOOGLE_include_directive : require
#include "outer.glsl"
#ifdef USE_CONDITIONAL
#include "conditional.glsl"
#endif
layout(location=0) out vec4 color;
void main() { color = vec4(SHARED_VALUE); }
'''
            (src / "main.frag").write_text(main)
            (src / "shared.frag").write_text('''\
#version 450
#extension GL_GOOGLE_include_directive : require
#include "outer.glsl"
layout(location=0) out vec4 color;
void main() { color = vec4(SHARED_VALUE); }
''')
            (src / "other.frag").write_text('''\
#version 450
layout(location=0) out vec4 color;
void main() { color = vec4(1.0); }
''')
            (src / "outer.glsl").write_text('#include "nested.glsl"\n')
            (src / "nested.glsl").write_text('#define SHARED_VALUE 0.5\n')
            (src / "conditional.glsl").write_text('// conditional variant only\n')
            (src / "added.glsl").write_text('// added later\n')

            env = dict(os.environ, SHADER_TEST_LOG=str(log), SHADER_TEST_GLSLC=compiler,
                       TMPDIR=str(root))
            configure = subprocess.run([
                "cmake", "-S", str(src), "-B", str(build), "-G",
                os.environ.get("SHADER_DEPS_GENERATOR", "Ninja"),
                f"-DMGFX_HELPER={HELPER}", f"-DSHADER_COMPILER={wrapper}",
            ], cwd=ROOT, env=env, text=True, capture_output=True, timeout=60)
            self.assertEqual(configure.returncode, 0, configure.stdout + configure.stderr)

            def compile_outputs(expected, *, succeeds=True):
                log.write_text("")
                result = subprocess.run(["cmake", "--build", str(build), "--parallel", "1"],
                                        cwd=ROOT, env=env, text=True, capture_output=True,
                                        timeout=60)
                if succeeds:
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                else:
                    self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
                calls = [json.loads(line) for line in log.read_text().splitlines()]
                actual = [Path(args[args.index("-o") + 1]).name for args in calls]
                if expected is not None:
                    self.assertCountEqual(actual, [name + ".spv" for name in expected],
                                          result.stdout + result.stderr)
                return actual

            def change(path, content):
                # A full second also covers filesystems with coarse timestamps.
                outputs = list((build / "out").glob("*.spv"))
                if outputs:
                    latest = max(p.stat().st_mtime_ns for p in outputs)
                    delay = (latest + 1_050_000_000 - time.time_ns()) / 1_000_000_000
                    if delay > 0:
                        time.sleep(delay)
                path.write_text(content)

            compile_outputs({"base", "variant", "other", "shared"})
            compile_outputs(set())
            change(src / "nested.glsl", '#define SHARED_VALUE 0.6\n')
            compile_outputs({"base", "variant", "shared"})
            change(src / "conditional.glsl", '// edited conditional\n')
            compile_outputs({"variant"})
            change(src / "main.frag", main.replace('#include "outer.glsl"',
                                                    '#include "outer.glsl"\n#include "added.glsl"'))
            compile_outputs({"base", "variant"})
            change(src / "added.glsl", '// edited added include\n')
            compile_outputs({"base", "variant"})
            change(src / "main.frag", main)
            compile_outputs({"base", "variant"})
            change(src / "added.glsl", '// no longer included\n')
            compile_outputs(set())
            (src / "nested.glsl").unlink()
            self.assertTrue(compile_outputs(None, succeeds=False))
            change(src / "nested.glsl", '#define SHARED_VALUE 0.7\n')
            compile_outputs({"base", "variant", "shared"})
            compile_outputs(set())


if __name__ == "__main__":
    unittest.main()
