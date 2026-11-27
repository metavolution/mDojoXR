#version 460
layout(location = 0) in vec3 position;
layout(push_constant) uniform Input { mat4 viewProjection; } pc;
void main() {
    gl_Position = pc.viewProjection * vec4(position, 1.0);
}
