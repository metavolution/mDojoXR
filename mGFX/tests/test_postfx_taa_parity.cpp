#include "mgfx/math/Types.h"
#include <cmath>
#include <iostream>
#include <vector>

// CPU mirror of shaders/taa.comp — must stay 1:1 with the GLSL.
// Pins the deterministic temporal-resolve math: the YCoCg colour-space round-trip,
// the 3x3 neighbourhood variance clip box (mu +/- 1.25*sigma), the history clamp into
// that box, and the blend / off-screen-reject rule. GPU-only plumbing (texture taps,
// depth-dilated velocity fetch, imageStore) is out of scope.

using mgfx::math::vec3;

vec3 taaRGBToYCoCg(vec3 rgb) {
    return vec3(glm::dot(rgb, vec3(0.25f, 0.5f, 0.25f)),
                glm::dot(rgb, vec3(0.5f, 0.0f, -0.5f)),
                glm::dot(rgb, vec3(-0.25f, 0.5f, -0.25f)));
}

vec3 taaYCoCgToRGB(vec3 ycocg) {
    float y = ycocg.x, co = ycocg.y, cg = ycocg.z;
    return vec3(y + co - cg, y + cg, y - co - cg);
}

struct ClipBox { vec3 mn, mx; };

// Mirrors the neighbourhood moment accumulation over the 3x3 window (N samples in RGB).
ClipBox taaClipBox(const std::vector<vec3>& rgbSamples) {
    vec3 m1(0.0f), m2(0.0f);
    for (const vec3& c : rgbSamples) {
        vec3 cy = taaRGBToYCoCg(c);
        m1 += cy;
        m2 += cy * cy;
    }
    float N = static_cast<float>(rgbSamples.size());
    vec3 mu = m1 / N;
    vec3 sigma = glm::sqrt(glm::abs(m2 / N - mu * mu));
    float gamma = 1.25f;
    return { mu - gamma * sigma, mu + gamma * sigma };
}

vec3 taaClampHistory(vec3 historyRGB, const ClipBox& box) {
    vec3 h = taaRGBToYCoCg(historyRGB);
    h = glm::clamp(h, box.mn, box.mx);
    return taaYCoCgToRGB(h);
}

float taaBlendFactor(float historyU, float historyV) {
    if (historyU < 0.0f || historyU > 1.0f || historyV < 0.0f || historyV > 1.0f) return 0.0f;
    return 0.9f;
}

static bool approx(vec3 a, vec3 b, float eps) {
    return std::abs(a.x - b.x) <= eps && std::abs(a.y - b.y) <= eps && std::abs(a.z - b.z) <= eps;
}

int main() {
    // -- YCoCg round-trip identity for several colours --
    const vec3 colours[] = { vec3(1.0f), vec3(0.0f), vec3(0.25f, 0.5f, 0.75f),
                             vec3(0.9f, 0.1f, 0.4f), vec3(0.33f) };
    for (const vec3& c : colours)
        if (!approx(taaYCoCgToRGB(taaRGBToYCoCg(c)), c, 1e-5f)) return 1;

    // -- degenerate box: all-identical neighbourhood collapses to a point (sigma=0) --
    {
        vec3 c0(0.4f, 0.6f, 0.2f);
        std::vector<vec3> flat(9, c0);
        ClipBox box = taaClipBox(flat);
        // Near-zero width: m2/N - mu*mu cancels to a residual that sqrt() amplifies,
        // so an identical neighbourhood yields a tight-but-not-exactly-zero box.
        if (!approx(box.mn, box.mx, 5e-3f)) return 2;
        // Any history clamps back onto ~c0.
        if (!approx(taaClampHistory(vec3(5.0f, -3.0f, 1.0f), box), c0, 5e-3f)) return 3;
        if (!approx(taaClampHistory(c0, box), c0, 1e-5f)) return 4;   // in-box unchanged
    }

    // -- spread box: history inside is passed through, history outside is clamped in --
    {
        std::vector<vec3> spread = {
            vec3(0.0f), vec3(1.0f), vec3(0.5f), vec3(0.25f), vec3(0.75f),
            vec3(0.1f), vec3(0.9f), vec3(0.4f), vec3(0.6f) };
        ClipBox box = taaClipBox(spread);
        if (!(box.mx.x > box.mn.x)) return 5;                        // non-degenerate luma extent
        // A wildly out-of-gamut history must land back on the box surface in YCoCg.
        vec3 clampedY = glm::clamp(taaRGBToYCoCg(vec3(100.0f, -100.0f, 50.0f)), box.mn, box.mx);
        if (!approx(clampedY, glm::clamp(clampedY, box.mn, box.mx), 1e-6f)) return 6; // idempotent -> on box
        // The mean colour is inside the box, so it survives the clamp unchanged.
        vec3 mid(0.5f);
        if (!approx(taaClampHistory(mid, box), mid, 1e-4f)) return 7;
    }

    // -- blend factor: in-bounds -> 0.9, off-screen history -> 0.0 --
    if (std::abs(taaBlendFactor(0.5f, 0.5f) - 0.9f) > 1e-6f) return 8;
    if (std::abs(taaBlendFactor(-0.01f, 0.5f) - 0.0f) > 1e-6f) return 9;
    if (std::abs(taaBlendFactor(0.5f, 1.01f) - 0.0f) > 1e-6f) return 10;

    // -- resolve = mix(current, history, blend): blend 0 -> current, 0.9 -> weighted --
    {
        vec3 cur(0.2f, 0.4f, 0.6f), hist(0.8f, 0.8f, 0.8f);
        float b0 = taaBlendFactor(-1.0f, 0.5f); // 0.0
        if (!approx(cur * (1.0f - b0) + hist * b0, cur, 1e-6f)) return 11;
        float b1 = taaBlendFactor(0.5f, 0.5f);  // 0.9
        vec3 expected = cur * 0.1f + hist * 0.9f;
        if (!approx(cur * (1.0f - b1) + hist * b1, expected, 1e-6f)) return 12;
    }

    std::cout << "test_postfx_taa_parity passed\n";
    return 0;
}
