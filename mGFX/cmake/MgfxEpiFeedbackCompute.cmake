# The strict OpenCL producer is usable without the renderer or sculpture app.
# Full flagship integration and the independent producer option share this owner.
include_guard(GLOBAL)

function(mgfx_add_epi_feedback_compute epi_root)
    if(TARGET epi_feedback_compute)
        return()
    endif()
    if(NOT EPI2_GENERATE_MATH_TARGET)
        message(FATAL_ERROR "epiC feedback compute requires generated math setup")
    endif()
    if(NOT TARGET OpenCL::OpenCL OR NOT TARGET ${EPI2_GENERATE_MATH_TARGET})
        message(FATAL_ERROR "epiC feedback compute requires OpenCL and generated math")
    endif()
    add_library(epi_feedback_compute STATIC "${epi_root}/src/pipeline/canonical_feedback_producer.cpp")
    add_library(epiC::feedback_compute ALIAS epi_feedback_compute)
    target_include_directories(epi_feedback_compute PUBLIC
        "${EPI2_GENERATED_INCLUDE_DIR}" "${epi_root}/src")
    target_compile_features(epi_feedback_compute PUBLIC cxx_std_23)
    target_compile_definitions(epi_feedback_compute PUBLIC EPI_OPENCL_NO_GL_INTEROP=1
        EPI2_GENERATED_KERNEL_DIR="${EPI2_GENERATED_KERNEL_DIR}"
        EPI2_RESOURCE_ROOT="${epi_root}")
    target_compile_definitions(epi_feedback_compute PRIVATE HAVE_OPENCL=1)
    target_link_libraries(epi_feedback_compute PRIVATE OpenCL::OpenCL)
    add_dependencies(epi_feedback_compute ${EPI2_GENERATE_MATH_TARGET})
endfunction()
