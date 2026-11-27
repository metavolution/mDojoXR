"""Check actual mesh shader control flow, graph wiring, and optional SPIR-V."""

from pathlib import Path
import re
import os
import shlex
import tempfile
import shutil
import subprocess
import unittest


ROOT = Path(__file__).resolve().parents[1]


def uncomment(source):
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", source, flags=re.S)


def block(source, pattern):
    match = re.search(pattern, source)
    if match is None:
        raise AssertionError("missing contract boundary: " + pattern)
    start = source.index("{", match.end())
    depth = 1
    for pos in range(start + 1, len(source)):
        depth += (source[pos] == "{") - (source[pos] == "}")
        if depth == 0:
            return source[start + 1:pos]
    raise AssertionError("unclosed contract boundary")


class RefractionShaderContract(unittest.TestCase):
    def test_compiled_reflection_clip_and_depth_contract(self):
        glslc = os.environ.get("MGFX_GLSLC") or shutil.which("glslc")
        disassembler = os.environ.get("MGFX_SPIRV_DIS") or shutil.which("spirv-dis")
        if not glslc or not disassembler:
            self.skipTest("glslc or spirv-dis unavailable; compiled reflection contract NOT qualified")

        scratch = ROOT.parent / ".work"
        scratch.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="reflection-spirv-", dir=scratch) as temporary:
            def compile_shader(filename, defines):
                binary = Path(temporary) / (filename + "-" + "-".join(defines) + ".spv")
                command = [glslc, "-O", "--target-env=vulkan1.3",
                           "-I", str(ROOT / "shaders"), "-I", str(ROOT / "include"),
                           *("-D" + define for define in defines),
                           str(ROOT / "shaders" / filename), "-o", str(binary)]
                built = subprocess.run(command, cwd=ROOT.parent, capture_output=True, text=True, timeout=60)
                self.assertEqual(built.returncode, 0, f"{filename} compile failed: {built.stderr}")
                result = subprocess.run([disassembler, str(binary)], cwd=ROOT.parent,
                                        capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, f"{filename} disassembly failed: {result.stderr}")
                return result.stdout

            def clip_output_is_written(spirv):
                # SPIR-V can expose ClipDistance as a standalone built-in or
                # as a member of the vertex output block. Resolve the actual
                # output variable and its access chain, not an OpName string.
                pointers = dict(re.findall(r"(%\S+)\s*=\s*OpTypePointer\s+Output\s+(%\S+)", spirv))
                output_vars = [(var, pointers.get(pointer)) for var, pointer in
                               re.findall(r"(%\S+)\s*=\s*OpVariable\s+(%\S+)\s+Output\b", spirv)]
                direct = set(re.findall(r"OpDecorate\s+(%\S+)\s+BuiltIn\s+ClipDistance\b", spirv))
                members = {(typ, int(index)) for typ, index in
                           re.findall(r"OpMemberDecorate\s+(%\S+)\s+(\d+)\s+BuiltIn\s+ClipDistance\b", spirv)}
                constants = {identifier: int(value) for identifier, value in
                             re.findall(r"(%\S+)\s*=\s*OpConstant\s+%\S+\s+(-?\d+)\b", spirv)}
                clip_roots = {var: None if var in direct else next(
                    (index for typ, index in members if typ == pointee), None)
                    for var, pointee in output_vars if var in direct or any(typ == pointee for typ, _ in members)}
                for address, base, indices in re.findall(
                        r"(%\S+)\s*=\s*Op(?:InBounds)?AccessChain\s+%\S+\s+(%\S+)\s+([^\n]+)", spirv):
                    if base not in clip_roots:
                        continue
                    path = indices.split()
                    member = clip_roots[base]
                    if member is not None and (not path or constants.get(path.pop(0)) != member):
                        continue
                    if path and constants.get(path[0]) == 0 and re.search(
                            r"\bOpStore\s+" + re.escape(address) + r"\s", spirv):
                        return True
                return False

            for vertex in ("mesh.vert", "mesh_compact.vert"):
                with self.subTest(vertex=vertex):
                    common = ["MGFX_MESH_STABLE_BASE=1", "MGFX_MESH_WRITE_VELOCITY=0"]
                    baseline = compile_shader(vertex, common)
                    clipped = compile_shader(vertex, common + ["MGFX_MESH_REFLECTION_CLIP=1"])
                    self.assertNotRegex(baseline, r"\bOpCapability\s+ClipDistance\b")
                    self.assertRegex(clipped, r"\bOpCapability\s+ClipDistance\b")
                    self.assertTrue(clip_output_is_written(clipped),
                                    "actual ClipDistance[0] output has no store")

            fragment = ["MGFX_MESH_STABLE_BASE=1", "MGFX_MESH_LIGHTING_STAGE=3",
                        "MGFX_MESH_WRITE_NORMAL_GBUFFER=0"]
            solid = compile_shader("mesh.frag", fragment)
            mask = compile_shader("mesh.frag", fragment + ["MGFX_MESH_ALPHA_MASK=1"])
            self.assertRegex(solid, r"\bOpExecutionMode\s+%\S+\s+EarlyFragmentTests\b")
            termination = r"\bOp(?:Kill|TerminateInvocation|DemoteToHelperInvocation(?:EXT)?)\b"
            self.assertNotRegex(solid, termination)
            self.assertNotRegex(mask, r"\bOpExecutionMode\s+%\S+\s+EarlyFragmentTests\b")
            self.assertRegex(mask, termination)

    def test_known_exclusions_match_preprocessed_fragment_control_flow(self):
        cpp = shutil.which("cpp")
        if cpp is None:
            self.skipTest("C preprocessor unavailable; no shader control-flow qualification")
        source = (ROOT / "shaders/mesh.frag").read_text()
        source = re.sub(r"^#(version|extension)[^\n]*", "", source, flags=re.M)
        for stage in (0, 1, 2, 3):
            for normals in (0, 1):
                for probe in ((0,) if stage != 2 else (1, 2, 3)):
                    with self.subTest(stage=stage, normals=normals, probe=probe):
                        result = subprocess.run([
                            cpp, "-P", "-x", "c", "-I", str(ROOT / "shaders"),
                            "-I", str(ROOT / "include"),
                            "-DMGFX_MESH_STABLE_BASE=1", f"-DMGFX_MESH_LIGHTING_STAGE={stage}",
                            f"-DMGFX_MESH_WRITE_NORMAL_GBUFFER={normals}",
                            "-DMGFX_MESH_AMBIENT_STAGE=1", f"-DMGFX_MESH_AMBIENT_PROBE={probe}", "-",
                        ], input=source, text=True, capture_output=True, timeout=10, check=True)
                        main = block(uncomment(result.stdout), r"\bvoid\s+main\s*\(\s*\)")
                        depth = 0
                        unconditional_return = False
                        saw_sample = False
                        for match in re.finditer(r"[{}]|\breturn\b|\btexture(?:Lod)?\s*\(\s*opaqueSceneMap\b", main):
                            token = match.group()
                            if token == "{":
                                depth += 1
                            elif token == "}":
                                depth -= 1
                            elif token == "return" and depth == 0:
                                unconditional_return = True
                            elif token.startswith("texture"):
                                saw_sample = True
                                break
                        self.assertTrue(saw_sample, "test must locate the actual opaque-scene sample")
                        self.assertEqual(unconditional_return, stage <= 2)

    def test_planar_receiver_admission_matches_real_draw_lane(self):
        source = (ROOT / "src/FrameOrchestrator.cpp").read_text()
        begin = source.index("const bool hasReceiver =")
        end = source.index("if (graphView.planarReflectionPlane", begin)
        region = source[begin:end]
        start = region.index("[](const auto& item) {") + len("[](const auto& item) {")
        actual = region[start:region.index("}", start)]
        mutated = actual.replace("(item.viewMask & kDrawViewMain) &&", "")
        self.assertNotEqual(mutated, actual, "negative control must reach the view-mask check")
        draws = (ROOT / "include/mgfx/DrawQueue.h").read_text()
        schema = (ROOT / "include/mgfx/pbr/RenderSchema.h").read_text()
        main_bit = re.search(r"kDrawViewMain\s*=\s*([^,;]+)", draws).group(1)
        planar_bit = re.search(r"kFeatureFlagPlanarReflection\s*=\s*([^;]+)", schema).group(1)
        scratch = ROOT.parent / ".work"
        scratch.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=scratch) as temporary:
            for name, body, expected in (("actual", actual, 0), ("missing-mask", mutated, 1)):
                code = r'''#include <initializer_list>
#include <cstdint>
constexpr std::uint32_t kDrawViewMain = MAIN;
namespace pbr { constexpr std::uint32_t kFeatureFlagPlanarReflection = PLANAR; }
struct Item { bool translucent; std::uint32_t viewMask; std::uint32_t featureFlags; };
int main() {
    const auto accepts=[](const auto& item) { BODY };
    for(bool t : {false,true}) for(bool main : {false,true}) for(bool flag : {false,true}) {
        Item item{t, main?kDrawViewMain:0u, flag?pbr::kFeatureFlagPlanarReflection:0u};
        if(accepts(item)!=(t && main && flag))return 1;
    }
    return 0;
}
'''.replace("MAIN", main_bit).replace("PLANAR", planar_bit).replace("BODY", body)
                path = Path(temporary) / (name + ".cpp")
                binary = Path(temporary) / name
                path.write_text(code)
                compiler = shlex.split(os.environ.get("CXX", "c++"))
                self.assertTrue(compiler, "CXX must name a compiler")
                subprocess.run(compiler + ["-std=c++20", str(path), "-o", str(binary)],
                               cwd=ROOT.parent, capture_output=True, text=True, timeout=30, check=True)
                result = subprocess.run([str(binary)], cwd=ROOT.parent, capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, expected, f"{name}: {result.stderr}")

    def test_engine_and_graph_consume_the_same_admitted_frame_fact(self):
        engine_src = (ROOT / "src/Engine_FramePlan.cpp").read_text()
        if "buildFrameRenderPlan" not in engine_src:
            engine_src = (ROOT / "src/Engine.cpp").read_text()
        engine = uncomment(engine_src)
        planner = block(engine, r"Engine::FrameRenderPlan\s+Engine::buildFrameRenderPlan\s*\(")
        self.assertIn("plan.refractionPipelinesAvailable = m_meshPass->refractionPipelinesAvailable()", planner)
        self.assertIn(".refractionPipelinesAvailable = plan.refractionPipelinesAvailable", planner)
        self.assertIn("plan.refractionEnabled = admission.refractionEnabled", planner)
        scene = uncomment((ROOT / "src/ScenePass.cpp").read_text())
        copy = block(scene, r"if\s*\(plan\.refractionEnabled\s*&&[^\n]+\)")
        self.assertIn("nameOpaqueSceneCopy", copy)
        self.assertRegex(copy, r"\bvkCmd(?:Blit|Copy)Image\b")
        sample = block(scene, r"if\s*\(plan\.refractionEnabled\)")
        self.assertIn("translucentPass.read(view.resources.opaqueCopy", sample)
        self.assertLess(scene.index("nameOpaqueSceneCopy"), scene.index("nameTranslucentScene"))


if __name__ == "__main__":
    unittest.main()
