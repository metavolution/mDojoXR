inline float2 countercurrent(float2 z) {
#include "../../examples/sculpture-countercurrent/inner/identity.cl"
}
__kernel void countercurrent_probe(__global float* out, float x, float y) {
    float2 value = countercurrent((float2)(x,y));
    out[0] = value.x; out[1] = value.y;
}
