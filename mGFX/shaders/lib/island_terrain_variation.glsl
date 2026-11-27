#ifndef MGFX_ISLAND_TERRAIN_VARIATION_GLSL
#define MGFX_ISLAND_TERRAIN_VARIATION_GLSL

// Low-frequency, world-anchored pigment and roughness variation for the
// existing four-metre terrain tiles. Suppress a wave as its projected phase
// approaches the pixel Nyquist limit; no camera-dependent world state or
// extra texture resources are introduced.
float islandTerrainFilteredWave(vec2 position, vec2 direction, float wavelength) {
    float phase=dot(position,direction)*(6.28318530718/wavelength);
    float visibility=1.0-smoothstep(0.8,3.14159265359,fwidth(phase));
    return sin(phase)*visibility;
}

// weights are sand, rock, vegetation, soil. Return a neutral-centered
// albedo multiplier and a small additive roughness offset; alpha and the
// normal/roughness mip statistics remain those of the cached material maps.
vec2 islandTerrainVariation(vec2 worldXZ, vec4 weights) {
    float broad=islandTerrainFilteredWave(worldXZ,vec2(0.8,0.6),31.0);
    float crossWave=islandTerrainFilteredWave(worldXZ,vec2(-0.6,0.8),19.0);
    float slow=islandTerrainFilteredWave(worldXZ,vec2(0.28,-0.96),47.0);
    float pattern=(broad+crossWave+slow)/3.0;
    float pigmentStrength=dot(weights,vec4(0.10,0.07,0.08,0.09));
    float roughnessStrength=dot(weights,vec4(0.025,0.018,0.022,0.025));
    return vec2(1.0+pigmentStrength*pattern,roughnessStrength*pattern);
}

#endif
