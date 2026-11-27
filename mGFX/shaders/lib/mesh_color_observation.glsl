// Bit 12 also names the existing arc-length pulse. Only this tagged, bounded
// payload denotes a color observation; legacy pulse payloads stay unchanged.
bool meshColorObservationEnabled(uint materialTextureFlags) {
    const uint incompatible = (1u << 6) | (1u << 10) | (1u << 13) |
                              (31u << 22) | (3u << 30);
    vec4 p = pc.extraData;
    bool style = p.z == 0.0 || p.z == 1.0 || p.z == 2.0 || p.z == 3.0;
    bool tag = p.w == -1.0 || (p.w <= -2.0 && (pc.featureFlags & (1u << 27)) != 0u);
    return (pc.featureFlags & (1u << 12)) != 0u &&
        (pc.featureFlags & incompatible) == 0u &&
        (materialTextureFlags & MAT_TEX_WORLD_WETNESS) == 0u &&
        !any(isnan(p)) && !any(isinf(p)) && p.x >= 0.0 && p.x <= 64.0 &&
        p.y >= 0.0625 && p.y <= 16.0 && style && tag;
}

// Artistic RGB operation in linear scene space, matching the donor's styles.
vec3 observeMeshColor(vec3 source) {
    float exposure = pc.extraData.x;
    float gamma = pc.extraData.y;
    uint style = uint(pc.extraData.z);
    if (style == 0u && exposure == 1.0 && gamma == 1.0) return source;

    vec3 c = clamp(source, vec3(0.0), vec3(1.0));
    float brightness = max(c.r, max(c.g, c.b));
    if (style == 1u) {
        c *= vec3(1.0) - 0.35 * c.gbr;
    } else if (style == 2u) {
        float t = clamp(0.5 + 0.5 * (c.r - c.b), 0.0, 1.0);
        vec3 cool = vec3(0.035, 0.22, 0.72);
        vec3 neutral = vec3(0.82, 0.86, 0.80);
        vec3 warm = vec3(0.92, 0.14, 0.025);
        c = (t < 0.5 ? mix(cool, neutral, t * 2.0)
                       : mix(neutral, warm, t * 2.0 - 1.0)) * brightness;
    } else if (style == 3u) {
        float t = dot(c, vec3(0.2126, 0.7152, 0.0722));
        c = mix(vec3(0.015, 0.10, 0.40), vec3(0.10, 1.0, 0.68), t) * brightness;
    }
    c = clamp(c * exposure, vec3(0.0), vec3(1.0));
    return gamma == 1.0 ? c : pow(c, vec3(1.0 / gamma));
}

