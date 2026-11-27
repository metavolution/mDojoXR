#pragma once

// Uniform Catmull-Rom or opt-in piecewise-linear 3D centerline with
// parallel-transport frames and monotone
// polyline arc-length parameterization. Optional adaptive sampling bounds the
// cubic centerline-to-chord and smooth radius interpolation deviation; lengths
// remain numerical approximations. This is not a swept-surface curvature bound.
//
// Used by `TubeSweeper` (L2 bonsai trunks/branches, bamboo culms, creeping roots,
// 3D energy conduits) and `LivingMaterialCompiler` (L3 normalized arc-length
// `uv.y = s_hat` for traveling soliton waves).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <stdexcept>

#include "mgfx/math/Types.h"

namespace mgfx::procedural2B::math2B {

enum class SplineCenterlineMode : std::uint8_t { CatmullRom, Polyline };

struct BishopFrameSample {
    math::vec3 position{0.0f};
    math::vec3 tangent{0.0f, 1.0f, 0.0f};
    math::vec3 normal{1.0f, 0.0f, 0.0f};
    math::vec3 binormal{0.0f, 0.0f, 1.0f};
    float radius = 0.05f;
    float arcLength = 0.0f;
    float normalizedArcLength = 0.0f; // in [0, 1]
};

class ParallelTransportSpline {
public:
    struct ControlPoint {
        math::vec3 position{0.0f};
        float radius = 0.05f;
    };

    ParallelTransportSpline() = default;

    explicit ParallelTransportSpline(std::vector<ControlPoint> points,
                                     std::uint32_t subdivisionsPerSegment = 6u,
                                     math::vec3 preferredUp = {0.0f, 0.0f, 1.0f},
                                     float maxChordError = 0.0f,
                                     std::size_t maxAdaptiveSamples = 4096,
                                     SplineCenterlineMode centerline = SplineCenterlineMode::CatmullRom) {
        build(std::move(points), subdivisionsPerSegment, preferredUp, maxChordError, maxAdaptiveSamples, centerline);
    }

