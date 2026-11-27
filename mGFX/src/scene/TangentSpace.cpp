#include "mgfx/scene/TangentSpace.h"

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <sstream>
#include <utility>
#include <vector>

#include <glm/geometric.hpp>

#include <mikktspace.h>

#include "mgfx/math/TriangleShape.h"

namespace mgfx::scene {
namespace {

constexpr float kLengthSquaredEpsilon = 1.0e-12f;

bool finite(float value) noexcept {
    return std::isfinite(value);
}

bool finite(const math::vec2& value) noexcept {
    return finite(value.x) && finite(value.y);
}

bool finite(const math::vec3& value) noexcept {
    return finite(value.x) && finite(value.y) && finite(value.z);
}

float lengthSquared(const math::vec3& value) noexcept {
    return glm::dot(value, value);
}

struct CornerTangent {
    math::vec3 tangent{0.0f};
    float sign = 1.0f;
    bool written = false;
    bool arbitrary = false;  // fallback frame carries no surface information
};

struct MikkAdapter {
    const MeshData* mesh = nullptr;
    std::vector<CornerTangent>* corners = nullptr;
};

const MikkAdapter& adapter(const SMikkTSpaceContext* context) {
    return *static_cast<const MikkAdapter*>(context->m_pUserData);
}

std::size_t cornerOffset(int face, int corner) {
    return static_cast<std::size_t>(face) * 3u +
           static_cast<std::size_t>(corner);
}

std::uint32_t sourceIndex(const MikkAdapter& data, int face, int corner) {
    return data.mesh->indices[cornerOffset(face, corner)];
}

int getNumFaces(const SMikkTSpaceContext* context) {
    const auto& data = adapter(context);
    const std::size_t count = data.mesh->indices.size() / 3u;
    if (count > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return 0;
    }
    return static_cast<int>(count);
}

int getNumVerticesOfFace(const SMikkTSpaceContext*, int) {
    return 3;
}

void getPosition(const SMikkTSpaceContext* context,
                 float out[3],
                 int face,
                 int corner) {
    const auto& data = adapter(context);
    const auto& p = data.mesh->vertices[sourceIndex(data, face, corner)].position;
    out[0] = p.x;
    out[1] = p.y;
    out[2] = p.z;
}

void getNormal(const SMikkTSpaceContext* context,
               float out[3],
               int face,
               int corner) {
    const auto& data = adapter(context);
    const auto& n = data.mesh->vertices[sourceIndex(data, face, corner)].normal;
    out[0] = n.x;
    out[1] = n.y;
    out[2] = n.z;
}

void getTexCoord(const SMikkTSpaceContext* context,
                 float out[2],
                 int face,
                 int corner) {
    const auto& data = adapter(context);
    const auto& uv = data.mesh->vertices[sourceIndex(data, face, corner)].uv;
    out[0] = uv.x;
    out[1] = uv.y;
}

void setTangent(const SMikkTSpaceContext* context,
                const float tangent[3],
                float sign,
                int face,
                int corner) {
    const auto& data = adapter(context);
    auto& out = (*data.corners)[cornerOffset(face, corner)];
    out.tangent = math::vec3(tangent[0], tangent[1], tangent[2]);
    out.sign = sign < 0.0f ? -1.0f : 1.0f;
    out.written = true;
}

MikkTangentPreparationReport reject(std::string diagnostic,
                                    const MeshData& mesh) {
    MikkTangentPreparationReport report;
    report.sourceVertices = mesh.vertices.size();
    report.outputVertices = mesh.vertices.size();
    report.triangleCount = mesh.indices.size() / 3u;
    report.diagnostic = std::move(diagnostic);
    return report;
}

bool validateInput(const MeshData& mesh, std::string& diagnostic) {
    if (mesh.vertices.empty()) {
        diagnostic = "mesh has no vertices";
        return false;
    }
    if (mesh.indices.empty() || (mesh.indices.size() % 3u) != 0u) {
        diagnostic = "MikkTSpace requires a non-empty triangle index list";
        return false;
    }
    if (mesh.indices.size() / 3u >
        static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        diagnostic = "mesh has too many triangles for the MikkTSpace callback ABI";
        return false;
    }

    bool haveUsableTriangle = false;
    for (std::size_t i = 0; i < mesh.indices.size(); i += 3u) {
        const std::uint32_t ia = mesh.indices[i + 0u];
        const std::uint32_t ib = mesh.indices[i + 1u];
        const std::uint32_t ic = mesh.indices[i + 2u];
        if (ia >= mesh.vertices.size() || ib >= mesh.vertices.size() ||
            ic >= mesh.vertices.size()) {
            std::ostringstream message;
            message << "triangle " << (i / 3u) << " references an out-of-range vertex";
            diagnostic = message.str();
            return false;
        }

        const Vertex* vertices[3] = {
            &mesh.vertices[ia], &mesh.vertices[ib], &mesh.vertices[ic]
        };
        for (const Vertex* vertex : vertices) {
            if (!finite(vertex->position) || !finite(vertex->normal) ||
                !finite(vertex->uv)) {
                diagnostic = "referenced vertex contains non-finite position/normal/UV0";
                return false;
            }
            if (lengthSquared(vertex->normal) <= kLengthSquaredEpsilon) {
                diagnostic = "referenced vertex has a zero-length normal";
                return false;
            }
        }

        if (!math::isSliver(vertices[0]->position, vertices[1]->position,
                            vertices[2]->position) &&
            !math::isUvCollapsed(vertices[0]->uv, vertices[1]->uv, vertices[2]->uv)) {
            haveUsableTriangle = true;
        }
    }

    if (!haveUsableTriangle) {
        diagnostic = "mesh has no non-degenerate geometry/UV triangle for tangent generation";
        return false;
    }
    return true;
}

struct TangentKey {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t z = 0;
    std::int8_t sign = 1;

