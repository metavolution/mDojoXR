#pragma once

// D2a: virtual mass properties of a COMPLETED D1a complementary shell pair.
// The source shell is the mass authority. One caller-supplied, fictional total
// mass determines a uniform density; no imported material density is guessed.
// Moments come from signed tetrahedral volume integrals over closed triangle
// meshes, then are shifted to each half's own centroid. This is immutable,
// on-demand CPU preparation, not live debris or a real physical cut.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstddef>
#include <limits>

#include <glm/glm.hpp>

#include "gameplay/combat/MeleeShellPlaneSplit.h"

namespace mdojo {

struct MeleeFragmentMassPolicy {
    static constexpr double kMinimumVirtualTotalMassKg = 0.001;
    static constexpr double kMaximumVirtualTotalMassKg = 100.0;
    static constexpr double kMinimumVolumeM3 = 1.0e-8;
    static constexpr double kMinimumPrincipalMomentKgM2 = 1.0e-12;
    static constexpr double kRelativeConservationTolerance = 2.0e-5;
};

enum class MeleeFragmentMassStatus : std::uint8_t {
    Unavailable, InvalidMass, InvalidGeometry, InvalidInertia,
    ConservationMismatch, CoherentVirtualPair
};

struct MeleeFragmentMassProperties {
    double volumeM3 = 0.0;
    double massKg = 0.0;
    glm::dvec3 centroidLocalM{0.0};
    glm::dmat3 inertiaAtCentroidLocalKgM2{0.0};
};

struct MeleeFragmentMassPair {
    MeleeFragmentMassStatus status = MeleeFragmentMassStatus::Unavailable;
    MeleeFragmentMassProperties source{}, positive{}, negative{};
    double virtualDensityKgPerM3 = 0.0;
    // Derived verbatim from one completed D1a product; separate mass and
    // geometry values from different candidates cannot be combined later.
    std::uint64_t sourceActorLifetime = 0, sourceAttackId = 0;
    glm::dvec3 sourcePlanePointLocal{0.0};
    glm::dvec3 sourcePlaneNormalLocal{0.0};

    [[nodiscard]] bool complete() const noexcept {
        return status == MeleeFragmentMassStatus::CoherentVirtualPair;
    }
};

namespace melee_fragment_mass_detail {

[[nodiscard]] inline bool finiteMatrix(const glm::dmat3& matrix) noexcept {
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r)
            if (!std::isfinite(matrix[c][r])) return false;
    return true;
}

[[nodiscard]] inline double maxAbsMatrix(const glm::dmat3& m) noexcept {
    double maxValue = 0.0;
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r)
            maxValue = std::max(maxValue, std::abs(m[c][r]));
    return maxValue;
}

[[nodiscard]] inline glm::dmat3 outer(const glm::dvec3& a,
                                       const glm::dvec3& b) noexcept {
    glm::dmat3 m(0.0);
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r)
            m[c][r] = a[r] * b[c];
    return m;
}

[[nodiscard]] inline bool positiveInertia(const glm::dmat3& I) noexcept {
    if (!finiteMatrix(I)) return false;
    const double a = I[0][0], b = I[1][1], c = I[2][2];
    const double scale = std::max({a, b, c});
    if (!std::isfinite(scale) || scale <= MeleeFragmentMassPolicy::kMinimumPrincipalMomentKgM2)
        return false;
    // Inertia tensors are symmetric. Check actual symmetry and the normalized
    // Sylvester principal minors; this catches near-degenerate/sliver halves.
    const double tol = 1.0e-8 * scale;
    if (std::abs(I[0][1] - I[1][0]) > tol ||
        std::abs(I[0][2] - I[2][0]) > tol ||
        std::abs(I[1][2] - I[2][1]) > tol) return false;
    const auto J = I / scale;
    return a > MeleeFragmentMassPolicy::kMinimumPrincipalMomentKgM2 &&
           b > MeleeFragmentMassPolicy::kMinimumPrincipalMomentKgM2 &&
           c > MeleeFragmentMassPolicy::kMinimumPrincipalMomentKgM2 &&
           J[0][0] * J[1][1] - J[1][0] * J[0][1] > 1.0e-12 &&
           glm::determinant(J) > 1.0e-12;
}

// Integrals of tetrahedra (reference, a, b, c). For each tetrahedron:
// V=det(a,b,c)/6, first moment=V*(a+b+c)/4, and
// second moment=V/20*((a+b+c)(a+b+c)^T + aa^T+bb^T+cc^T).
// The vertex-mean reference reduces cancellation for translated meshes.
[[nodiscard]] inline bool integrate(const MeleeShellHalfMesh& mesh,
                                     double density,
                                     MeleeFragmentMassProperties& out) noexcept {
    if (mesh.vertexCount < 4 || mesh.vertexCount > mesh.vertices.size() ||
        mesh.faceCount < 4 || mesh.faceCount > mesh.faces.size() ||
        !std::isfinite(density) || density <= 0.0) return false;
    glm::dvec3 reference(0.0);
    for (std::size_t i = 0; i < mesh.vertexCount; ++i) {
        if (!finiteMeleeVector(mesh.vertices[i])) return false;
        reference += mesh.vertices[i];
    }
    reference /= double(mesh.vertexCount);

    double volume = 0.0;
    glm::dvec3 first(0.0);
    glm::dmat3 second(0.0);
    for (std::size_t i = 0; i < mesh.faceCount; ++i) {
        const auto& f = mesh.faces[i];
        if (f[0] >= mesh.vertexCount || f[1] >= mesh.vertexCount ||
            f[2] >= mesh.vertexCount) return false;
        const auto a = mesh.vertices[f[0]] - reference;
        const auto b = mesh.vertices[f[1]] - reference;
        const auto c = mesh.vertices[f[2]] - reference;
        const double signedV = glm::dot(a, glm::cross(b, c)) / 6.0;
        if (!std::isfinite(signedV)) return false;
        volume += signedV;
        const auto sum = a + b + c;
        first += signedV * (sum / 4.0);
        second += signedV / 20.0 *
            (outer(sum, sum) + outer(a, a) + outer(b, b) + outer(c, c));
    }
    if (!std::isfinite(volume) || volume < MeleeFragmentMassPolicy::kMinimumVolumeM3 ||
        !finiteMeleeVector(first) || !finiteMatrix(second)) return false;
    const glm::dvec3 centerOffset = first / volume;
    const glm::dmat3 centered = second - volume * outer(centerOffset, centerOffset);
    const glm::dmat3 inertia = density *
        (glm::dmat3(centered[0][0] + centered[1][1] + centered[2][2]) - centered);
    if (!finiteMeleeVector(centerOffset) || !positiveInertia(inertia)) return false;
    out.volumeM3 = volume;
    out.massKg = volume * density;
    out.centroidLocalM = reference + centerOffset;
    out.inertiaAtCentroidLocalKgM2 = inertia;
    return std::isfinite(out.massKg) && finiteMeleeVector(out.centroidLocalM);
}

