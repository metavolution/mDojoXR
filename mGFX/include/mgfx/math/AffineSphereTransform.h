#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

#include "mgfx/math/Types.h"

namespace mgfx::math {

// Prepared value, not a resource/cache owner. Reuse for spheres sharing exactly
// the same affine map; visibility and source bounds remain caller-owned/live.
class AffineSphereTransform {
public:
    AffineSphereTransform() noexcept = default;
    explicit AffineSphereTransform(const mat4& model) noexcept { reset(model); }

    [[nodiscard]] bool matches(const mat4& model) const noexcept {
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                if (m_model[column][row] != model[column][row]) return false;
            }
        }
        return true;
    }

    void reset(const mat4& model) noexcept {
        m_model = model;
        m_valid = false;
        m_identity = true;
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                if (!std::isfinite(model[column][row])) return;
                if (model[column][row] != (column == row ? 1.0f : 0.0f)) {
                    m_identity = false;
                }
            }
        }
        if (model[0][3] != 0.0f || model[1][3] != 0.0f ||
            model[2][3] != 0.0f || model[3][3] != 1.0f) {
            return;
        }
        if (m_identity) {
            m_radiusScale = 1.0;
            m_valid = true;
            return;
        }

        // A sphere needs radius * ||A||_2. For G=A^T*A, the largest absolute
        // row sum bounds its largest eigenvalue. Unlike max column length,
        // this remains conservative under shear; TRS columns give a tight bound
        // apart from the small roundoff margin. Prepare it once per matrix.
        double maxGramRow = 0.0;
        if (model[0][1] == 0.0f && model[0][2] == 0.0f &&
            model[1][0] == 0.0f && model[1][2] == 0.0f &&
            model[2][0] == 0.0f && model[2][1] == 0.0f) {
            // Scale/translation (including compact instances): A^T*A is
            // diagonal. Its maximum row needs one square, not nine dot products.
            // Retain the general path's operation order and rounding allowance.
            const double scale = std::max({std::abs(static_cast<double>(model[0][0])),
                                           std::abs(static_cast<double>(model[1][1])),
                                           std::abs(static_cast<double>(model[2][2]))});
            const double square = scale * scale;
            maxGramRow = (square + kRoundoff * square) * (1.0 + kRoundoff);
        } else {
            for (int i = 0; i < 3; ++i) {
                double rowBound = 0.0;
                for (int j = 0; j < 3; ++j) {
                    double dot = 0.0;
                    double magnitude = 0.0;
                    for (int row = 0; row < 3; ++row) {
                        const double term = static_cast<double>(model[i][row]) *
                                            static_cast<double>(model[j][row]);
                        dot += term;
                        magnitude += std::abs(term);
                    }
                    rowBound += std::abs(dot) + kRoundoff * magnitude;
                }
                maxGramRow = std::max(maxGramRow, rowBound * (1.0 + kRoundoff));
            }
        }
        m_radiusScale = std::sqrt(maxGramRow) * (1.0 + kRoundoff);
        m_valid = std::isfinite(m_radiusScale);
    }

    // Failure leaves the output untouched. Callers must withhold culling trust;
    // an arbitrary sanitized center is not a conservative transformed bound.
    // A minimum radius scale can preserve an allowance already measured in
    // world units. It never changes center placement or the prepared matrix.
    [[nodiscard]] bool tryTransform(const BoundingSphere& local,
                                    BoundingSphere& transformed,
                                    double minimumRadiusScale = 0.0) const noexcept {
        if (!m_valid || !std::isfinite(local.center.x) ||
            !std::isfinite(local.center.y) || !std::isfinite(local.center.z) ||
            !std::isfinite(local.radius) || local.radius < 0.0f ||
            !std::isfinite(minimumRadiusScale) || minimumRadiusScale < 0.0) {
            return false;
        }
        if (m_identity && minimumRadiusScale <= 1.0) {
            transformed = local;
            return true;
        }

        constexpr double maxFloat = std::numeric_limits<float>::max();
        BoundingSphere candidate{};
        double centerErrorSquared = 0.0;
        for (int row = 0; row < 3; ++row) {
            double center = static_cast<double>(m_model[3][row]);
            double magnitude = std::abs(center);
            for (int column = 0; column < 3; ++column) {
                const double term = static_cast<double>(m_model[column][row]) *
                                    static_cast<double>(local.center[column]);
                center += term;
                magnitude += std::abs(term);
            }
            if (!std::isfinite(center) || std::abs(center) > maxFloat) return false;
            candidate.center[row] = static_cast<float>(center);
            // Include narrowing and double summation error, also in cancellation.
            const double error =
                std::abs(static_cast<double>(candidate.center[row]) - center) +
                kRoundoff * magnitude;
            centerErrorSquared += error * error;
        }
        const double radiusScale = std::max(m_radiusScale, minimumRadiusScale);
        const double radius =
            (static_cast<double>(local.radius) * radiusScale +
             std::sqrt(centerErrorSquared)) * (1.0 + kRoundoff);
        if (!std::isfinite(radius) || radius > maxFloat) return false;
        candidate.radius = std::nextafter(
            static_cast<float>(radius), std::numeric_limits<float>::infinity());
        if (!std::isfinite(candidate.radius)) return false;
        transformed = candidate;
        return true;
    }

private:
    static constexpr double kRoundoff =
        8.0 * std::numeric_limits<double>::epsilon();
    mat4 m_model{1.0f};
    double m_radiusScale = 1.0;
    bool m_identity = true;
    bool m_valid = true;
};

} // namespace mgfx::math
