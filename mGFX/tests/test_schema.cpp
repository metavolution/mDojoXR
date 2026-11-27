#include "mgfx/pbr/RenderSchemaValidator.h"
#include <iostream>
#include <exception>

#ifndef MGFX_TEST_ANDROID_POST_SHADERS
#define MGFX_TEST_ANDROID_POST_SHADERS 1
#endif
#ifndef MGFX_TEST_IMPLICIT_GBUFFER
#define MGFX_TEST_IMPLICIT_GBUFFER 1
#endif

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Usage: " << argv[0] << " <shader_dir> <spv_dir>\n";
        return 1;
    }
    try {
        mgfx::pbr::validateShaderContractOrThrow(argv[1], argv[2], {
            .androidPostShaders = MGFX_TEST_ANDROID_POST_SHADERS != 0,
            .implicitGBuffer = MGFX_TEST_IMPLICIT_GBUFFER != 0,
        });
        std::cout << "All schema parity tests passed.\n";
    } catch (const std::exception& e) {
        std::cerr << "Validation failed: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
