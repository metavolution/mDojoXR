#version 460
#extension GL_GOOGLE_include_directive : require
#include "lib/scene_coverage.glsl"
layout(constant_id = 0) const bool kTranslucentSurface = false;
layout(push_constant) uniform Input { vec4 color; float cutoff; } pc;
layout(location = 0) out vec4 outColor;
void main() {
    if (pc.cutoff >= 0.0 && pc.color.a < pc.cutoff) discard;
    outColor = vec4(pc.color.rgb, resolveSceneCoverage(pc.color.a, kTranslucentSurface));
}
