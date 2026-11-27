#include "../examples/nature_geometry/TexturedGeometry.h"
#include <algorithm>
#include <cmath>
#include <iostream>

int main() {
    using namespace epi_sculpt::forest_opus;
    for (int variant=0;variant<3;++variant) {
        const auto source=buildBoulderMesh(42,variant);
        const auto textured=nature_example::unwrapRockSeam(source);
        if (textured.indices.size()!=source.indices.size() || textured.vertices.size()<source.vertices.size() ||
            textured.vertices.size()>2*source.vertices.size()) return 1;
        for (std::size_t i=0;i<textured.indices.size();i+=3) {
            float low=10,high=-10;
            for (unsigned c=0;c<3;++c) {
                const auto& v=textured.vertices.at(textured.indices[i+c]);
                const auto& original=source.vertices.at(source.indices[i+c]);
                if (v.p.x!=original.p.x || v.p.y!=original.p.y || v.p.z!=original.p.z ||
                    v.n.x!=original.n.x || v.n.y!=original.n.y || v.n.z!=original.n.z ||
                    v.uv.y!=original.uv.y ||
                    ((original.uv.y>0.001f && original.uv.y<0.999f) &&
                     std::abs(std::remainder(v.uv.x-original.uv.x,1.0f))>1e-6f)) return 2;
                low=std::min(low,v.uv.x); high=std::max(high,v.uv.x);
            }
            if (high-low>0.50001f) return 3;
        }
        for (const auto& v:textured.vertices) {
            const auto t=nature_example::rockTangent(v);
            if (!std::isfinite(t.x) || !std::isfinite(t.y) || !std::isfinite(t.z) ||
                std::abs(length(t)-1.0f)>1e-4f || std::abs(dot(t,v.n))>1e-4f) return 4;
        }
    }
    std::cout << "textured boulder seam and tangent contracts passed\n";
}
