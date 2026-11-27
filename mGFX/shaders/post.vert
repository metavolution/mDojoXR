// shaders/post.vert — full-screen-triangle vertex shader.
//
// No vertex input bindings. Uses gl_VertexIndex (0,1,2) to derive a single
// triangle that covers the whole framebuffer:
//
//   v0  uv = (0,0)  pos = (-1,-1)   ← top-left of NDC
//   v1  uv = (2,0)  pos = ( 3,-1)   ← off-screen right; clipped at NDC=1
//   v2  uv = (0,2)  pos = (-1, 3)   ← off-screen below
//
// The triangle is wound CCW in NDC; the post pipeline declares
// frontFace = CCW + cullMode = NONE so we never have to worry about it.

#version 460

layout(location = 0) out vec2 vUV;

void main() {
    vUV         = vec2(float((gl_VertexIndex << 1) & 2),
                        float(gl_VertexIndex & 2));
    gl_Position = vec4(vUV * 2.0 - 1.0, 0.0, 1.0);
}
