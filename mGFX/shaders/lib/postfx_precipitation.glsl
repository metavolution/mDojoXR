// shaders/lib/postfx_precipitation.glsl
// Post-process Rain and Snow overlay.

float hash12(vec2 p) {
    vec3 p3  = fract(vec3(p.xyx) * .1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float noise2D(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash12(i + vec2(0.0,0.0)), hash12(i + vec2(1.0,0.0)), u.x),
               mix(hash12(i + vec2(0.0,1.0)), hash12(i + vec2(1.0,1.0)), u.x), u.y);
}

vec3 applyPrecipitation(vec3 color, vec2 uv, float depth) {
    float rain = view.weatherParams.y;
    float snow = view.weatherParams.z;
    
    if (rain <= 0.0 && snow <= 0.0) return color;
    
    vec3 wPos = reconstructWorldPos(uv, depth);
    float sceneDist = length(wPos - view.eyePosWorld.xyz);
    if (depth >= 0.9999) sceneDist = 100000.0; 
    
    vec3 rainColor = vec3(0.9, 0.95, 1.0) * 1.5; 
    vec3 snowColor = vec3(1.0, 1.0, 1.0) * 2.5;
    
    float rainAccum = 0.0;
    float snowAccum = 0.0;

    float t = settings.time;

    if (rain > 0.0) {
        for (int i = 0; i < 3; i++) {
            float layerDepth = 2.0 + float(i) * 6.0;
            if (layerDepth < sceneDist) {
                // High frequency X, Low frequency Y for vertical streaks
                vec2 st = uv * vec2(150.0 - float(i)*20.0, 5.0 + float(i)*2.0);
                st.y += t * (20.0 + float(i)*5.0); 
                st.x += t * 5.0; // wind slant
                
                float n = noise2D(st);
                // Sharpen to get thin streaks
                float streak = smoothstep(0.85, 0.98, n);
                // Fade out distant layers
                rainAccum += streak * (0.6 - float(i)*0.15) * rain;
            }
        }
    }
    
    if (snow > 0.0) {
        for (int i = 0; i < 4; i++) {
            float layerDepth = 1.0 + float(i) * 3.0;
            if (layerDepth < sceneDist) {
                vec2 st = uv * vec2(60.0 - float(i)*8.0, 60.0 - float(i)*8.0);
                st.y += t * (1.5 + float(i)*0.4); 
                st.x += sin(t*2.0 + st.y * 0.5) * 1.5; 
                
                float n = noise2D(st);
                // Soft fluffy flakes
                float flake = smoothstep(0.6, 0.9, n);
                snowAccum += flake * (0.8 - float(i)*0.15) * snow;
            }
        }
    }
    
    color = mix(color, rainColor, clamp(rainAccum, 0.0, 1.0));
    color = mix(color, snowColor, clamp(snowAccum, 0.0, 1.0));
    
    return color;
}
