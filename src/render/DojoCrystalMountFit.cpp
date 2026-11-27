#include "render/DojoCrystalMountFit.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <stdexcept>
#include <unordered_map>

#include "render/DojoDecorationGeometry.h"

namespace mdojo {
namespace {
using glm::dvec3;
using glm::dvec4;
using glm::dmat4;

bool finite(const dvec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

struct MountFrame {
    dvec3 position, right, up, back;
    dvec3 min{std::numeric_limits<double>::infinity()};
    dvec3 max{-std::numeric_limits<double>::infinity()};
};
} // namespace

const char* dojoCrystalFitStatusName(DojoCrystalFitStatus status) noexcept {
    switch (status) {
        case DojoCrystalFitStatus::Fits: return "fits";
        case DojoCrystalFitStatus::OutsideProfile: return "outside-profile";
        case DojoCrystalFitStatus::TooWide: return "too-wide";
        case DojoCrystalFitStatus::TooTall: return "too-tall";
        case DojoCrystalFitStatus::TooDeep: return "too-deep";
        case DojoCrystalFitStatus::ExcessiveEmbedding: return "excessive-embedding";
        case DojoCrystalFitStatus::Buried: return "buried";
    }
    return "invalid";
}

DojoCrystalMountFitResult fitDojoCrystalMounts(
    const mgfx::scene::Scene& source, const style::SourceAnchorDefinition& validatedMounts,
    const mgfx::math::mat4& roomFromScene, const DojoRoomEnvelope& envelope,
    const DojoSceneProfile& profile, const style::CrystalClusterDecorationRequest* request,
    const DojoCrystalFitPolicy& policy) {
    DojoCrystalMountFitResult out;
    try {
        if (validatedMounts.rules.size() > 128 || policy.maxVertexTests == 0 || policy.maxVertexTests > 16'000'000)
            throw std::runtime_error("crystal fit exceeds anchor or vertex-work limits");
        const float positive[] = {policy.mount.clearanceHalfWidth, policy.mount.clearanceHalfHeight,
            policy.mount.clearanceDepth, policy.mount.clearanceGap, policy.maxEmbedding, policy.minVisibleProtrusion};
        for (const auto value : positive)
            if (!std::isfinite(value) || value <= 0 || value > 100)
                throw std::runtime_error("invalid crystal fit envelope");
        if (policy.minVisibleProtrusion > policy.mount.clearanceDepth || (request && !request->wellFormed()))
            throw std::runtime_error("invalid crystal fit protrusion or generator request");
        const dmat4 placement(roomFromScene);
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                if (!std::isfinite(placement[c][r])) throw std::runtime_error("crystal fit placement must be finite");
        if (placement[0][3] != 0 || placement[1][3] != 0 || placement[2][3] != 0 || placement[3][3] != 1)
            throw std::runtime_error("crystal fit placement must be affine");
        const glm::dmat3 linear(placement);
        const auto gram = glm::transpose(linear) * linear;
        if (!std::isfinite(gram[0][0]) || gram[0][0] <= 0)
            throw std::runtime_error("crystal fit placement must be invertible");
        for (int c = 0; c < 3; ++c)
            for (int r = 0; r < 3; ++r)
                if (std::abs(gram[c][r] - (c == r ? gram[0][0] : 0.0)) > 1e-6 * gram[0][0])
                    throw std::runtime_error("crystal fit requires rigid/uniform room placement");

        auto current = validatedMounts;
        while (!current.rules.empty()) {
            ++out.rounds;
            if (out.rounds > 129) throw std::runtime_error("crystal fit failed to converge");
            const auto resolved = style::resolveSourceAnchors(source, current);
            if (!resolved.report.applied) throw std::runtime_error("crystal fit source frames rejected: " + resolved.report.diagnostic);
            const auto layout = compileDojoDecorationLayout(envelope, profile, resolved.set, roomFromScene, request, false);
            const auto mesh = buildDojoCrystalShardMesh(layout.crystalRadialSides);
            std::vector<MountFrame> frames;
            std::vector<DojoCrystalFitCheck> checks;
            std::unordered_map<std::uint32_t, std::size_t> byId;
            for (const auto& anchor : resolved.set.anchors) {
                if (anchor.semantic != "crystal.mount") throw std::runtime_error("crystal fit requires crystal.mount semantics");
                const auto forward = glm::normalize(dvec3(placement * dvec4(anchor.forward, 0)));
                const auto upRaw = dvec3(placement * dvec4(anchor.up, 0));
                const auto up = glm::normalize(upRaw - forward * glm::dot(upRaw, forward));
                const auto position = dvec3(placement * dvec4(anchor.position, 1));
                const auto right = glm::normalize(glm::cross(forward, up));
                if (!finite(position) || !finite(up) || !finite(forward) || !finite(right))
                    throw std::runtime_error("invalid placed crystal mount frame");
                byId.emplace(anchor.stableId, frames.size());
                frames.push_back({position, right, up, -forward});
                checks.push_back({out.rounds, anchor.stableId, DojoCrystalFitStatus::OutsideProfile});
            }
            for (const auto& shard : layout.crystalPlacements) {
                const auto found = byId.find(shard.anchorId);
                if (found == byId.end()) throw std::runtime_error("generator produced an unknown crystal anchor");
                auto& frame = frames[found->second];
                ++checks[found->second].shards;
                for (const auto index : mesh.indices) {
                    if (out.vertexTests == policy.maxVertexTests) throw std::runtime_error("crystal fit vertex-work budget exhausted");
                    ++out.vertexTests;
                    const auto p = dvec3(dmat4(shard.transform) * dvec4(mesh.vertices.at(index).position, 1));
                    const auto delta = p - frame.position;
                    const dvec3 local(glm::dot(delta, frame.right), glm::dot(delta, frame.up), glm::dot(delta, frame.back));
                    if (!finite(local)) throw std::runtime_error("crystal fit generated non-finite geometry");
                    frame.min = glm::min(frame.min, local); frame.max = glm::max(frame.max, local);
                }
            }
            style::SourceAnchorDefinition retained;
            for (std::size_t i = 0; i < checks.size(); ++i) {
                auto& check = checks[i];
                const auto& frame = frames[i];
                if (check.shards > 0) {
                    check.localMin = mgfx::math::vec3(frame.min); check.localMax = mgfx::math::vec3(frame.max);
                    if (!finite(dvec3(check.localMin)) || !finite(dvec3(check.localMax)))
                        throw std::runtime_error("crystal fit bounds exceed float range");
                    constexpr double tolerance = 1e-6;
                    if (frame.min.x < -policy.mount.clearanceHalfWidth - tolerance || frame.max.x > policy.mount.clearanceHalfWidth + tolerance)
                        check.status = DojoCrystalFitStatus::TooWide;
                    else if (frame.min.z < -policy.mount.clearanceHalfHeight - tolerance || frame.max.z > policy.mount.clearanceHalfHeight + tolerance)
                        check.status = DojoCrystalFitStatus::TooTall;
                    else if (frame.max.y > double(policy.mount.clearanceGap) + policy.mount.clearanceDepth + tolerance)
                        check.status = DojoCrystalFitStatus::TooDeep;
                    else if (frame.min.y < -double(policy.maxEmbedding) - tolerance)
                        check.status = DojoCrystalFitStatus::ExcessiveEmbedding;
                    else if (frame.max.y < double(policy.mount.clearanceGap) + policy.minVisibleProtrusion - tolerance)
                        check.status = DojoCrystalFitStatus::Buried;
                    else check.status = DojoCrystalFitStatus::Fits;
                }
                if (check.status == DojoCrystalFitStatus::Fits) retained.rules.push_back(current.rules[i]);
            }
            out.checks.insert(out.checks.end(), checks.begin(), checks.end());
            if (retained.rules.size() == current.rules.size()) {
                out.definition = std::move(current); out.anchors = resolved.set;
                out.generatorConfigSha256 = layout.generatorConfigSha256;
                out.applied = true;
                return out;
            }
            current = std::move(retained);
        }
        out.applied = true; // A completely rejected layout is a complete empty result.
    } catch (const std::bad_alloc&) { throw; }
      catch (const std::exception& error) {
        out.definition = {}; out.anchors = {}; out.checks.clear();
        out.generatorConfigSha256.clear(); out.diagnostic = error.what();
    }
    return out;
}
} // namespace mdojo
