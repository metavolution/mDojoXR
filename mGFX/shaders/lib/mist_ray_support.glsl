#ifndef MGFX_MIST_RAY_SUPPORT_GLSL
#define MGFX_MIST_RAY_SUPPORT_GLSL

// Reject only clear misses of the existing jittered sample lattice. This is
// deliberately not a ray/slab intersection or a new integration interval.
// Near support boundaries and in ill-conditioned coordinate systems the old
// per-sample predicate remains the authority.
bool mistRayMissesSamplingSupport(vec3 ro, vec3 rd, vec3 boxMin, vec3 boxMax,
                                 float start, float stepSize, int maximumSteps,
                                 float jitter, vec3 supportMinimum, vec3 supportMaximum) {
    if (maximumSteps < 8 || maximumSteps > 128 || start < 0.0 || stepSize <= 0.0 ||
        jitter < 0.0 || jitter > 1.0 ||
        any(isnan(ro)) || any(isinf(ro)) || any(isnan(rd)) || any(isinf(rd)) ||
        any(isnan(boxMin)) || any(isinf(boxMin)) ||
        any(isnan(boxMax)) || any(isinf(boxMax)) ||
        isnan(start) || isinf(start) || isnan(stepSize) || isinf(stepSize) ||
        isnan(jitter) || isinf(jitter) ||
        any(isnan(supportMinimum)) || any(isinf(supportMinimum)) ||
        any(isnan(supportMaximum)) || any(isinf(supportMaximum)) ||
        any(greaterThan(supportMinimum, supportMaximum))) return false;

    vec3 extent = boxMax - boxMin;
    if (any(isnan(extent)) || any(isinf(extent)) ||
        any(lessThan(extent, vec3(1.0e-20)))) return false;

    float lastDistance = start + (float(maximumSteps - 1) + jitter) * stepSize;
    if (isnan(lastDistance) || isinf(lastDistance)) return false;
    // Bound cancellation relative to the domain, including ray travel. The
    // 0.001 UVW guard below is intentionally much larger than float roundoff
    // across this bounded expression, including separate/FMA evaluation.
    // Large translated worlds and extreme/tiny domains simply keep the loop.
    vec3 coordinateMagnitude = (abs(ro) + abs(rd) * lastDistance + abs(boxMin)) / extent;
    if (any(isnan(coordinateMagnitude)) || any(isinf(coordinateMagnitude)) ||
        any(greaterThan(coordinateMagnitude, vec3(128.0)))) return false;

    vec3 firstPosition = ro + rd * (start + jitter * stepSize);
    vec3 lastPosition = ro + rd * (start + (float(maximumSteps - 1) + jitter) * stepSize);
    vec3 firstUvw = (firstPosition - boxMin) / extent;
    vec3 lastUvw = (lastPosition - boxMin) / extent;
    if (any(isnan(firstUvw)) || any(isinf(firstUvw)) ||
        any(isnan(lastUvw)) || any(isinf(lastUvw))) return false;

    // Every intervening sample is monotone along each finite ray axis. Strict
    // comparisons plus an extra numerical guard retain boundary/parallel rays.
    // Domain-edge sentinels from the existing clamped-sampling policy stay open.
    const float guardUvw = 0.001;
    return any(lessThan(max(firstUvw, lastUvw), supportMinimum - vec3(guardUvw))) ||
           any(greaterThan(min(firstUvw, lastUvw), supportMaximum + vec3(guardUvw)));
}

#endif
