#include "mgfx/procedural2B/patterns/PhyllotaxisLSystem.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace mgfx::procedural2B::patterns {

std::vector<PhyllotaxisOrgan> generatePhyllotaxisSpiral(
    const PhyllotaxisParams& params,
    const SeedTree& seed) {
    std::vector<PhyllotaxisOrgan> out;
    if (params.organCount == 0u) return out;

    const float activeFrac = std::clamp(params.activeFraction, 0.1f, 1.0f);
    const std::uint32_t count = std::max(
        1u, static_cast<std::uint32_t>(std::lround(static_cast<float>(params.organCount) * activeFrac)));
    out.reserve(count);

    SeedStream jitterRng = seed.child("phyllotaxis_jitter").stream();
    const float invMaxSqrt = 1.0f / std::sqrt(static_cast<float>(count));

    for (std::uint32_t k = 0; k < count; ++k) {
        const float u = (count > 1u)
            ? static_cast<float>(k) / static_cast<float>(count - 1u)
            : 0.0f;
        const float radialNorm = std::sqrt(static_cast<float>(k) + 0.5f) * invMaxSqrt;
        const float r = params.innerRadiusOffset +
                        (params.outerRadius - params.innerRadiusOffset) * radialNorm;
        const float theta = static_cast<float>(k) * params.goldenAngleRadians +
                            jitterRng.range(-0.015f, 0.015f);

        const float y = params.cupHeight * std::pow(radialNorm, params.cupExponent);
        const math::vec3 horiz{std::cos(theta), 0.0f, std::sin(theta)};
        const math::vec3 lateral{-std::sin(theta), 0.0f, std::cos(theta)};

        // Pitch angle from vertical (+Y): 0 = straight up, pi/2 = horizontal outward
        const float pitch = params.innerPitchRadians +
                            (params.outerPitchRadians - params.innerPitchRadians) * u;
        const math::vec3 organAxis =
            glm::normalize(horiz * std::sin(pitch) + math::vec3(0.0f, std::cos(pitch), 0.0f));
        const math::vec3 normal = glm::normalize(glm::cross(lateral, organAxis));

        out.push_back(PhyllotaxisOrgan{
            .position = {horiz.x * r, y, horiz.z * r},
            .radialDir = organAxis,
            .normal = normal,
            .tangent = lateral,
            .scale = params.organScaleInner + (params.organScaleOuter - params.organScaleInner) * u,
            .normalizedIndex = u,
            .index = k,
        });
    }

    return out;
}

namespace {

struct TurtleState {
    math::vec3 pos{0.0f};
    math::vec3 heading{0.0f, 1.0f, 0.0f};
    math::vec3 left{-1.0f, 0.0f, 0.0f};
    math::vec3 up{0.0f, 0.0f, 1.0f};
    std::uint32_t nodeIdx = 0u;
    std::uint32_t branchDepth = 0u;
};

void rotateTurtleFrame(TurtleState& s, const math::vec3& axis, float angleRad) noexcept {
    const float len = glm::length(axis);
    if (len <= 1.0e-6f || std::abs(angleRad) <= 1.0e-7f) return;
    const math::mat3 R = math::mat3(glm::rotate(math::mat4(1.0f), angleRad, axis / len));
    s.heading = glm::normalize(R * s.heading);
    s.left = glm::normalize(R * s.left);
    s.up = glm::normalize(glm::cross(s.heading, s.left));
    s.left = glm::normalize(glm::cross(s.up, s.heading));
}

} // namespace

