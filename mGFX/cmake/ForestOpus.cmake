# Optional checkout-local Forest Opus room, using the production renderer.
include_guard(GLOBAL)

if(NOT MGFX_BUILD_BACKEND)
    message(FATAL_ERROR "MGFX_BUILD_FOREST_OPUS requires MGFX_BUILD_BACKEND=ON")
endif()

find_package(OpenCL QUIET)
get_filename_component(_forest_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(_forest_dir "${_forest_root}/3dEpiSculpTMorph/forest_opus")
add_executable(mgfx_demo_forest_lichtung_02_opus
    "${CMAKE_CURRENT_SOURCE_DIR}/demo/forest_lichtung_02_opus/main.cpp"
    "${_forest_dir}/ForestOpusNoise.cpp"
    "${_forest_dir}/ForestOpusGeometry.cpp"
    "${_forest_dir}/ForestOpusHerbGeometry.cpp"
    "${_forest_dir}/ForestOpusLandscapeGeometry.cpp"
    "${_forest_dir}/ForestOpusFields.cpp"
    "${_forest_dir}/ForestOpusSurface.cpp"
    "${_forest_dir}/ForestOpusRockApron.cpp"
    "${_forest_dir}/ForestOpusEcology.cpp"
    "${_forest_dir}/ForestOpusFlurry.cpp"
    "${_forest_dir}/ForestOpusFlurryProducer.cpp"
    "${_forest_dir}/ForestOpusBiome.cpp"
    "${_forest_dir}/ForestOpusPhenology.cpp"
    "${_forest_dir}/ForestOpusLod.cpp"
    "${_forest_dir}/ForestOpusWind.cpp"
    "${_forest_dir}/ForestOpusPlantCommunity.cpp"
    "${_forest_dir}/ForestOpusPollinators.cpp"
    "${_forest_dir}/ForestOpusRenderBridge.cpp")
target_include_directories(mgfx_demo_forest_lichtung_02_opus PRIVATE "${_forest_dir}")
target_compile_features(mgfx_demo_forest_lichtung_02_opus PRIVATE cxx_std_23)
target_compile_definitions(mgfx_demo_forest_lichtung_02_opus PRIVATE
    FOREST_OPUS_RESOURCE_ROOT="${_forest_root}"
    FOREST_OPUS_PRODUCTION_WINDING=1
    MGFX_FOREST_SHADER_DIR="${MGFX_SHADER_BIN_DIR}"
    MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
    MGFX_DEMO_FONT_PATH="${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/default.ttf")
target_compile_options(mgfx_demo_forest_lichtung_02_opus PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
target_link_libraries(mgfx_demo_forest_lichtung_02_opus PRIVATE mGFX::vk mGFX::dep_stb)
if(OpenCL_FOUND)
    target_link_libraries(mgfx_demo_forest_lichtung_02_opus PRIVATE OpenCL::OpenCL)
    target_compile_definitions(mgfx_demo_forest_lichtung_02_opus PRIVATE
        FOREST_OPUS_HAS_OPENCL=1 CL_USE_DEPRECATED_OPENCL_1_2_APIS)
else()
    target_compile_definitions(mgfx_demo_forest_lichtung_02_opus PRIVATE FOREST_OPUS_HAS_OPENCL=0)
endif()
add_dependencies(mgfx_demo_forest_lichtung_02_opus mgfx_shaders)
