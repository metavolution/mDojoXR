# Generate the CPU and OpenCL math consumed by the canonical epiC integration.
# source_root is the workspace root containing epiC; binary_root is the caller's
# build directory. The generator's first argument is the epiC source root.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/MgfxEpiCodegen.cmake")

function(mgfx_configure_epi_generated_math source_root binary_root)
    set(_epi_source_root "${source_root}/epiC")
    set(_generated_dir "${binary_root}/generated/epi")
    mgfx_require_epi_codegen("${_epi_source_root}" _generator)
    set(_generate_target mgfx_epi_generate_math)

    set(_generated_outputs
        "${_generated_dir}/epi/transform/generated_inner_math.hpp"
        "${_generated_dir}/generated_inner_math.cl"
        "${_generated_dir}/generated_color_math.cl"
        "${_generated_dir}/generated_seed_math.cl")
    add_custom_command(
        OUTPUT ${_generated_outputs}
        COMMAND $<TARGET_FILE:${_generator}> "${_epi_source_root}" "${_generated_dir}"
        DEPENDS ${_generator} "${_epi_source_root}/src/epi/transform/inner_descriptor.hpp"
        COMMENT "Generating epiC CPU and OpenCL math"
        VERBATIM)
    add_custom_target(${_generate_target} DEPENDS ${_generated_outputs})

    set(EPI2_GENERATED_INCLUDE_DIR "${_generated_dir}" PARENT_SCOPE)
    set(EPI2_GENERATED_KERNEL_DIR "${_generated_dir}" PARENT_SCOPE)
    set(EPI2_GENERATE_MATH_TARGET "${_generate_target}" PARENT_SCOPE)
endfunction()
