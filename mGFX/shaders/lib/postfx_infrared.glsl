// Phase 64.0 — Screen Space Infrared (Aerochrome) Stylization Effect
// Simulates Kodak Aerochrome infrared film by isolating green hues (like foliage)
// and mapping them to vibrant pinks/reds while darkening skies and increasing contrast.

vec3 rgbToHsv(vec3 c) {
    vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
    vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g));
    vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r));
    float d = q.x - min(q.w, q.y);
    float e = 1.0e-10;
    return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x);
}

vec3 hsvToRgb(vec3 c) {
    vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
    vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
    return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y);
}

vec3 applyInfrared(vec3 color, float strength) {
    vec3 hsv = rgbToHsv(color);
    
    // Green hue is around 0.33 (0.25 to 0.45).
    // Shift green to red/pink (hue around 0.95 to 1.0).
    float distToGreen = abs(hsv.x - 0.33);
    float greenMask = 1.0 - smoothstep(0.0, 0.2, distToGreen);
    
    // Shift the hue towards red/pink for green areas
    float targetHue = 0.98; 
    hsv.x = mix(hsv.x, targetHue, greenMask * strength);
    
    // Boost saturation and value for the infrared "pop" on foliage
    hsv.y = mix(hsv.y, clamp(hsv.y * 1.5, 0.0, 1.0), greenMask * strength);
    hsv.z = mix(hsv.z, clamp(hsv.z * 1.2, 0.0, 1.0), greenMask * strength);
    
    // For skies (blue, hue ~0.6), darken them for the dramatic contrast typical of Aerochrome
    float distToBlue = abs(hsv.x - 0.6);
    float blueMask = 1.0 - smoothstep(0.0, 0.2, distToBlue);
    hsv.z = mix(hsv.z, hsv.z * 0.4, blueMask * strength);
    
    vec3 infraredColor = hsvToRgb(hsv);
    
    // Optional: add a slight global red tint
    infraredColor.r += 0.05 * strength;
    
    return mix(color, infraredColor, strength);
}
