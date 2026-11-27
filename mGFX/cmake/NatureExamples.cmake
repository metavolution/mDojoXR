# Explicit optional consumers; no Forest room, OpenCL or scientific integration.
include_guard(GLOBAL)

set(_nature_forest "${CMAKE_CURRENT_LIST_DIR}/../../3dEpiSculpTMorph/forest_opus")
foreach(_source ForestOpusNoise.cpp ForestOpusGeometry.cpp ForestOpusHerbGeometry.cpp)
    if(NOT EXISTS "${_nature_forest}/${_source}")
        message(FATAL_ERROR "Nature geometry requires checkout-local ${_nature_forest}/${_source}")
    endif()
endforeach()
add_library(epi_nature_geometry STATIC
    "${_nature_forest}/ForestOpusNoise.cpp"
    "${_nature_forest}/ForestOpusGeometry.cpp"
    "${_nature_forest}/ForestOpusHerbGeometry.cpp")
add_library(mGFX::nature_geometry ALIAS epi_nature_geometry)
target_include_directories(epi_nature_geometry PUBLIC "${_nature_forest}")
target_compile_features(epi_nature_geometry PUBLIC cxx_std_23)
target_compile_options(epi_nature_geometry PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)

if(MGFX_BUILD_NATURE_EXAMPLES)
    add_executable(epi_nature_export_obj examples/nature_geometry/export_obj.cpp)
    target_link_libraries(epi_nature_export_obj PRIVATE mGFX::nature_geometry)
    if(MGFX_BUILD_TESTS)
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND)
            add_test(NAME NatureObjExport COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/nature_geometry/test_export.py"
                "$<TARGET_FILE:epi_nature_export_obj>"
                "${CMAKE_CURRENT_BINARY_DIR}/nature-export-test")
            set_tests_properties(NatureObjExport PROPERTIES LABELS "mgfx-nature;mgfx-cpu")
        endif()
    endif()
    if(MGFX_BUILD_BACKEND)
        add_executable(mgfx_demo_nature_geometry examples/nature_geometry/native.cpp)
        target_link_libraries(mgfx_demo_nature_geometry PRIVATE mGFX::nature_material mGFX::nature_geometry)
        add_executable(mgfx_demo_nature_wind_temporal examples/nature_geometry/wind_temporal.cpp)
        target_link_libraries(mgfx_demo_nature_wind_temporal PRIVATE mGFX::vk mGFX::nature_geometry)
        foreach(_target mgfx_demo_nature_geometry mgfx_demo_nature_wind_temporal)
            target_compile_definitions(${_target} PRIVATE
                MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
                MGFX_NATURE_SHADER_DIR="${MGFX_SHADER_BIN_DIR}")
            add_dependencies(${_target} mgfx_shaders)
        endforeach()
    endif()
endif()

if(MGFX_BUILD_NATURE_RAY_LAB)
    add_executable(mgfx_demo_nature_ray_shadow
        examples/nature_geometry/ray_shadow.cpp examples/nature_geometry/RayShadowLab.cpp)
    target_link_libraries(mgfx_demo_nature_ray_shadow PRIVATE mGFX::nature_geometry mGFX::vk)
    target_compile_definitions(mgfx_demo_nature_ray_shadow PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_NATURE_SHADER_DIR="${MGFX_SHADER_BIN_DIR}")
    set(_ray_lab_spv "${MGFX_SHADER_BIN_DIR}/nature_ray_shadow_lab.comp.spv")
    mgfx_compile_shader(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/nature_ray_shadow_lab.comp"
        OUTPUT "${_ray_lab_spv}" OUT_RECEIPT _ray_lab_receipt
        INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
                            "${CMAKE_CURRENT_SOURCE_DIR}/include"
        COMMENT "glslc nature_ray_shadow_lab.comp (optional laboratory)")
    add_custom_target(mgfx_nature_ray_shader DEPENDS "${_ray_lab_spv}" ${_ray_lab_receipt})
    add_dependencies(mgfx_demo_nature_ray_shadow mgfx_shaders mgfx_nature_ray_shader)
endif()