LSystemSynthesisResult generateBracketedLSystem(
    const BracketedLSystemParams& params,
    const SeedTree& seed) {
    LSystemSynthesisResult res;

    // 1. Deterministic string rewriting with safety cap against exponential blowup:
    constexpr std::size_t kMaxExpandedChars = 32768u;
    std::string current = params.axiom;
    for (std::uint32_t iter = 0; iter < params.iterations; ++iter) {
        std::string next;
        next.reserve(std::min(kMaxExpandedChars, current.size() * 3u + 16u));
        for (char c : current) {
            const auto it = params.rules.find(c);
            if (it != params.rules.end()) {
                next.append(it->second);
            } else {
                next.push_back(c);
            }
            if (next.size() >= kMaxExpandedChars) break;
        }
        current = std::move(next);
        if (current.size() >= kMaxExpandedChars) break;
    }
    res.expandedString = current;

    // 2. Initialize 3D orthonormal turtle state:
    TurtleState turtle{};
    turtle.pos = params.rootPosition;
    turtle.heading = glm::length(params.initialHeading) > 1.0e-5f
        ? glm::normalize(params.initialHeading)
        : math::vec3(0.0f, 1.0f, 0.0f);
    const math::vec3 ref = (std::abs(turtle.heading.y) < 0.92f)
        ? math::vec3(0.0f, 1.0f, 0.0f)
        : math::vec3(1.0f, 0.0f, 0.0f);
    turtle.left = glm::normalize(glm::cross(ref, turtle.heading));
    turtle.up = glm::normalize(glm::cross(turtle.heading, turtle.left));
    turtle.nodeIdx = res.graph.addNode(math2B::PatternNode{
        .position = turtle.pos,
        .direction = turtle.heading,
        .radius = params.tipRadius,
        .kind = math2B::PatternNodeKind::Root,
    });

    std::vector<TurtleState> stack;
    SeedStream rng = seed.child("lsys_turtle").stream();

    auto sampleAngle = [&](float sign) noexcept {
        return sign * (params.turnAngleRadians +
                       rng.range(-params.angleJitterRadians, params.angleJitterRadians));
    };

    // 3. Interpret 3D bracketed L-System commands:
    for (char cmd : res.expandedString) {
        if (res.graph.nodes.size() >= params.maxNodes) break;

        switch (cmd) {
            case 'F':
            case 'G': {
                const float segLen = params.stepLength *
                                     std::pow(params.stepDecayPerDepth,
                                              static_cast<float>(turtle.branchDepth));
                // Apply gentle tropism torque:
                if (glm::length(params.tropismVector) > 1.0e-5f) {
                    const math::vec3 torque = glm::cross(turtle.heading, params.tropismVector);
                    const float tMag = glm::length(torque);
                    if (tMag > 1.0e-5f) {
                        rotateTurtleFrame(turtle, torque / tMag, tMag);
                    }
                }
                const math::vec3 nextPos = turtle.pos + turtle.heading * std::max(0.01f, segLen);
                const std::uint32_t nextIdx = res.graph.addNode(math2B::PatternNode{
                    .position = nextPos,
                    .direction = turtle.heading,
                    .radius = params.tipRadius,
                    .kind = math2B::PatternNodeKind::Tip,
                });
                (void)res.graph.addEdge(turtle.nodeIdx, nextIdx, 1.0f,
                                        static_cast<std::uint16_t>(turtle.branchDepth));
                turtle.pos = nextPos;
                turtle.nodeIdx = nextIdx;
                break;
            }
            case '+':
                rotateTurtleFrame(turtle, turtle.up, sampleAngle(1.0f));
                break;
            case '-':
                rotateTurtleFrame(turtle, turtle.up, sampleAngle(-1.0f));
                break;
            case '&':
                rotateTurtleFrame(turtle, turtle.left, sampleAngle(1.0f));
                break;
            case '^':
                rotateTurtleFrame(turtle, turtle.left, sampleAngle(-1.0f));
                break;
            case '\\':
                rotateTurtleFrame(turtle, turtle.heading, sampleAngle(1.0f));
                break;
            case '/':
                rotateTurtleFrame(turtle, turtle.heading, sampleAngle(-1.0f));
                break;
            case '|':
                rotateTurtleFrame(turtle, turtle.up, 3.14159265f);
                break;
            case '[': {
                stack.push_back(turtle);
                turtle.branchDepth += 1u;
                break;
            }
            case ']': {
                if (!stack.empty()) {
                    turtle = stack.back();
                    stack.pop_back();
                }
                break;
            }
            case 'L':
            case 'B': {
                res.attachments.push_back(LSystemAttachment{
                    .position = turtle.pos,
                    .direction = turtle.heading,
                    .up = turtle.up,
                    .hostNode = turtle.nodeIdx,
                    .isBlossom = (cmd == 'B'),
                });
                break;
            }
            default:
                break;
        }
    }

    res.graph.solveTopologyAndMurrayRadii(
        params.tipRadius, params.murrayExponent, params.maxRootRadius);
    return res;
}

} // namespace mgfx::procedural2B::patterns
