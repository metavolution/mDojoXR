# Optional OpenCL producer and Vulkan host, independent of the parent epi app.
include_guard(GLOBAL)

if(NOT MGFX_BUILD_BACKEND)
    message(FATAL_ERROR "MGFX_BUILD_VOLCANIC_WORLD requires MGFX_BUILD_BACKEND=ON")
endif()

find_package(OpenCL REQUIRED)
get_filename_component(_volcanic_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(_volcanic_producer "${_volcanic_root}/3dEpiSculpTMorph/volcanic_alien")
set(_volcanic_demo "${_volcanic_root}/mGFX/demo/volcanic_alien")
add_executable(mgfx_demo_volcanic_alien
    "${_volcanic_demo}/main.cpp"
    "${_volcanic_demo}/stb_image_write.cpp"
    "${_volcanic_producer}/VolcanicProducer.cpp")
target_include_directories(mgfx_demo_volcanic_alien PRIVATE "${_volcanic_producer}")
target_compile_features(mgfx_demo_volcanic_alien PRIVATE cxx_std_20)
target_compile_definitions(mgfx_demo_volcanic_alien PRIVATE
    CL_USE_DEPRECATED_OPENCL_1_2_APIS
    VOLCANIC_RESOURCE_ROOT="${_volcanic_root}"
    MGFX_VOLCANIC_STB_LOCAL=1
    MGFX_FOREST_SHADER_DIR="${MGFX_SHADER_BIN_DIR}"
    MGFX_DEMO_SHADER_DIR="${_volcanic_root}/mGFX/shaders"
    MGFX_DEMO_FONT_PATH="${_volcanic_root}/mGFX/assets/fonts/Roboto-Medium.ttf")
target_link_libraries(mgfx_demo_volcanic_alien PRIVATE mGFX::vk mGFX::dep_stb OpenCL::OpenCL)
add_dependencies(mgfx_demo_volcanic_alien mgfx_shaders)
