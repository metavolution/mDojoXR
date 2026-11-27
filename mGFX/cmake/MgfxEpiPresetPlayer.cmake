# The preset player is a renderer-independent OpenCL producer. Its generated
# math is owned by the same generation target as the canonical producer.
include_guard(GLOBAL)

function(mgfx_add_epi_preset_player epi_root)
    get_filename_component(_epi_root "${epi_root}" REALPATH)
    if(TARGET epi_preset_player)
        get_target_property(_registered_root epi_preset_player MGFX_EPI_SOURCE_ROOT)
        if(NOT _registered_root STREQUAL _epi_root)
            message(FATAL_ERROR "epiC preset player already registered from ${_registered_root}, not ${_epi_root}")
        endif()
        return()
    endif()
    if(NOT EPI2_GENERATE_MATH_TARGET)
        message(FATAL_ERROR "epiC preset player requires generated math setup")
    endif()
    if(NOT TARGET OpenCL::OpenCL OR NOT TARGET ${EPI2_GENERATE_MATH_TARGET})
        message(FATAL_ERROR "epiC preset player requires OpenCL and generated math")
    endif()
    add_library(epi_preset_player STATIC
        "${_epi_root}/src/epi/pipeline/opencl_preset_player.cpp"
        "${_epi_root}/src/epi/backend/opencl_device_admission.cpp")
    add_library(epiC::preset_player ALIAS epi_preset_player)
    set_property(TARGET epi_preset_player PROPERTY MGFX_EPI_SOURCE_ROOT "${_epi_root}")
    target_include_directories(epi_preset_player PUBLIC
        "${EPI2_GENERATED_INCLUDE_DIR}" "${_epi_root}/src")
    target_compile_features(epi_preset_player PUBLIC cxx_std_23)
    target_compile_definitions(epi_preset_player PUBLIC EPI_OPENCL_NO_GL_INTEROP=1
        EPI2_GENERATED_KERNEL_DIR="${EPI2_GENERATED_KERNEL_DIR}"
        EPI2_RESOURCE_ROOT="${_epi_root}")
    target_compile_definitions(epi_preset_player PRIVATE HAVE_OPENCL=1)
    target_link_libraries(epi_preset_player PRIVATE OpenCL::OpenCL)
    add_dependencies(epi_preset_player ${EPI2_GENERATE_MATH_TARGET})
endfunction()
