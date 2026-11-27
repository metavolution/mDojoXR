#ifndef ISLAND_GRASS_MORPHOLOGY_GLSL
#define ISLAND_GRASS_MORPHOLOGY_GLSL
// Preprocessor-only blade descriptor shared by C++ geometry and the atlas
// compute shader. Units are normalized card coordinates.
#define ISLAND_GRASS_HEIGHTS .93f,.80f,.72f,.96f,.68f,.83f,.76f
#define ISLAND_GRASS_LEAN -.38f,-.26f,-.14f,0.0f,.18f,.29f,.40f
#define ISLAND_GRASS_ROOTS -.035f,.01f,-.012f,0.0f,.025f,-.02f,.04f
#define ISLAND_GRASS_ROOT_WIDTH .045f
#define ISLAND_GRASS_TIP_WIDTH .003f
// Moist-bank rush-like ribbons are taller, more upright and tighter at the
// roots. These are visual archetypes for landward banks, not emergent plants.
#define ISLAND_BANK_GRASS_HEIGHTS .94f,.79f,.99f,.86f,.92f,.76f,.96f
#define ISLAND_BANK_GRASS_LEAN -.17f,-.10f,-.045f,.02f,.07f,.12f,.18f
#define ISLAND_BANK_GRASS_ROOTS -.10f,-.065f,-.032f,0.0f,.035f,.07f,.10f
#define ISLAND_BANK_GRASS_ROOT_WIDTH .025f
#define ISLAND_BANK_GRASS_TIP_WIDTH .0025f
#define ISLAND_BANK_CARD_HALF_WIDTHS .13f,.16f,.19f
#define ISLAND_BANK_CARD_HEIGHTS .62f,.85f,1.10f
// Bound the shader's maximum horizontal wind displacement at a bank.
#define ISLAND_BANK_WIND_DISPLACEMENT .25f
#define ISLAND_BANK_WIND_PER_SPEED .315f
#endif
