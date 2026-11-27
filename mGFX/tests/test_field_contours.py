"""Focused contour feature checks: no renderer build, device or readback."""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import unittest

sys.dont_write_bytecode=True
from test_skinning_frame import ROOT,adapt_glsl,block,uncomment

OUTPUT=ROOT.parent / "build-slice-checks/field-contours"
SCULPT=ROOT.parent / "3dEpiSculpTMorph"


class FieldContoursContract(unittest.TestCase):
    def test_math_and_authored_state(self):
        compiler=shutil.which("g++")
        if compiler is None:
            self.skipTest("g++ unavailable; contours not numerically qualified")
        OUTPUT.mkdir(parents=True,exist_ok=True)
        helper=(ROOT / "shaders/lib/field_contours.glsl").read_text()
        (OUTPUT / "field_contours_glsl.inc").write_text(adapt_glsl(helper))
        binary=OUTPUT / "test_field_contours"
        result=subprocess.run([
            compiler,"-std=c++20","-O0","-pthread","-ffunction-sections","-fdata-sections",
            "-I",str(OUTPUT),"-I",str(ROOT.parent / "include"),str(ROOT / "tests/test_field_contours.cpp"),
            str(SCULPT / "SculptureSerializer.cpp"),str(SCULPT / "SculptureGpuAbi.cpp"),
            str(SCULPT / "SculptureProgramSchema.cpp"),str(SCULPT / "SculptureFractalCatalog.cpp"),
            "-Wl,--gc-sections","-o",str(binary),
        ],text=True,capture_output=True,timeout=45)
        self.assertEqual(result.returncode,0,result.stdout+result.stderr)
        result=subprocess.run([str(binary)],text=True,capture_output=True,timeout=10)
        self.assertEqual(result.returncode,0,result.stdout+result.stderr)
        print(result.stdout.strip())

    def test_frozen_intent_and_actual_consumers(self):
        bridge=uncomment((SCULPT / "SculptureRenderBridge.cpp").read_text())
        relief=block(bridge,r"void SculptureRenderBridge::drawRelief\([^)]*\)")
        self.assertIn("resolveReliefContourSettings(",relief)
        self.assertIn("{params.reliefContourDensity, params.reliefContourStyle}",relief)
        self.assertEqual(relief.count("applyPoincareDisk ? 1.0f : 0.0f, contourDensity"),1)
        self.assertEqual(relief.count("reliefFlags, false, false, extraData"),1)
        self.assertEqual(relief.count("draw.draw("),1)
        external=block(relief,r"if\s*\(field.transport == EpiFeedbackFieldTransport::ExternalMemory\)")
        staged=block(relief,r"else if\s*\(field.transport == EpiFeedbackFieldTransport::HostStaged\)")
        self.assertIn("drawSelectedRelief(ringIndex);",external)
        self.assertIn("drawSelectedRelief(reliefFrameIndex_);",staged)
        self.assertLess(external.index("enqueueExternalWait("),external.index("drawSelectedRelief("))
        self.assertLess(staged.index("bindCanonicalReliefField("),staged.index("drawSelectedRelief("))
        self.assertIn("contourDensity > 0.0f",relief)
        self.assertIn("mgfx::pbr::kFeatureFlagReliefSignedLuminance",relief)
        self.assertIn("contourStyle == 2U",relief)
        self.assertIn("mgfx::pbr::kFeatureFlagReliefMajorContours",relief)
        fragment=uncomment((ROOT / "shaders/mesh.frag").read_text())
        ink=block(fragment,r"if\s*\(\(pc.featureFlags & 32768u\) != 0u\)")
        self.assertIn("dot(sampled.rgb, vec3(0.2126, 0.7152, 0.0722))",ink)
        self.assertIn("fwidth(fieldLuminance)",ink)
        self.assertIn("baseAlbedo *= reliefContourVisibility;",ink)
        self.assertIn("mat_.emissive.rgb * emissiveTex * reliefContourVisibility",fragment)
        self.assertIn("(pc.featureFlags & 98304u) == 98304u",fragment)
        self.assertIn("fieldSignedLuminanceCoordinate(fieldLuminance, fwidth(fieldLuminance))",ink)
        self.assertIn("(pc.featureFlags & 131072u) != 0u",ink)
        self.assertIn("fieldHierarchicalContourCoverage(fieldLuminance, pc.extraData.w, fwidth(fieldLuminance))",ink)
        self.assertIn("baseAlbedo = reliefDiagnosticColor * mat_.baseColorFactor.rgb * observedColor;",ink)
        self.assertIn("if (signedReliefObservation) emissiveTex = reliefDiagnosticColor;",fragment)
        self.assertLess(fragment.index("fieldContourCoverage(fieldLuminance"),fragment.index("#if MGFX_MESH_LIGHTING_STAGE == 0",fragment.index("void main")))
        simulation=uncomment((SCULPT / "SculptureApplicationSimulation.cpp").read_text())
        compose=block(simulation,r"void SculptureApplication::executeStageParameterComposition\([^)]*\)")
        self.assertEqual(compose.count("appState_.reliefContours.compose("),1)
        self.assertIn("{activeParams_.reliefContourDensity, activeParams_.reliefContourStyle}",compose)
        self.assertIn("activeParams_.reliefContourDensity = contours.density;",compose)
        self.assertIn("activeParams_.reliefContourStyle = contours.style;",compose)
        self.assertIn("activeParams_,",block(simulation,r"void SculptureApplication::executeStageFreezeFramePlan\([^)]*\)"))
        capture=(SCULPT / "SculptureApplicationPersistence.cpp").read_text()
        self.assertIn("framePlan.params(),",capture)
        self.assertEqual(capture.count("appState_.reliefContours.resolve("),1)
        self.assertIn("{world.params.reliefContourDensity, world.params.reliefContourStyle}",capture)
        self.assertIn("world.params.reliefContourDensity = contours.density;",capture)
        self.assertIn("world.params.reliefContourStyle = contours.style;",capture)
        schema=(ROOT / "include/mgfx/pbr/RenderSchema.h").read_text()
        self.assertRegex(schema,r"kFeatureFlagReliefContours\s*=\s*1u << 15")
        self.assertRegex(schema,r"kFeatureFlagReliefSignedLuminance\s*=\s*1u << 16")
        self.assertRegex(schema,r"kFeatureFlagReliefMajorContours\s*=\s*1u << 17")

    def test_live_input_application_and_hud_wiring(self):
        keys=uncomment((SCULPT / "SculptureCommandCenter.h").read_text())
        dispatch=block(keys,r"void dispatchApplicationKey\([^)]*\)")
        self.assertIn("eventBus_->post(EventReliefContourControl{*action});",dispatch)
        self.assertLess(dispatch.index("reliefContourActionFromKey"),dispatch.index("sculptureLiveCommandFromKey"))
        callback=block(keys,r"static void keyCallback\([^)]*\)")
        self.assertIn("if (action == GLFW_PRESS) center->dispatchApplicationKey(key, mods);",callback)
        application=uncomment((SCULPT / "SculptureApplicationCommands.cpp").read_text())
        handler=block(application,r"else if constexpr \(std::is_same_v<T, EventReliefContourControl>\)")
        self.assertIn("appState_.reliefContours.apply(arg.action);",handler)
        self.assertNotIn("requestTemporalReset",handler)
        startup=(SCULPT / "SculptureApplication.cpp").read_text()
        self.assertIn("appState_.reliefContours.setOverride(runtimeOptions.reliefContourDensity);",startup)
        hud=uncomment((SCULPT / "SculptureApplicationHud.cpp").read_text())
        self.assertIn("const SculptureProgramParams& params = framePlan.params();",hud)
        self.assertIn("static_cast<double>(params.reliefContourDensity)",hud)
        self.assertIn("reliefContourStyleName(params.reliefContourStyle)",hud)
        self.assertIn("Alt+Shift+] style",hud)
        self.assertNotIn("params.reliefContourStyle ==",hud)
        self.assertNotIn('"SculptureReliefContours.h"',(SCULPT / "SculptureRenderBridge.cpp").read_text())
        self.assertNotIn('"SculptureReliefContours.h"',(SCULPT / "SculptureRuntimeOptions.h").read_text())
        self.assertNotIn("reliefContours.value()",hud)
        self.assertLess(hud.index("static_cast<std::size_t>(offset) >= size"),hud.index("buffer + offset"))

    def test_selected_fragment_variants(self):
        validator=shutil.which("glslangValidator")
        if validator is None:
            self.skipTest("glslangValidator unavailable; shader syntax unqualified")
        OUTPUT.mkdir(parents=True,exist_ok=True)
        for stage in (1,2,4):
            with self.subTest(stage=stage):
                result=subprocess.run([
                    validator,"-V","--target-env","vulkan1.3","-S","frag",
                    "-I"+str(ROOT / "shaders"),"-I"+str(ROOT / "include"),
                    "-DMGFX_MESH_STABLE_BASE=1",
                    f"-DMGFX_MESH_LIGHTING_STAGE={stage}",str(ROOT / "shaders/mesh.frag"),
                    "-o",str(OUTPUT / f"mesh-stage-{stage}.spv"),
                ],text=True,capture_output=True,timeout=30)
                self.assertEqual(result.returncode,0,result.stdout+result.stderr)


if __name__=="__main__":
    unittest.main()
