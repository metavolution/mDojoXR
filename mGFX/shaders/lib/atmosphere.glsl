// shaders/lib/atmosphere.glsl — canonical GLSL form of the analytical-sky
// gradient. Mirrors `mgfx::pbr::sampleAtmosphere` (gradient branch only)
// from include/mgfx/pbr/Atmosphere.h. Host↔shader equivalence is asserted
// by tests/test_sky_parity.cpp.
//
// SCOPE — gradient only. The host `sampleAtmosphere` adds three
// additive night-sky components on the +Y hemisphere when their strength
// scalars are non-zero. Those are deliberately NOT ported here; see
// docu/work-tmp/celestial-augments-2026-04-29.md for the scope cut. The
// validator pin `missing-sky-celestial-fence` enforces that no
// night-sky identifier leaks into this file.
//
// USAGE — the glslc include path (`-I ${CMAKE_CURRENT_SOURCE_DIR}/shaders`)
// is wired in the top-level CMakeLists.txt and any shader can pull this
// in with `#include "lib/atmosphere.glsl"`. As of the
// meshfrag-atmosphere-3tint slice mesh.frag does so; its 1-arg
// `sampleAnalyticalSky` is a thin wrapper that pulls the three tints
// + worldRadiance from the AtmosphereBlock UBO (which now carries
// `groundTint` in its trailing vec4 slot, sized 64 B). Host-shader
// parity is still asserted by tests/test_sky_parity.cpp; the validator
// pins `missing-sky-glsl-canonical` and `missing-sky-celestial-fence`
// keep it honest. The mesh.frag-side branch of the canonical pin
// requires the wrapper to take exactly one of two forms: (A) the
// canonical `#include` is present AND the wrapper body threads all
// three tints into the 5-arg overload, OR (B) the wrapper inlines the
// full math, referencing all three tints + `worldRadiance`. Either
// form is structurally incompatible with the legacy 2-tint mix; an
// accidental include strip or tint swap trips the pin.
//
// MATH — triangular-blend smoothstep over `yUp = dirWorld.y` (Y-up):
//   t = saturate(yUp), b = saturate(-yUp)
//   ts = t·t·(3 - 2t), bs = b·b·(3 - 2b)
//   horizonW = 1 - ts - bs
//   base = (groundTint·bs + horizonTint·horizonW + zenithTint·ts)·worldRadiance
// The smoothstep softens the horizon band so it reads as a gradient
// instead of a hard line.

#ifndef MGFX_SHADERS_LIB_ATMOSPHERE_GLSL
#define MGFX_SHADERS_LIB_ATMOSPHERE_GLSL

vec3 sampleAnalyticalSky(vec3 dirWorld,
                         vec3 horizonTint,
                         vec3 zenithTint,
                         vec3 groundTint,
                         float worldRadiance)
{
    float yUp = dirWorld.y;
    float t   = clamp(yUp,  0.0, 1.0);
    float b   = clamp(-yUp, 0.0, 1.0);

    float ts = t * t * (3.0 - 2.0 * t);
    float bs = b * b * (3.0 - 2.0 * b);
    float horizonW = 1.0 - ts - bs;

    return (groundTint  * bs +
            horizonTint * horizonW +
            zenithTint  * ts) * worldRadiance;
}

#endif  // MGFX_SHADERS_LIB_ATMOSPHERE_GLSL
