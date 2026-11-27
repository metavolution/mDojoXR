#include "EpiColorFinite.clh"
// Host-target executable probe of the actual OpenCL classifiers under strict build options; no
// renderer or CPU math backend. No OpenCL runtime/builtin library is needed.
__kernel void color_finite_probe(__global int* out, uint x, uint y, uint z) {
    float3 value = as_float3((uint3)(x,y,z));
    int3 mask = epi_color_finite_mask(value);
    out[0] = mask.x; out[1] = mask.y; out[2] = mask.z;
    out[3] = epi_color_is_finite(as_float(x));
}
