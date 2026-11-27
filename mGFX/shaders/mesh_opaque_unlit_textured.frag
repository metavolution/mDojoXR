// Direct albedo-only unlit family. Capability/material/draw admission is cold.
#version 460
#extension GL_GOOGLE_include_directive : require
precision highp float;
precision highp int;
//!variant MGFX_MESH_DOMAIN_ARRAY=1

#ifndef MGFX_MESH_DOMAIN_ARRAY
#define MGFX_MESH_DOMAIN_ARRAY 0
#endif

#define MGFX_TEXTURED_UNLIT_MATERIAL 1
// vUV uses the file-level highp float precision so tiled UVs never quantize.
layout(location = 1) in vec2 vUV;
#if MGFX_MESH_DOMAIN_ARRAY
layout(location = 2) flat in uint vDomainSlice;
layout(set = 1, binding = 1) uniform sampler2DArray albedoArraySampler;
#else
layout(set = 1, binding = 1) uniform sampler2D albedoSampler;
#endif
#include "lib/opaque_unlit_output.glsl"
