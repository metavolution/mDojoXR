#version 450
#extension GL_GOOGLE_include_directive : enable
#extension GL_EXT_scalar_block_layout : enable

layout(location = 0) in vec4 inVertexData; // x, y (spatial), z (displacement), w (orbit_trap / math parameter)

layout(location = 0) out vec2 outUV;
layout(location = 1) out float outOrbitTrap;

layout(set = 0, binding = 0, scalar) uniform Globals {
    mat4 viewProj;
} globals;

void main() {
    outUV = inVertexData.xy * 0.5 + 0.5;
    outOrbitTrap = inVertexData.w;
    
    // Displace z based on the grid math output
    vec3 displacedPos = vec3(inVertexData.x, inVertexData.y, inVertexData.z);
    
    gl_Position = globals.viewProj * vec4(displacedPos, 1.0);
}
