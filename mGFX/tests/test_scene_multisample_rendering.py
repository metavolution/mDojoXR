"""Exercise ScenePass's actual attachment setup without a device submission."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
OUTPUT = ROOT / "build-slice-checks/scene-multisample-rendering"


class SceneMultisampleRendering(unittest.TestCase):
    def test_production_attachment_setup(self):
        source = (ROOT / "mGFX/src/ScenePass.cpp").read_text()
        start = source.index("    const bool isFirstSceneWrite =", source.index("void ScenePass::recordScenePassImpl"))
        end = source.index("    VkBuffer indirectBuffer", start)
        setup = source[start:end]
        compiler = shutil.which("g++")
        self.assertIsNotNone(compiler)
        OUTPUT.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=OUTPUT) as directory:
            directory = Path(directory)
            (directory / "setup.h").write_text(setup)
            # Exercise the production setup for both opaque boundaries that
            # precede a separate refractive scope. The existing fixture below
            # also covers fused dry water and the one-sample path.
            harness = (ROOT / "mGFX/tests/test_scene_multisample_rendering.cpp").read_text()
            marker = '        std::cout << "PASS 6 production rendering attachment setups; no GPU submission\\n";'
            if harness.count(marker) != 1:
                self.fail("attachment fixture insertion point changed")
            harness = harness.replace(marker, r'''
        view.sceneTargets.samples = VK_SAMPLE_COUNT_4_BIT;
        plan.hasGenericCullingDraws = false;
        plan.translucentEnabled = true;
        plan.refractionEnabled = true;
        early = capture(view, plan, false, OpaqueDrawPhase::Early, false);
        require(early.color.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR &&
                early.color.storeOp == VK_ATTACHMENT_STORE_OP_STORE &&
                early.color.resolveMode == VK_RESOLVE_MODE_AVERAGE_BIT &&
                early.color.resolveImageView == view.sceneTargets.colorResolve.view &&
                early.depth.storeOp == VK_ATTACHMENT_STORE_OP_STORE &&
                early.depth.resolveMode == VK_RESOLVE_MODE_NONE,
                "no-cull opaque observation must resolve while retaining raster color and depth");
        translucent = capture(view, plan, true, OpaqueDrawPhase::Early, false);
        require(translucent.color.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD &&
                translucent.color.storeOp == VK_ATTACHMENT_STORE_OP_DONT_CARE &&
                translucent.color.resolveMode == VK_RESOLVE_MODE_AVERAGE_BIT &&
                translucent.depth.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD,
                "no-cull translucency must load raster and perform final resolve");
        plan.hasGenericCullingDraws = true;
        early = capture(view, plan, false, OpaqueDrawPhase::Early, false);
        require(early.color.resolveMode == VK_RESOLVE_MODE_NONE &&
                early.color.storeOp == VK_ATTACHMENT_STORE_OP_STORE &&
                early.depth.resolveMode == VK_RESOLVE_MODE_MAX_BIT,
                "culled early scope must preserve raster and resolve only HZB depth");
        late = capture(view, plan, false, OpaqueDrawPhase::Late, false);
        require(late.color.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD &&
                late.color.storeOp == VK_ATTACHMENT_STORE_OP_STORE &&
                late.color.resolveMode == VK_RESOLVE_MODE_AVERAGE_BIT &&
                late.depth.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD &&
                late.depth.storeOp == VK_ATTACHMENT_STORE_OP_STORE &&
                late.depth.resolveMode == VK_RESOLVE_MODE_NONE,
                "culled late opaque observation must resolve and retain raster attachments");
        translucent = capture(view, plan, true, OpaqueDrawPhase::Early, false);
        require(translucent.color.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD &&
                translucent.color.storeOp == VK_ATTACHMENT_STORE_OP_DONT_CARE &&
                translucent.color.resolveMode == VK_RESOLVE_MODE_AVERAGE_BIT,
                "culled translucency must load raster and perform final resolve");
        view.sceneTargets.translucentSamples = VK_SAMPLE_COUNT_1_BIT;
        early = capture(view, plan, false, OpaqueDrawPhase::Early, false);
        require(early.depth.resolveMode == VK_RESOLVE_MODE_MAX_BIT &&
                early.color.resolveMode == VK_RESOLVE_MODE_NONE &&
                early.color.storeOp == VK_ATTACHMENT_STORE_OP_STORE,
                "mixed culled early scope must retain raster and resolve HZB MAX");
        late = capture(view, plan, false, OpaqueDrawPhase::Late, false);
        require(late.color.resolveMode == VK_RESOLVE_MODE_AVERAGE_BIT &&
                late.color.resolveImageView == view.sceneTargets.colorResolve.view &&
                late.color.storeOp == VK_ATTACHMENT_STORE_OP_DONT_CARE &&
                late.depth.resolveMode == VK_RESOLVE_MODE_MIN_BIT &&
                late.depth.resolveImageView == view.sceneTargets.translucentDepth.view &&
                late.depth.storeOp == VK_ATTACHMENT_STORE_OP_STORE,
                "mixed opaque boundary must resolve HDR/depth and preserve interval source depth");
        translucent = capture(view, plan, true, OpaqueDrawPhase::Early, false);
        require(translucent.color.imageView == view.sceneTargets.colorResolve.view &&
                translucent.color.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD &&
                translucent.color.resolveMode == VK_RESOLVE_MODE_NONE &&
                translucent.color.storeOp == VK_ATTACHMENT_STORE_OP_STORE &&
                translucent.depth.imageView == view.sceneTargets.translucentDepth.view &&
                translucent.depth.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD,
                "mixed translucency must load resolved 1x attachments without another resolve");
        plan.hasGenericCullingDraws = false;
        plan.refractionEnabled = false;
        early = capture(view, plan, false, OpaqueDrawPhase::Early, false);
        require(early.color.resolveMode == VK_RESOLVE_MODE_AVERAGE_BIT &&
                early.depth.resolveMode == VK_RESOLVE_MODE_MIN_BIT &&
                early.depth.resolveImageView == view.sceneTargets.translucentDepth.view,
                "mixed dry no-cull scope must still resolve HDR and test depth");
        plan.refractionEnabled = true;
        early = capture(view, plan, false, OpaqueDrawPhase::Early, false);
        require(early.depth.resolveMode == VK_RESOLVE_MODE_MIN_BIT &&
                early.depth.storeOp == VK_ATTACHMENT_STORE_OP_STORE,
                "mixed no-cull refraction must retain raster depth for interval compute");
        std::cout << "PASS existing and refractive attachment setups; no GPU submission\n";
''')
            (directory / "attachment_harness.cpp").write_text(harness)
            binary = directory / "attachment-setup"
            compiled = subprocess.run([
                compiler, "-std=c++23", "-Wall", "-Wextra", f"-I{directory}",
                str(directory / "attachment_harness.cpp"),
                "-o", str(binary),
            ], cwd=ROOT, capture_output=True, text=True, timeout=40)
            self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
            checked = subprocess.run([str(binary)], cwd=ROOT, capture_output=True,
                                     text=True, timeout=5)
            self.assertEqual(checked.returncode, 0, checked.stdout + checked.stderr)
            print(checked.stdout.strip())


if __name__ == "__main__":
    unittest.main()
