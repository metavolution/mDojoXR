"""Check the actual Island upload, shader-grid and horizon triangle producers."""
from pathlib import Path
import os
import re
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class IslandWinding(unittest.TestCase):
    def test_production_surfaces_face_their_normals(self):
        stage = (ROOT / "3dEpiSculpTMorph/island01/IslandSceneStage.cpp").read_text()
        upload = stage[stage.index("    auto indices = mesh.indices;"):]
        upload = upload[:upload.index("    return std::make_shared")]
        shader = (ROOT / "mGFX/shaders/island_water_surface.comp").read_text()
        grid = re.search(r"uint ids\[6\]=uint\[6\]\(([^)]+)\)", shader)
        self.assertIsNotNone(grid)
        horizon = (ROOT / "3dEpiSculpTMorph/island01/IslandOceanHorizon.cpp").read_text()
        begin = horizon.index("#ifdef MGFX_ISLAND01_PRODUCTION_WINDING")
        end = horizon.index("#endif", begin) + len("#endif")
        harness = r'''
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>
struct Vec { float x,y,z; };
float orientation(Vec a,Vec b,Vec c) {
    return (b.z-a.z)*(c.x-a.x)-(b.x-a.x)*(c.z-a.z);
}
int main() {
    struct { std::vector<unsigned> indices{0,2,1}; } mesh;
    // UPLOAD
    if(indices!=mesh.indices)return 1;
    for(unsigned nx:{2u,3u,7u}) {
        for(unsigned z=0;z+1<nx;++z)for(unsigned x=0;x+1<nx;++x) {
            unsigned a0=z*nx+x,b=a0+1,d=a0+nx+1,e=a0+nx;
            unsigned ids[6]={GRID};
            auto vertex=[&](unsigned i){return Vec{float(i%nx),float(i%3),float(i/nx)};};
            for(unsigned t=0;t<6;t+=3)
                if(orientation(vertex(ids[t]),vertex(ids[t+1]),vertex(ids[t+2]))<=0)return 2;
        }
    }
    indices.clear(); const unsigned base=0;
    // HORIZON
    const std::array<Vec,4> v{{{0,0,0},{1,0,0},{0,0,1},{1,0,1}}};
    for(unsigned t=0;t<indices.size();t+=3)
        if(orientation(v[indices[t]],v[indices[t+1]],v[indices[t+2]])<=0)return 3;
}
'''.replace("// UPLOAD", upload).replace("GRID", grid.group(1)).replace("// HORIZON", horizon[begin:end])
        with tempfile.TemporaryDirectory(prefix="island-winding-", dir=ROOT / "mGFX/tests") as directory:
            path = Path(directory)
            (path / "check.cpp").write_text(harness)
            subprocess.run(shlex.split(os.environ.get("CXX", "c++")) + [
                "-std=c++23", "-Wall", "-Wextra", "-Werror", "-DMGFX_ISLAND01_PRODUCTION_WINDING=1",
                str(path / "check.cpp"), "-o", str(path / "check")], check=True)
            subprocess.run([str(path / "check")], check=True)


if __name__ == "__main__":
    unittest.main()
