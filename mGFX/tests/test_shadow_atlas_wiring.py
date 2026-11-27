#!/usr/bin/env python3
"""Connect the footprint contract to each actual atlas reader."""
from pathlib import Path
import unittest

SHADERS = Path(__file__).resolve().parents[1] / "shaders"


class ShadowAtlasWiring(unittest.TestCase):
    def test_mesh_and_fog_use_shared_bounds(self):
        mesh = (SHADERS / "mesh.frag").read_text()
        fog = (SHADERS / "volumetric_fog_inject.comp").read_text()
        for source in (mesh, fog):
            self.assertIn('#include "lib/shadow_atlas_footprint.glsl"', source)
            self.assertIn("shadowAtlasTileFootprint(", source)
            self.assertIn("if (!footprint.valid) return 1.0", source)
        atlas = mesh.split("float sampleShadowAtlasTile(", 1)[1].split(
            "// Atmospheric IBL fallback", 1)[0]
        self.assertIn("vec2 atlasUV = footprint.uv", atlas)  # hard path
        self.assertIn("vec2 atlasMin = footprint.minimum", atlas)
        self.assertIn("vec2 atlasMax = footprint.maximum", atlas)
        self.assertIn("lightWidthTx, atlasMin, atlasMax", atlas)  # blocker search
        self.assertGreaterEqual(atlas.count("shadowAtlasTileTap(footprint, off)"), 3)
        self.assertIn("texture(shadowAtlas, footprint.uv)", fog)


if __name__ == "__main__":
    unittest.main()
