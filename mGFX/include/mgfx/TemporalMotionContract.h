#ifndef MGFX_TEMPORAL_MOTION_CONTRACT_H
#define MGFX_TEMPORAL_MOTION_CONTRACT_H

// Push-index tag, not a draw-feature bit (all 32 feature bits are occupied).
// Tagged ranges contain one accepted previous world matrix per instance.
#define MGFX_TEMPORAL_INSTANCE_INDEX_BIT 0x80000000u
#define MGFX_TEMPORAL_MATRIX_INDEX_MASK 0x7fffffffu

// Shared CPU/GLSL observation policy. Split expected depth clears to the same
// invalid value written by its producer; both resolve layouts use this tolerance.
#define MGFX_TEMPORAL_INVALID_EXPECTED_DEPTH (-1.0f)
#define MGFX_TEMPORAL_DEPTH_TOLERANCE 1e-5f

#endif
