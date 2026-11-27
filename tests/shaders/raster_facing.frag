#version 460
layout(location = 0) in vec3 worldNormal;
layout(location = 0) out vec4 outColor;
void main() {
    // Test-only diagnostic alpha: clear=0, back=.5, front=1. RGB exposes the
    // production inverse-transpose normal before material back-face flipping.
    outColor = vec4(normalize(worldNormal) * 0.5 + 0.5, gl_FrontFacing ? 1.0 : 0.5);
}
