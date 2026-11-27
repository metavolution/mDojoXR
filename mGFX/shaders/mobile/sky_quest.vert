// shaders/mobile/sky_quest.vert — full-screen triangle pinned to the far plane.
//
// Drawn inside the scene pass AFTER opaque geometry with depth test EQUAL and
// depth write off: z = 1 passes only where the cleared depth (1.0) is
// untouched, so the sky costs fragment work only on uncovered pixels (the
// hardware early-Z rejects the rest). vUV matches post.vert (0..2 triangle).
#version 460

layout(location = 0) out vec2 vUV;

void main() {
    vUV         = vec2(float((gl_VertexIndex << 1) & 2),
                        float(gl_VertexIndex & 2));
    gl_Position = vec4(vUV * 2.0 - 1.0, 1.0, 1.0);
}