    friend bool operator==(const TangentKey&, const TangentKey&) = default;
};

TangentKey tangentKey(const CornerTangent& tangent) {
    const auto canonical = [](float value) {
        // Canonicalize signed zero only. Otherwise retain the exact reference
        // output bits so two distinct per-corner tangent frames are never
        // accidentally averaged back onto one indexed vertex.
        return value == 0.0f ? 0.0f : value;
    };
    return {
        .x = std::bit_cast<std::uint32_t>(canonical(tangent.tangent.x)),
        .y = std::bit_cast<std::uint32_t>(canonical(tangent.tangent.y)),
        .z = std::bit_cast<std::uint32_t>(canonical(tangent.tangent.z)),
        .sign = static_cast<std::int8_t>(tangent.sign < 0.0f ? -1 : 1),
    };
}

struct IndexedTangent {
    TangentKey key{};
    std::uint32_t vertexIndex = 0;
};

// Frame for one face corner that MikkTSpace left empty.
//
// Face tangent from the UV Jacobian: with edges e1 = p1 - p0, e2 = p2 - p0 and
// UV deltas d1, d2, the surface derivative along U solves
//     [e1 e2] = [T B] * [[d1.x d2.x], [d1.y d2.y]]
//  => T = (e1 * d2.y - e2 * d1.y) / det,   det = d1.x*d2.y - d1.y*d2.x.
// Gram-Schmidt against the corner normal n (t = T - n (n.T)) gives exactly the
// single-face contribution Mikk would have averaged. The handedness follows
// Mikk's convention: +1 when the face's UV orientation is preserved (det > 0).
// Without a usable face tangent (sliver, collapsed chart, or T parallel to n)
// any direction perpendicular to n is equally valid; a deterministic one keeps
// the output bit-reproducible.
CornerTangent fallbackCornerTangent(const MeshData& mesh, std::size_t corner) {
    const std::size_t first = corner - (corner % 3u);
    const Vertex& a = mesh.vertices[mesh.indices[first + 0u]];
    const Vertex& b = mesh.vertices[mesh.indices[first + 1u]];
    const Vertex& c = mesh.vertices[mesh.indices[first + 2u]];
    const math::vec3 n = glm::normalize(mesh.vertices[mesh.indices[corner]].normal);

    CornerTangent out;
    out.written = true;
    if (!math::isSliver(a.position, b.position, c.position) &&
        !math::isUvCollapsed(a.uv, b.uv, c.uv)) {
        const math::vec3 e1 = b.position - a.position;
        const math::vec3 e2 = c.position - a.position;
        const math::vec2 d1 = b.uv - a.uv;
        const math::vec2 d2 = c.uv - a.uv;
        const float det = math::doubleArea(a.uv, b.uv, c.uv);
        const math::vec3 faceTangent = (e1 * d2.y - e2 * d1.y) / det;
        const math::vec3 t = faceTangent - n * glm::dot(n, faceTangent);
        // Relative test: the projection must keep a meaningful share of T.
        if (finite(t) && lengthSquared(t) > 1.0e-6f * lengthSquared(faceTangent)) {
            out.tangent = glm::normalize(t);
            out.sign = det > 0.0f ? 1.0f : -1.0f;
            return out;
        }
    }
    out.tangent = math::anyPerpendicular(n);
    out.sign = 1.0f;
    out.arbitrary = true;
    return out;
}

}  // namespace

MikkTangentPreparationReport prepareMikkTangents(
    MeshData& mesh,
    const MikkTangentPreparationLimits& limits) {
    std::string diagnostic;
    if (!validateInput(mesh, diagnostic)) {
        return reject(std::move(diagnostic), mesh);
    }

    const std::size_t cornerCount = mesh.indices.size();
    std::vector<CornerTangent> corners(cornerCount);
    MikkAdapter data{.mesh = &mesh, .corners = &corners};

    SMikkTSpaceInterface interface{};
    interface.m_getNumFaces = &getNumFaces;
    interface.m_getNumVerticesOfFace = &getNumVerticesOfFace;
    interface.m_getPosition = &getPosition;
    interface.m_getNormal = &getNormal;
    interface.m_getTexCoord = &getTexCoord;
    interface.m_setTSpaceBasic = &setTangent;

    SMikkTSpaceContext context{};
    context.m_pInterface = &interface;
    context.m_pUserData = &data;

    if (genTangSpaceDefault(&context) == 0) {
        return reject("MikkTSpace rejected the mesh", mesh);
    }

    // ─── Validate every corner; repair only where Mikk's average is empty ──
    // MikkTSpace builds each corner frame as an angle-weighted average of the
    // face tangents around a welded vertex, measuring the corner angle AFTER
    // projecting the two edges into the plane perpendicular to the vertex
    // normal. That average is legitimately empty (zero vector) when
    //   * the triangle is a sliver or its UV chart collapsed (no face tangent);
    //   * the shading normal is perpendicular to the face — seen from the
    //     normal the triangle is edge-on, both projected edges are collinear
    //     and the angle weight is 0 (hard-edged / flat-shaded imports).
    // Such corners get the per-face frame directly (see fallbackCornerTangent);
    // that frame is exactly defined by the face's own UV Jacobian. Only frames
    // with NO surface information (anyPerpendicular) are arbitrary, and those
    // are bounded: if many corners need one, the UVs/normals do not describe
    // the geometry and the mesh is rejected (fail-closed quality gate).
    std::size_t fallbackCorners = 0;
    std::size_t arbitraryCorners = 0;
    for (std::size_t i = 0; i < corners.size(); ++i) {
        auto& tangent = corners[i];
        if (tangent.written && finite(tangent.tangent) &&
            lengthSquared(tangent.tangent) > kLengthSquaredEpsilon &&
            finite(tangent.sign)) {
            continue;
        }
        tangent = fallbackCornerTangent(mesh, i);
        ++fallbackCorners;
        if (tangent.arbitrary) ++arbitraryCorners;
    }
    const double arbitraryFraction =
        static_cast<double>(arbitraryCorners) / static_cast<double>(corners.size());
    if (arbitraryFraction > limits.maxArbitraryCornerFraction) {
        std::ostringstream message;
        message << arbitraryCorners << " of " << corners.size()
                << " corner(s) have no derivable tangent (fraction " << arbitraryFraction
                << " > admitted " << limits.maxArbitraryCornerFraction
                << "); UV0/normals do not describe the surface";
        return reject(message.str(), mesh);
    }

    // MikkTSpace output is intentionally per face corner. Start with the source
    // vertex array to preserve source indices where possible; duplicate only
    // when one indexed source vertex receives distinct tangent frames.
    std::vector<Vertex> outputVertices = mesh.vertices;
    std::vector<std::uint32_t> outputIndices(mesh.indices.size());
    std::vector<std::vector<IndexedTangent>> assignments(mesh.vertices.size());

    for (std::size_t cornerIndex = 0; cornerIndex < corners.size(); ++cornerIndex) {
        const std::uint32_t originalIndex = mesh.indices[cornerIndex];
        const CornerTangent& tangent = corners[cornerIndex];
        const TangentKey key = tangentKey(tangent);
        auto& candidates = assignments[originalIndex];

        std::uint32_t resolvedIndex = std::numeric_limits<std::uint32_t>::max();
        for (const auto& candidate : candidates) {
            if (candidate.key == key) {
                resolvedIndex = candidate.vertexIndex;
                break;
            }
        }

        if (resolvedIndex == std::numeric_limits<std::uint32_t>::max()) {
            const math::vec4 packed(
                tangent.tangent,
                tangent.sign < 0.0f ? -1.0f : 1.0f);
            if (candidates.empty()) {
                outputVertices[originalIndex].tangent = packed;
                resolvedIndex = originalIndex;
            } else {
                const std::size_t splitCount =
                    outputVertices.size() - mesh.vertices.size();
                if (splitCount >= limits.maxAdditionalVertices) {
                    std::ostringstream message;
                    message << "tangent seam splitting exceeds the admitted "
                            << limits.maxAdditionalVertices
                            << " additional vertex limit";
                    return reject(message.str(), mesh);
                }
                if (outputVertices.size() >=
                    static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) {
                    return reject("tangent seam splitting exceeds 32-bit vertex indexing", mesh);
                }
                Vertex duplicate = mesh.vertices[originalIndex];
                duplicate.tangent = packed;
                resolvedIndex = static_cast<std::uint32_t>(outputVertices.size());
                outputVertices.push_back(std::move(duplicate));
            }
            candidates.push_back({.key = key, .vertexIndex = resolvedIndex});
        }
        outputIndices[cornerIndex] = resolvedIndex;
    }

    MikkTangentPreparationReport report;
    report.success = true;
    report.triangleCount = mesh.indices.size() / 3u;
    report.generatedCorners = corners.size();
    report.fallbackCorners = fallbackCorners;
    report.arbitraryCorners = arbitraryCorners;
    report.sourceVertices = mesh.vertices.size();
    report.outputVertices = outputVertices.size();
    report.splitVertices = outputVertices.size() - mesh.vertices.size();

    mesh.vertices = std::move(outputVertices);
    mesh.indices = std::move(outputIndices);
    mesh.preparedHasMikkTangents = true;
    return report;
}

}  // namespace mgfx::scene
