# A small, optional application target for the in-project Water Methods room.
# It uses the production Vulkan renderer and does not require the parent epiC
# application or the donor renderer.
include_guard(GLOBAL)

if(NOT MGFX_BUILD_BACKEND)
    message(FATAL_ERROR "MGFX_BUILD_WATER_METHODS requires MGFX_BUILD_BACKEND=ON")
endif()

find_package(OpenCL REQUIRED)

get_filename_component(_water_methods_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(_water_methods_dir "${_water_methods_root}/3dEpiSculpTMorph")
add_executable(demo_water_methods
    "${_water_methods_dir}/water_methods_demo.cpp"
    "${_water_methods_dir}/WaterMethodsSolvers.cpp"
    "${_water_methods_dir}/WaterMethodsStage.cpp"
    "${_water_methods_dir}/ExperimentResourceExternalTransport.cpp")
target_include_directories(demo_water_methods PRIVATE "${_water_methods_dir}")
target_compile_features(demo_water_methods PRIVATE cxx_std_23)
target_compile_definitions(demo_water_methods PRIVATE
    CL_TARGET_OPENCL_VERSION=300
    EPI_OPENCL_NO_GL_INTEROP=1
    MGFX_WATER_METHODS_RESOURCE_ROOT="${_water_methods_root}"
    MGFX_WATER_METHODS_SHADER_DIR="${MGFX_SHADER_BIN_DIR}")
target_link_libraries(demo_water_methods PRIVATE mGFX::vk mGFX::dep_stb OpenCL::OpenCL)
add_dependencies(demo_water_methods mgfx_shaders)