    void build(std::vector<ControlPoint> points,
               std::uint32_t subdivisionsPerSegment = 6u,
               math::vec3 preferredUp = {0.0f, 0.0f, 1.0f},
               float maxChordError = 0.0f, std::size_t maxAdaptiveSamples = 4096,
               SplineCenterlineMode centerline = SplineCenterlineMode::CatmullRom) {
        m_samples.clear();
        m_totalLength = 0.0f;
        if ((centerline != SplineCenterlineMode::CatmullRom && centerline != SplineCenterlineMode::Polyline) ||
            (centerline == SplineCenterlineMode::Polyline && maxChordError > 0.0f))
            throw std::invalid_argument("unsupported spline centerline mode or adaptive polyline");
        if (!std::isfinite(maxChordError) || maxChordError < 0 ||
            (maxChordError > 0 && (maxAdaptiveSamples < 2 || maxAdaptiveSamples > 65536 || points.size() > maxAdaptiveSamples)))
            throw std::invalid_argument("invalid adaptive spline limits");
        if (maxChordError > 0 || centerline == SplineCenterlineMode::Polyline) {
            for (const auto& p : points)
                if (!std::isfinite(p.position.x) || !std::isfinite(p.position.y) || !std::isfinite(p.position.z) ||
                    !std::isfinite(p.radius) || p.radius <= 0)
                    throw std::invalid_argument("invalid spline control point");
        }
        if (points.size() < 2u) return;

        // Deduplicate coincident adjacent control points.
        std::size_t cleanCount = 1u;
        for (std::size_t i = 1u; i < points.size(); ++i) {
            if (glm::length(points[i].position - points[cleanCount - 1u].position) > 1.0e-5f) {
                if (cleanCount != i) points[cleanCount] = points[i];
                ++cleanCount;
            }
        }
        points.resize(cleanCount);
        const auto& clean = points;
        if (clean.size() < 2u) return;

        const std::uint32_t subs = std::clamp(subdivisionsPerSegment, 1u, 32u);
        const std::size_t segCount = clean.size() - 1u;
        m_samples.reserve(maxChordError > 0 ? std::min(maxAdaptiveSamples, segCount * subs + 1u) : segCount * subs + 1u);

        auto getPt = [&](std::int64_t idx) -> const ControlPoint& {
            if (idx <= 0) return clean.front();
            if (static_cast<std::size_t>(idx) >= clean.size()) return clean.back();
            return clean[static_cast<std::size_t>(idx)];
        };

        for (std::size_t seg = 0; seg < segCount; ++seg) {
            const auto& p0 = getPt(static_cast<std::int64_t>(seg) - 1);
            const auto& p1 = getPt(static_cast<std::int64_t>(seg));
            const auto& p2 = getPt(static_cast<std::int64_t>(seg) + 1);
            const auto& p3 = getPt(static_cast<std::int64_t>(seg) + 2);

            if (maxChordError > 0.0f) {
                // A Bezier curve lies inside its control hull. Bounding both
                // inner controls against the endpoint segment bounds chord error.
                struct Cubic { glm::dvec3 a, b, c, d; double lo, hi; unsigned depth; };
                const glm::dvec3 a(p1.position), d(p2.position);
                const glm::dvec3 b = clean.size() == 2 ? a + (d-a)/3.0 : a + (glm::dvec3(p2.position)-glm::dvec3(p0.position))/6.0;
                const glm::dvec3 c = clean.size() == 2 ? d - (d-a)/3.0 : d - (glm::dvec3(p3.position)-glm::dvec3(p1.position))/6.0;
                constexpr unsigned kMaxAdaptiveDepth = 16u;
                // Depth-first LIFO traversal retains at most one sibling per
                // level plus the current cubic; depth 16 cannot split further.
                std::array<Cubic, kMaxAdaptiveDepth + 1u> pending;
                std::size_t pendingCount = 1u;
                pending[0] = {a,b,c,d,0,1,0};
                auto emit = [&](const glm::dvec3& pos, double t) {
                    if (m_samples.size() >= maxAdaptiveSamples)
                        throw std::length_error("adaptive spline sample allowance exhausted");
                    BishopFrameSample sample;
                    sample.position = math::vec3(pos);
                    if (!std::isfinite(sample.position.x) || !std::isfinite(sample.position.y) || !std::isfinite(sample.position.z))
                        throw std::invalid_argument("adaptive spline exceeds float position range");
                    const double smooth = t*t*(3.0-2.0*t);
                    sample.radius = static_cast<float>((1.0-smooth)*p1.radius + smooth*p2.radius);
                    m_samples.push_back(sample);
                };
                if (seg == 0) emit(a, 0);
                while (pendingCount != 0u) {
                    const auto q = pending[--pendingCount];
                    const auto axis = q.d-q.a;
                    const double len2 = glm::dot(axis,axis);
                    const auto distance = [&](const glm::dvec3& p) {
                        const double u = len2 > 1e-24 ? std::clamp(glm::dot(p-q.a,axis)/len2,0.0,1.0) : 0.0;
                        return glm::length(p-(q.a+u*axis));
                    };
                    // A straight centerline can still have a curved taper.
                    // Restrict the smoothstep radius cubic to this parameter
                    // interval using endpoint derivatives, then bound its
                    // deviation from linear ring-radius interpolation by its
                    // inner Bezier controls. Otherwise a straight trunk would
                    // collapse to two rings regardless of its radius profile.
                    const double radiusDelta = static_cast<double>(p2.radius) - p1.radius;
                    const auto radiusAt = [&](double t) {
                        return p1.radius + radiusDelta * t*t*(3.0-2.0*t);
                    };
                    const double r0 = radiusAt(q.lo), r3 = radiusAt(q.hi);
                    const double interval = q.hi - q.lo;
                    const double r1 = r0 + interval * radiusDelta * 2.0*q.lo*(1.0-q.lo);
                    const double r2 = r3 - interval * radiusDelta * 2.0*q.hi*(1.0-q.hi);
                    const double radiusError = std::max(std::abs(r1-(2.0*r0+r3)/3.0),
                                                        std::abs(r2-(r0+2.0*r3)/3.0));
                    const double error = std::max(distance(q.b),distance(q.c)) + radiusError;
                    if (!std::isfinite(error)) throw std::invalid_argument("non-finite spline hull");
                    if (error <= maxChordError) { emit(q.d,q.hi); continue; }
                    if (q.depth >= kMaxAdaptiveDepth) throw std::length_error("adaptive spline depth allowance exhausted");
                    const auto ab=(q.a+q.b)*0.5, bc=(q.b+q.c)*0.5, cd=(q.c+q.d)*0.5;
                    const auto abc=(ab+bc)*0.5, bcd=(bc+cd)*0.5, mid=(abc+bcd)*0.5;
                    const double tm=(q.lo+q.hi)*0.5;
                    pending[pendingCount++] = {mid,bcd,cd,q.d,tm,q.hi,q.depth+1};
                    pending[pendingCount++] = {q.a,ab,abc,mid,q.lo,tm,q.depth+1};
                }
                continue;
            }

            const std::uint32_t limit = (seg + 1u == segCount) ? subs : (subs - 1u);
            for (std::uint32_t step = 0; step <= limit; ++step) {
                const float t = static_cast<float>(step) / static_cast<float>(subs);
                const float t2 = t * t;
                const float t3 = t2 * t;

                // The opt-in polyline retains each source segment exactly.
                // Both modes retain the existing smoothstep radius profile.
                math::vec3 pos;
                if (clean.size() == 2u || centerline == SplineCenterlineMode::Polyline) {
                    pos = glm::mix(p1.position, p2.position, t);
                } else {
                    pos = 0.5f * ((2.0f * p1.position) +
                                  (-p0.position + p2.position) * t +
                                  (2.0f * p0.position - 5.0f * p1.position + 4.0f * p2.position - p3.position) * t2 +
                                  (-p0.position + 3.0f * p1.position - 3.0f * p2.position + p3.position) * t3);
                }

                // Smoothstep/Catmull radius interpolation:
                const float smoothT = t * t * (3.0f - 2.0f * t);
                const float rad = std::max(1.0e-5f, glm::mix(p1.radius, p2.radius, smoothT));

                BishopFrameSample s{};
                s.position = pos;
                s.radius = rad;
                m_samples.push_back(s);
            }
        }

        if (m_samples.size() < 2u) {
            m_samples.clear();
            return;
        }

        // Compute arc lengths and finite-difference unit tangents:
        m_samples[0].arcLength = 0.0f;
        for (std::size_t i = 0; i < m_samples.size(); ++i) {
            if (i > 0u) {
                m_totalLength += glm::length(m_samples[i].position - m_samples[i - 1u].position);
                m_samples[i].arcLength = m_totalLength;
            }
            math::vec3 rawT;
            if (i == 0u) {
                rawT = m_samples[1u].position - m_samples[0u].position;
            } else if (i + 1u == m_samples.size()) {
                rawT = m_samples[i].position - m_samples[i - 1u].position;
            } else {
                rawT = m_samples[i + 1u].position - m_samples[i - 1u].position;
            }
            const float len = glm::length(rawT);
            m_samples[i].tangent = (len > 1.0e-7f)
                ? (rawT / len)
                : ((i > 0u) ? m_samples[i - 1u].tangent : math::vec3(0.0f, 1.0f, 0.0f));
        }

        const float invLen = (m_totalLength > 1.0e-7f) ? (1.0f / m_totalLength) : 0.0f;
        for (auto& s : m_samples) {
            s.normalizedArcLength = std::clamp(s.arcLength * invLen, 0.0f, 1.0f);
        }

        // Seed initial orthonormal frame (T0, N0, B0):
        const math::vec3 t0 = m_samples[0].tangent;
        math::vec3 ref = preferredUp;
        if (glm::dot(ref, ref) < 1.0e-6f || std::abs(glm::dot(glm::normalize(ref), t0)) > 0.94f) {
            ref = (std::abs(t0.y) < 0.9f) ? math::vec3(0.0f, 1.0f, 0.0f) : math::vec3(1.0f, 0.0f, 0.0f);
        } else {
            ref = glm::normalize(ref);
        }
        m_samples[0].normal = glm::normalize(ref - t0 * glm::dot(t0, ref));
        m_samples[0].binormal = glm::normalize(glm::cross(t0, m_samples[0].normal));

        // Propagate twist-free Bishop frames via minimal rotation (Rodrigues / double reflection):
        for (std::size_t i = 1u; i < m_samples.size(); ++i) {
            const math::vec3 prevT = m_samples[i - 1u].tangent;
            const math::vec3 currT = m_samples[i].tangent;
            const math::vec3 prevN = m_samples[i - 1u].normal;

            const math::vec3 axis = glm::cross(prevT, currT);
            const float sinTheta = glm::length(axis);
            const float cosTheta = std::clamp(glm::dot(prevT, currT), -1.0f, 1.0f);

            math::vec3 nextN = prevN;
            if (sinTheta > 1.0e-6f) {
                const math::vec3 u = axis / sinTheta;
                // Rodrigues minimal rotation from prevT to currT applied to prevN:
                nextN = prevN * cosTheta +
                        glm::cross(u, prevN) * sinTheta +
                        u * (glm::dot(u, prevN) * (1.0f - cosTheta));
            } else if (cosTheta < -0.999f) {
                // 180-degree reversal guard (never happens on C1 splines, handled safely):
                nextN = -prevN;
            }
            // Re-orthogonalize against currT to suppress floating-point drift over long splines:
            nextN = nextN - currT * glm::dot(currT, nextN);
            const float nLen = glm::length(nextN);
            nextN = (nLen > 1.0e-7f) ? (nextN / nLen) : m_samples[i - 1u].normal;

            m_samples[i].normal = nextN;
            m_samples[i].binormal = glm::normalize(glm::cross(currT, nextN));
        }
    }

