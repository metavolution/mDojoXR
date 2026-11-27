// shaders/shadow_opaque.frag - material-free depth fragment for opaque shadow casters.
//
// Fully opaque materials cannot drop texels in the main mesh pass because their
// packed alphaCutoff sentinel is disabled. This fast shadow fragment preserves
// that behavior without binding set 1 or sampling material textures. Masked
// cutout casters use shadow.frag instead.

#version 460
void main() {}
