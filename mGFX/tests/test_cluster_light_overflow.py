#!/usr/bin/env python3
"""Pin the producer/consumer overflow protocol without requiring a GPU."""
from pathlib import Path
import re
import unittest

SHADERS = Path(__file__).resolve().parents[1] / "shaders"


class ClusterLightOverflow(unittest.TestCase):
    def test_depth_metadata_is_published_and_consumed_with_the_list(self):
        sources = [(SHADERS / name).read_text() for name in (
            "light_cull.comp", "mesh.frag", "volumetric_fog_inject.comp")]
        declaration = re.compile(
            r"buffer ClusterIndices\s*\{\s*uint globalIndexCount;[^\n]*\n"
            r"\s*float depthScale;[^\n]*\n\s*float depthBias;\s*\n"
            r"\s*uint indices\[\];", re.MULTILINE)
        for source in sources:
            self.assertRegex(source, declaration)
        self.assertIn("outIndices.depthScale = pc.scale;", sources[0])
        self.assertIn("outIndices.depthBias = pc.bias;", sources[0])
        for consumer in ((SHADERS / "lib/mesh_stage3_clustered.glsl").read_text(), sources[2]):
            self.assertIn("clusterDepthMappingValid(depthMapping)", consumer)
            self.assertIn("clusterDepthSlice(viewDepth, depthMapping)" if consumer == sources[2]
                          else "clusterDepthSlice(viewDist, depthMapping)", consumer)
            self.assertIn("offset > indexLength || count > indexLength - offset", consumer)
            self.assertIn("if (directLightLoop) count = lightSpan;", consumer)
        root = SHADERS.parent
        producer = (root / "src/LightCullingPass.cpp").read_text()
        header = (root / "src/LightCullingPass.h").read_text()
        self.assertIn("kIndicesHeaderBytes = 3 * sizeof(std::uint32_t)", header)
        self.assertIn("lane.dispatch.scale = depthMapping->scale;", producer)
        self.assertIn("lane.dispatch.bias = depthMapping->bias;", producer)
        self.assertIn("vkCmdFillBuffer(cmd, lane.indices->handle(), 0, sizeof(std::uint32_t), 0)", producer)

    def test_real_producer_and_both_consumers_use_overflow_contract(self):
        contract = (SHADERS / "lib/cluster_light_contract.glsl").read_text()
        producer = (SHADERS / "light_cull.comp").read_text()
        mesh = (SHADERS / "lib/mesh_stage3_clustered.glsl").read_text()
        fog = (SHADERS / "volumetric_fog_inject.comp").read_text()
        self.assertIn("kClusterLightListCapacity = 128u", contract)
        self.assertIn("return count > kClusterLightListCapacity", contract)
        self.assertIn("publishedCount = kClusterLightListAllocationFailure", producer)
        self.assertIn("clusters[clusterIdx].count = publishedCount", producer)
        self.assertIn("clusterRequiresDirectLightSpan(visibleCount) ? 0u : visibleCount", producer)
        self.assertIn('#include "cluster_light_contract.glsl"', mesh)
        self.assertIn('#include "lib/cluster_light_contract.glsl"', fog)
        for source in (mesh, fog):
            self.assertIn("clusterRequiresDirectLightSpan(count)", source)
            self.assertIn("directLightLoop ? k : clusterIndices.indices[offset + k]", source)
            self.assertIn("min(uint(lightsData.lights.length()), 4096u)", source)
        self.assertIn("offset > indexLength || count > indexLength - offset", mesh)
        self.assertIn("i >= lightSpan || lightsData.lights[i].positionKind.w < 0.0", mesh)


if __name__ == "__main__":
    unittest.main()