    [[nodiscard]] bool empty() const noexcept { return m_samples.size() < 2u; }
    [[nodiscard]] float totalLength() const noexcept { return m_totalLength; }
    [[nodiscard]] const std::vector<BishopFrameSample>& samples() const noexcept {
        return m_samples;
    }

    // Interpolation at normalized arc length of the sampled polyline.
    [[nodiscard]] BishopFrameSample sampleNormalized(float u) const noexcept {
        if (m_samples.empty()) return {};
        if (u <= 0.0f || m_samples.size() == 1u) return m_samples.front();
        if (u >= 1.0f) return m_samples.back();

        const float targetS = u * m_totalLength;
        auto it = std::lower_bound(
            m_samples.begin(), m_samples.end(), targetS,
            [](const BishopFrameSample& s, float val) { return s.arcLength < val; });
        if (it == m_samples.begin()) return m_samples.front();
        if (it == m_samples.end()) return m_samples.back();

        const auto& b = *it;
        const auto& a = *(it - 1);
        const float span = b.arcLength - a.arcLength;
        const float t = (span > 1.0e-7f) ? std::clamp((targetS - a.arcLength) / span, 0.0f, 1.0f) : 0.0f;

        BishopFrameSample out{};
        out.position = glm::mix(a.position, b.position, t);
        const auto blendedTangent = glm::mix(a.tangent, b.tangent, t);
        out.tangent = glm::dot(blendedTangent, blendedTangent) > 1.0e-12f
            ? glm::normalize(blendedTangent) : a.tangent;
        math::vec3 n = glm::mix(a.normal, b.normal, t);
        n = n - out.tangent * glm::dot(out.tangent, n);
        if (glm::dot(n, n) <= 1.0e-8f) {
            // The interpolated normals can cancel during a half turn. The
            // previous normal is not necessarily perpendicular to the new
            // tangent, so project it before using a deterministic axis fallback.
            n = a.normal - out.tangent * glm::dot(out.tangent, a.normal);
            if (glm::dot(n, n) <= 1.0e-8f) {
                const math::vec3 axis = std::abs(out.tangent.y) < 0.9f
                    ? math::vec3(0, 1, 0) : math::vec3(1, 0, 0);
                n = axis - out.tangent * glm::dot(out.tangent, axis);
            }
        }
        out.normal = glm::normalize(n);
        out.binormal = glm::normalize(glm::cross(out.tangent, out.normal));
        out.radius = glm::mix(a.radius, b.radius, t);
        out.arcLength = targetS;
        out.normalizedArcLength = u;
        return out;
    }

private:
    std::vector<BishopFrameSample> m_samples;
    float m_totalLength = 0.0f;
};

} // namespace mgfx::procedural2B::math2B
