#ifndef MGFX_MESH_LIGHTING_CONTRACT_H
#define MGFX_MESH_LIGHTING_CONTRACT_H

// Shared C++ / GLSL contract. Keep this header preprocessor-only so both
// MeshFragmentPolicy.h and mesh.frag consume the same loop bound.
// This is an exclusive registry slot span, including None holes, rather
// than the number of occupied lights. Above it, Stage 3 reads cluster lists
// and ScenePass must admit LightCull (fog may independently require it).
#define MGFX_MESH_DIRECT_LIGHT_LOOP_MAX_SLOTS 4u

// Scene-depth water and generic refraction are enabled strictly above this
// value. Keep admission and shading on the same float boundary.
#define MGFX_WATER_REFRACTION_IOR_EXCLUSIVE_MIN 1.001f

// Diagnostic only: distinguish accepted transmitted water from uncovered HDR.
#define MGFX_WATER_DIAGNOSTIC_BLUE_MARKER 2.0f

#endif // MGFX_MESH_LIGHTING_CONTRACT_H