[[nodiscard]] inline MeleeShellHalfMesh canonicalShellMesh() noexcept {
    MeleeShellHalfMesh mesh;
    for (const auto& v : kMeleeShellSolid.vertices)
        mesh.vertices[mesh.vertexCount++] = v;
    for (const auto& face : kMeleeShellSolid.faces)
        mesh.faces[mesh.faceCount++] = face;
    return mesh;
}

[[nodiscard]] inline glm::dmat3 parallelAxis(const MeleeFragmentMassProperties& half,
                                              const glm::dvec3& aboutLocal) noexcept {
    const glm::dvec3 d = half.centroidLocalM - aboutLocal;
    const double squared = glm::dot(d, d);
    return half.inertiaAtCentroidLocalKgM2 + half.massKg *
        (glm::dmat3(squared) - outer(d, d));
}

} // namespace melee_fragment_mass_detail

// The payload is deliberately just shell-only *research* geometry. The six
// independent spinning knives are NOT included in either this mass or the
// split; before live severance their mass and ownership must be modeled too.
[[nodiscard]] inline MeleeFragmentMassPair prepareMeleeFragmentMassPair(
    const MeleeShellSplitPreview& split, double virtualSourceMassKg) noexcept {
    using namespace melee_fragment_mass_detail;
    MeleeFragmentMassPair out;
    if (!split.complete()) return out;
    out.status = MeleeFragmentMassStatus::InvalidGeometry;
    if (split.sourceActorLifetime == 0 || split.sourceAttackId == 0 ||
        !finiteMeleeVector(split.sourcePlanePointLocal) ||
        !finiteMeleeVector(split.sourcePlaneNormalLocal)) return out;
    out.status = MeleeFragmentMassStatus::InvalidMass;
    if (!std::isfinite(virtualSourceMassKg) ||
        virtualSourceMassKg < MeleeFragmentMassPolicy::kMinimumVirtualTotalMassKg ||
        virtualSourceMassKg > MeleeFragmentMassPolicy::kMaximumVirtualTotalMassKg)
        return out;
    out.status = MeleeFragmentMassStatus::InvalidGeometry;
    const auto sourceMesh = canonicalShellMesh();
    const double canonicalVolume = melee_shell_split_detail::originalSignedVolume();
    if (!std::isfinite(canonicalVolume) ||
        canonicalVolume <= MeleeFragmentMassPolicy::kMinimumVolumeM3) return out;
    const double density = virtualSourceMassKg / canonicalVolume;
    if (!integrate(sourceMesh, density, out.source) ||
        !integrate(split.positive, density, out.positive) ||
        !integrate(split.negative, density, out.negative)) {
        out.status = MeleeFragmentMassStatus::InvalidInertia;
        return out;
    }
    out.status = MeleeFragmentMassStatus::ConservationMismatch;
    const double massTol = virtualSourceMassKg *
        MeleeFragmentMassPolicy::kRelativeConservationTolerance;
    const auto combinedMoment = out.positive.massKg * out.positive.centroidLocalM +
                                out.negative.massKg * out.negative.centroidLocalM;
    const auto sourceMoment = out.source.massKg * out.source.centroidLocalM;
    const auto combinedInertia = parallelAxis(out.positive, out.source.centroidLocalM) +
                                 parallelAxis(out.negative, out.source.centroidLocalM);
    const double inertiaScale = std::max(1.0e-8,
        maxAbsMatrix(out.source.inertiaAtCentroidLocalKgM2));
    if (std::abs(out.source.massKg - virtualSourceMassKg) > massTol ||
        std::abs(out.positive.massKg + out.negative.massKg - virtualSourceMassKg) > massTol ||
        glm::length(combinedMoment - sourceMoment) > massTol * 0.5 ||
        maxAbsMatrix(combinedInertia - out.source.inertiaAtCentroidLocalKgM2) >
            inertiaScale * MeleeFragmentMassPolicy::kRelativeConservationTolerance)
        return out;
    out.virtualDensityKgPerM3 = density;
    out.sourceActorLifetime = split.sourceActorLifetime;
    out.sourceAttackId = split.sourceAttackId;
    out.sourcePlanePointLocal = split.sourcePlanePointLocal;
    out.sourcePlaneNormalLocal = split.sourcePlaneNormalLocal;
    out.status = MeleeFragmentMassStatus::CoherentVirtualPair;
    return out;
}

} // namespace mdojo
