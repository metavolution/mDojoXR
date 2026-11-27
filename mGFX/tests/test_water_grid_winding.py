"""Check the actual water grid's outward winding without a GPU or window."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class WaterGridWinding(unittest.TestCase):
    def test_surface_and_all_skirts_face_outward(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler unavailable")
        source = (ROOT / "3dEpiSculpTMorph/WaterExhibitionRoom.h").read_text()
        start = source.index("[[nodiscard]] inline std::vector<std::uint32_t> buildWaterGridWithSkirtIndices(")
        end = source.index("\n}\n", start) + 2
        function = source[start:end]
        harness = r'''
#include <array>
#include <cstdint>
#include <vector>
// FUNCTION
struct Vec { float x, y, z; };
Vec sub(Vec a, Vec b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
Vec cross(Vec a, Vec b) { return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x}; }
float dot(Vec a, Vec b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
int main() {
    for (std::uint32_t n : {2U, 3U, 7U}) {
        std::vector<Vec> v(n*n+8U*n);
        for (std::uint32_t z=0; z<n; ++z)
            for (std::uint32_t x=0; x<n; ++x) v[z*n+x]={float(x),1.0f,float(z)};
        for (std::uint32_t side=0; side<4; ++side) {
            const auto base=n*n+side*2U*n;
            for (std::uint32_t k=0; k<n; ++k) {
                const auto edge=side==0 ? k : side==1 ? (n-1U)*n+k :
                    side==2 ? k*n : k*n+n-1U;
                v[base+k]=v[edge];
                v[base+n+k]=v[edge];
                v[base+n+k].y=0.0f;
            }
        }
        const auto indices=buildWaterGridWithSkirtIndices(n);
        const auto surfaceCount=(n-1U)*(n-1U)*6U;
        const auto sideCount=(n-1U)*6U;
        if (indices.size()!=surfaceCount+4U*sideCount) return 1;
        const std::array<Vec,5> outward{{{0,1,0},{0,0,-1},{0,0,1},{-1,0,0},{1,0,0}}};
        for (std::size_t i=0; i<indices.size(); i+=3) {
            if (indices[i]>=v.size() || indices[i+1]>=v.size() || indices[i+2]>=v.size()) return 2;
            const auto region=i<surfaceCount ? 0U : 1U+unsigned((i-surfaceCount)/sideCount);
            const auto a=v[indices[i]], b=v[indices[i+1]], c=v[indices[i+2]];
            if (!(dot(cross(sub(b,a),sub(c,a)),outward[region])>0.0f)) return 3;
        }
    }
}
'''.replace("// FUNCTION", function)
        with tempfile.TemporaryDirectory(prefix="water-grid-winding-", dir=ROOT / "mGFX/tests") as tmp:
            path = Path(tmp)
            (path / "test.cpp").write_text(harness)
            subprocess.run([compiler, "-std=c++20", "-Wall", "-Wextra", "-Werror",
                            str(path / "test.cpp"), "-o", str(path / "test")], check=True)
            subprocess.run([str(path / "test")], check=True)


if __name__ == "__main__":
    unittest.main()
