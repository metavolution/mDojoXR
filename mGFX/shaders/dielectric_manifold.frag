// shaders/dielectric_manifold.frag — Dielectric Manifold Volumetric Raymarching Shader
// Inspired by:
//   f z,d
//   @(40) {
//     f3 p = z * nor(2*C.rgb - R.xyy), t=p
//     d=3; @(6) d+=d,
//     p += sin(p.zxy*d+z-T) / d
//     z += abs(1-len(p.xy))/3;
//     O += .002*(1+cos(9/z-T))/abs(f4(t.xy,-t)-1)
//   }
//   O = tanh(O+.1*len(O));

#version 460

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(push_constant, std430) uniform PushConstants {
    vec4  resolutionTime; // xy = resolution (w, h), z = time (T), w = timeScale
    vec4  camPos;         // xyz = camera origin
    vec4  camTarget;      // xyz = camera target, w = fovY radians
    vec4  paletteControl; // x = frequency multiplier (default 9.0), y = step scale (default 1.0/3.0), z = accumulation gain (default 0.002), w = glow intensity
    vec4  modulation;     // x = inner frequency d (default 3.0), y = loop iterations (default 40), z = inner loop count (default 6), w = color rotate speed
} pc;

mat3 buildCamera(float yaw, float pitch) {
    float cy = cos(yaw), sy = sin(yaw);
    float cp = cos(pitch), sp = sin(pitch);
    // Y-rotation (Yaw) then X-rotation (Pitch)
    mat3 rotY = mat3(
         cy, 0.0,  sy,
        0.0, 1.0, 0.0,
        -sy, 0.0,  cy
    );
    mat3 rotX = mat3(
        1.0,  0.0, 0.0,
        0.0,   cp, -sp,
        0.0,   sp,  cp
    );
    return rotY * rotX;
}

void main() {
    vec2 res = pc.resolutionTime.xy;
    if (res.x <= 0.0 || res.y <= 0.0) {
        res = vec2(2560.0, 1440.0);
    }
    
    // Canonical screen coordinates centered at origin, aspect-corrected by height
    vec2 uv = (2.0 * gl_FragCoord.xy - res.xy) / res.y;
    
    float T = pc.resolutionTime.z * pc.resolutionTime.w;
    vec3 ro = pc.camPos.xyz;
    
    // Camera ray direction with orbital rotation
    mat3 camMat = buildCamera(pc.camTarget.x, pc.camTarget.y);
    float fov = max(pc.camTarget.w, 0.2);
    vec3 rd = normalize(camMat * vec3(uv * tan(fov * 0.5), -1.0));
    
    // Initial ray parameter and accumulated radiance
    float z = 0.0;
    vec4 O = vec4(0.0);
    
    int outerSteps = int(clamp(pc.modulation.y, 10.0, 80.0));
    int innerSteps = int(clamp(pc.modulation.z, 2.0, 10.0));
    float baseD = max(pc.modulation.x, 0.5);
    float freqMul = pc.paletteControl.x;
    float stepScale = pc.paletteControl.y;
    float accumGain = pc.paletteControl.z;
    float glowPower = pc.paletteControl.w;
    
    // Volumetric non-linear accumulation loop: @(40)
    for (int stepIdx = 0; stepIdx < outerSteps; ++stepIdx) {
        vec3 p = ro + rd * z;
        vec3 t = p;
        
        // Multi-frequency iterative trigonometric deformation: d=3; @(6) d+=d, p += sin(p.zxy*d + z - T) / d
        float d = baseD;
        for (int k = 0; k < innerSteps; ++k) {
            d += d;
            p += sin(p.zxy * d + z - T) / d;
        }
        
        // Non-linear coordinate advance: z += abs(1 - len(p.xy)) / 3;
        z += abs(1.0 - length(p.xy)) * stepScale;
        
        // Singular dielectric 4-pole filament boundary: abs(f4(t.xy, -t) - 1)
        vec4 denom = max(abs(vec4(t.xy, -t.xy) - 1.0), vec4(0.002));
        
        // Oscillatory dielectric pulse: (1 + cos(9/z - T))
        float pulse = 1.0 + cos(freqMul / max(z, 0.001) - T);
        
        O += (accumGain * pulse * glowPower) / denom;
    }
    
    // Tonemapping & Non-linear saturation: O = tanh(O + .1*len(O));
    vec4 saturated = O + 0.1 * length(O);
    O = tanh(saturated);
    
    // Map the 4-pole dielectric polarization fields (+X, +Y, -X, -Y) into vibrant chromatic RGB
    vec3 col = O.x * vec3(1.0, 0.30, 0.08)
             + O.y * vec3(0.08, 1.0, 0.45)
             + O.z * vec3(0.12, 0.50, 1.0)
             + O.w * vec3(0.95, 0.15, 0.85);
             
    // Harmonic mix with raw O.rgb to preserve the original white-hot core
    col = mix(O.rgb + vec3(O.w * 0.5, 0.0, O.w * 0.7), col, 0.65);
    
    outColor = vec4(clamp(tanh(col), 0.0, 1.0), 1.0);
}
