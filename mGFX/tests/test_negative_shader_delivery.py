"""Check optional photographic negative artifacts and shader ABI without building the renderer."""

from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
WORK = ROOT / "build-slice-checks/negative-shader-delivery"


class NegativeShaderDelivery(unittest.TestCase):
    def test_shader_variants_and_layout(self):
        missing = [name for name in ("glslc", "spirv-val", "spirv-dis")
                   if not shutil.which(name)]
        if missing:
            self.skipTest("missing shader tools: " + ", ".join(missing))
        WORK.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=WORK) as directory:
            folder = Path(directory)
            command = ["glslc", "-O", "--target-env=vulkan1.3", "-I", "mGFX/shaders",
                       "-I", "mGFX/include", "mGFX/shaders/post.frag"]
            layouts = []
            variants = ((), ("-DMGFX_ENABLE_COLOR_INVERT_POST=1",),
                        ("-DMGFX_ENABLE_COLOR_INVERT_POST=1", "-DMGFX_POST_COLORINVERT_DISPLAY=1"))
            for index, definitions in enumerate(variants):
                with self.subTest(variant=index):
                    output = folder / f"post-{index}.spv"
                    self.run_command(*command, *definitions, "-o", output)
                    self.run_command("spirv-val", "--target-env", "vulkan1.3", output)
                    assembly = self.run_command("spirv-dis", output).stdout
                    offsets = {}
                    for struct, member, offset in re.findall(
                            r"OpMemberDecorate (%\S+) (\d+) Offset (\d+)", assembly):
                        offsets.setdefault(struct, {})[int(member)] = int(offset)
                    settings = [members for members in offsets.values() if len(members) == 185]
                    self.assertEqual(len(settings), 1, "expected one complete settings block")
                    self.assertEqual(set(settings[0]), set(range(185)))
                    layouts.append(settings[0])
                    ids = {int(value) for value in re.findall(r"SpecId (\d+)", assembly)}
                    self.assertTrue({68, 69}.issubset(ids))
                    self.assertEqual(max(ids), 69)
                    if index:
                        self.assertIn(47, ids)
                    preprocessed = self.run_command(*command, *definitions, "-E").stdout
                    self.assertEqual("vec3 applyColorInvert(" in preprocessed, index != 0)
                    self.assertEqual("float colorInvertEncode(" in preprocessed, index == 2)
                    self.assertEqual("float colorInvertDecode(" in preprocessed, index == 2)
            self.assertEqual(layouts[0], layouts[1])
            self.assertEqual(layouts[0], layouts[2])
            invalid = [(('-DMGFX_POST_COLORINVERT_DISPLAY=1',),
                        'Display color inversion requires')]
            for other in ('DUOTONE', 'BLEACH_BYPASS', 'COLOR_VISION'):
                invalid.append((('-DMGFX_ENABLE_COLOR_INVERT_POST=1',
                                 f'-DMGFX_ENABLE_{other}_POST=1'),
                                'Color inversion requires a separate post recipe'))
            for definitions, diagnostic in invalid:
                result = self.run_command(*command, *definitions, '-o', folder / 'invalid.spv', ok=False)
                self.assertIn(diagnostic, result.stderr)

    def test_actual_artifact_registration(self):
        if not shutil.which("cmake"):
            self.skipTest("cmake is missing")
        lines = (ROOT / "mGFX/CMakeLists.txt").read_text().splitlines()
        starts = [i for i, line in enumerate(lines)
                  if line.strip() == "foreach(_src ${MGFX_SHADER_SRCS})"]
        self.assertEqual(len(starts), 1)
        depth = 0
        for end in range(starts[0], len(lines)):
            line = lines[end].strip()
            if line.startswith("foreach("):
                depth += 1
            elif line.startswith("endforeach("):
                depth -= 1
                if depth == 0:
                    break
        else:
            self.fail("shader registration loop has no closing boundary")
        body = "\n".join(lines[starts[0]:end + 1])
        # Only the compiler command is replaced; the actual registration loop runs.
        prefix = r'''cmake_minimum_required(VERSION 3.24)
set(CMAKE_CURRENT_SOURCE_DIR "${SOURCE_ROOT}")
set(MGFX_SHADER_BIN_DIR "${OUTPUT_ROOT}/unbuilt")
set(MGFX_SHADER_SRCS "${SOURCE_ROOT}/shaders/post.frag")
function(mgfx_compile_shader)
 cmake_parse_arguments(PARSE_ARGV 0 call "" "SOURCE;OUTPUT;COMMENT;OUT_RECEIPT"
   "DEFINITIONS;INCLUDE_DIRECTORIES")
 get_filename_component(name "${call_OUTPUT}" NAME)
 if(name STREQUAL "post.frag.spv" AND call_DEFINITIONS)
  message(FATAL_ERROR "optional definitions leaked into canonical shader")
 endif()
 set(suffix "")
 set(definitions ${call_DEFINITIONS})
 list(SORT definitions)
 foreach(definition ${definitions})
  string(REPLACE "=" "_" fragment "${definition}")
  string(APPEND suffix ".${fragment}")
 endforeach()
 if(NOT name STREQUAL "post.frag${suffix}.spv")
  message(FATAL_ERROR "definitions '${definitions}' do not match output '${name}'")
 endif()
 list(APPEND registered "${name}")
 set(registered "${registered}" PARENT_SCOPE)
endfunction()
foreach(MGFX_ENABLE_DUOTONE_POST 0 1)
 foreach(MGFX_ENABLE_BLEACH_BYPASS_POST 0 1)
   foreach(MGFX_ENABLE_COLOR_INVERT_POST 0 1)
    foreach(MGFX_ENABLE_COLOR_VISION_POST 0 1)
   set(registered "")
'''
        suffix = r'''
   set(expected "post.frag.spv")
   foreach(pair "${MGFX_ENABLE_DUOTONE_POST}|DUOTONE_POST|DUOTONE_LINEAR"
                "${MGFX_ENABLE_BLEACH_BYPASS_POST}|BLEACH_BYPASS_POST|BLEACH_LUMA_CHROMA"
                "${MGFX_ENABLE_COLOR_INVERT_POST}|COLOR_INVERT_POST|COLORINVERT_DISPLAY"
                "${MGFX_ENABLE_COLOR_VISION_POST}|COLOR_VISION_POST|COLORVISION_DISPLAY")
    string(REPLACE "|" ";" fields "${pair}")
    list(GET fields 0 enabled)
    if(enabled)
     list(GET fields 1 module)
     list(GET fields 2 implementation)
     list(APPEND expected "post.frag.MGFX_ENABLE_${module}_1.spv"
       "post.frag.MGFX_ENABLE_${module}_1.MGFX_POST_${implementation}_1.spv")
    endif()
   endforeach()
   list(SORT expected)
   list(SORT registered)
   if(NOT "${expected}" STREQUAL "${registered}")
    message(FATAL_ERROR "registered '${registered}' differs from '${expected}'")
   endif()
    endforeach()
   endforeach()
 endforeach()
endforeach()
'''
        WORK.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=WORK) as directory:
            script = Path(directory) / "registration.cmake"
            script.write_text(prefix + body + suffix)
            self.run_command("cmake", f"-DSOURCE_ROOT={ROOT / 'mGFX'}",
                             f"-DOUTPUT_ROOT={directory}", "-P", script)

    def run_command(self, *command, ok=True):
        result = subprocess.run([str(part) for part in command], cwd=ROOT,
                                capture_output=True, text=True, timeout=60)
        detail = f"{command!r}\n{result.stdout}{result.stderr}"
        if ok:
            self.assertEqual(result.returncode, 0, detail)
        else:
            self.assertNotEqual(result.returncode, 0, detail)
        return result


if __name__ == "__main__":
    unittest.main()
