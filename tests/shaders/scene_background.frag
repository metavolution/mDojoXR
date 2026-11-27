#version 460
#extension GL_GOOGLE_include_directive : require
#include "lib/scene_coverage.glsl"
layout(set = 0, binding = 0) uniform sampler2D sceneColor;
layout(location = 0) out vec4 outColor;
void main() {
    vec4 sampleColor = texelFetch(sceneColor, ivec2(gl_FragCoord.xy), 0);
    outColor = vec4(compositeSceneBackground(sampleColor, vec3(0.2, 0.4, 0.8)), 1.0);
}
