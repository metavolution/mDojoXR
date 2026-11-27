#pragma once
#include "ForestOpusGeometry.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace nature_example {

// The source sphere uses periodic longitude UVs. Split only seam vertices so
// interpolation takes the short path through u=1 rather than across the tile.
// This is a presentation adapter: the source geometry and exporter stay stable.
inline epi_sculpt::forest_opus::OpusMesh unwrapRockSeam(
        const epi_sculpt::forest_opus::OpusMesh& source) {
    auto result = source;
    std::vector<std::uint32_t> shifted(source.vertices.size(), std::numeric_limits<std::uint32_t>::max());
    if (result.indices.size() % 3 != 0) throw std::invalid_argument("rock mesh is not triangular");
    for (std::size_t i=0; i<result.indices.size(); i+=3) {
        std::array<std::uint32_t,3> index{result.indices[i],result.indices[i+1],result.indices[i+2]};
        for (auto v:index) if (v>=source.vertices.size()) throw std::invalid_argument("invalid rock index");
        const auto [lo,hi]=std::minmax({source.vertices[index[0]].uv.x,
                                      source.vertices[index[1]].uv.x,
                                      source.vertices[index[2]].uv.x});
        for (std::size_t corner=0;corner<3 && hi-lo>0.5f;++corner) {
            const auto original=index[corner];
            if (source.vertices[original].uv.x>=0.5f) continue;
            auto& duplicate=shifted[original];
            if (duplicate==std::numeric_limits<std::uint32_t>::max()) {
                if (result.vertices.size()>=std::numeric_limits<std::uint32_t>::max())
                    throw std::overflow_error("rock seam vertex count exceeds uint32");
                duplicate=static_cast<std::uint32_t>(result.vertices.size());
                auto vertex=source.vertices[original];
                vertex.uv.x+=1.0f;
                result.vertices.push_back(vertex);
            }
            result.indices[i+corner]=duplicate;
        }
        // Longitude is undefined at a pole. Give each incident triangle its
        // neighboring longitudes, rather than stretch half the texture over a
        // tiny pole cap. The source UV remains unchanged for the exporter.
        for (std::size_t corner=0;corner<3;++corner) {
            const auto original=index[corner];
            const float v=source.vertices[original].uv.y;
            if (v>0.001f && v<0.999f) continue;
            if (result.vertices.size()>=std::numeric_limits<std::uint32_t>::max())
                throw std::overflow_error("rock pole vertex count exceeds uint32");
            auto vertex=source.vertices[original];
            vertex.uv.x=0.5f*(result.vertices[result.indices[i+(corner+1)%3]].uv.x+
                              result.vertices[result.indices[i+(corner+2)%3]].uv.x);
            result.indices[i+corner]=static_cast<std::uint32_t>(result.vertices.size());
            result.vertices.push_back(vertex);
        }
    }
    return result;
}

// Longitude increases around Y. Project its derivative onto the displaced
// surface normal before mGFX reconstructs the bitangent as cross(N,T).
inline epi_sculpt::forest_opus::V3 rockTangent(const epi_sculpt::forest_opus::OpusVertex& v) {
    using namespace epi_sculpt::forest_opus;
    constexpr float tau=6.2831853071795864769f;
    const float angle=(v.uv.x-0.5f)*tau;
    const V3 longitude{-std::sin(angle),0.0f,std::cos(angle)};
    const V3 fallback=normalize(cross(v.n, V3{0,1,0}), {1,0,0});
    return normalize(longitude-v.n*dot(v.n,longitude), fallback);
}
} // namespace nature_example
