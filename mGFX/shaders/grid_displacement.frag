#version 450
#extension GL_GOOGLE_include_directive : enable

layout(location = 0) in vec2 inUV;
layout(location = 1) in float inOrbitTrap;

layout(location = 0) out vec4 outColor;

void main() {
    // Basic colorization based on the math output parameter
    vec3 baseColor = vec3(0.1, 0.4, 0.8);
    float intensity = clamp(inOrbitTrap, 0.0, 1.0);
    
    outColor = vec4(baseColor * intensity, 1.0);
}
