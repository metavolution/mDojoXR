// The isolated decoder fixture supplies stb once instead of linking the full
// glTF loader. Only PNG decoding is qualified by this fixture.
#define STBI_ONLY_PNG
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
