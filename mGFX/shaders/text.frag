// shaders/text.frag — signed-distance-field glyph fragment shader.
//
// FontAtlas encodes the glyph contour at 128 in its R8 SDF. Reconstruct a
// one-pixel antialiased transition from the screen-space distance gradient.
//
// Push constants:
//   gammaPow — final alpha is raised to this power, lets the engine
//              compensate for sRGB framebuffer encoding without a
//              separate non-sRGB target. 1.0 disables.
//
#version 460

layout(location = 0) in vec2 vUV;
layout(location = 1) in vec4 vColor;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D glyphAtlas;

layout(push_constant, std430) uniform Push {
    float gammaPow;
    uint  activeViewMask;
    float _pad1;
    float _pad2;
} pc;

void main() {
    if (vUV.x < 0.0) {
        outColor = vColor;
        return;
    }
    float distance = texture(glyphAtlas, vUV).r;
    const float contour = 128.0 / 255.0;
    // fwidth spans roughly one pixel. Using it as a radius doubles the
    // transition and blurs small glyphs; guard flat atlas regions as well.
    float halfWidth = max(0.5 * fwidth(distance), 0.5 / 255.0);
    float a = smoothstep(contour - halfWidth, contour + halfWidth, distance);
    if (pc.gammaPow != 1.0) a = pow(a, pc.gammaPow);
    outColor = vec4(vColor.rgb, vColor.a * a);
}
