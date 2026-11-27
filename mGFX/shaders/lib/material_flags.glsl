#ifndef MGFX_MATERIAL_FLAGS_GLSL
#define MGFX_MATERIAL_FLAGS_GLSL

// The CPU stores an exactly representable integer, not a normalized value.
// Adding 0.5 before conversion can round away low bits above 2^23.
uint decodeMaterialFlags(float encoded) {
    return uint(encoded);
}

#endif
