#version 460
#extension GL_GOOGLE_include_directive : require
#include "lib/vertex_transform.glsl"
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(push_constant) uniform Input { mat4 viewProjection; mat4 model; } pc;
layout(location = 0) out vec3 worldNormal;
void main() {
    worldNormal = transformWorldNormalCofactor(mat3(pc.model), normal, 1e-6);
    gl_Position = pc.viewProjection * pc.model * vec4(position, 1.0);
}
