# Current epiC producer island, independent of legacy flagship implementations.
# The host retains command submission, acceptance, completion and image lifetime.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/MgfxEpiCodegen.cmake")

function(mgfx_add_epi_native_feedback epi_root)
    if(TARGET mgfx_epi_native_feedback)
        return()
    endif()
    if(NOT TARGET Vulkan::Vulkan OR NOT COMMAND mgfx_compile_shader)
        message(FATAL_ERROR "Native epiC feedback requires Vulkan::Vulkan and MgfxShader.cmake")
    endif()
    get_filename_component(epi_root "${epi_root}" ABSOLUTE)
    set(producer "${epi_root}/src/epi/presentation/vulkan/canonical_feedback_field.cpp")
    set(generator "${epi_root}/tools/codegen_runtime.cpp")
    set(generator_header "${epi_root}/tools/canonical_vulkan_codegen.hpp")
    set(inputs)
    foreach(name IN ITEMS canonical_seed.comp canonical_feedback.comp
            canonical_math.glsl canonical_feedback_parameters.glsl
            canonical_transform.glsl canonical_transform_map.comp)
        list(APPEND inputs "${epi_root}/shaders/vulkan/${name}")
    endforeach()
    foreach(required IN ITEMS "${producer}" "${generator}" "${generator_header}" ${inputs})
        if(NOT EXISTS "${required}")
            message(FATAL_ERROR "Native epiC feedback requires checkout source: ${required}")
        endif()
    endforeach()

    mgfx_require_epi_codegen("${epi_root}" generator_target)

    set(generated_dir "${CMAKE_CURRENT_BINARY_DIR}/epi-native-feedback/generated")
    set(shader_dir "${CMAKE_CURRENT_BINARY_DIR}/epi-native-feedback/shaders")
    set(generated)
    foreach(stage IN ITEMS seed feedback feedback_grid transform_map
            feedback_diagnostic feedback_grid_diagnostic)
        list(APPEND generated "${generated_dir}/canonical_${stage}.comp")
    endforeach()
    # One invocation publishes all six generated sources. Do not create one
    # competing writer per output or use epiC's separate window/runtime build.
    add_custom_command(OUTPUT ${generated}
        COMMAND ${CMAKE_COMMAND} -E make_directory "${generated_dir}" "${shader_dir}"
        COMMAND $<TARGET_FILE:${generator_target}>
            --vulkan "${epi_root}" "${generated_dir}"
        DEPENDS ${generator_target} "${generator_header}" ${inputs}
        COMMENT "Generate canonical epiC Vulkan feedback sources"
        VERBATIM)

    set(outputs)
    set(receipts)
    foreach(stage IN ITEMS seed feedback feedback_grid feedback_diagnostic feedback_grid_diagnostic)
        foreach(precision IN ITEMS fp16 fp32)
            if(precision STREQUAL "fp16")
                set(half 1)
            else()
                set(half 0)
            endif()
            set(output "${shader_dir}/canonical_${stage}_${precision}.comp.spv")
            mgfx_compile_shader(SOURCE "${generated_dir}/canonical_${stage}.comp"
                OUTPUT "${output}" OUT_RECEIPT receipt
                DEFINITIONS "CANONICAL_HALF=${half}"
                INCLUDE_DIRECTORIES "${epi_root}/shaders/vulkan"
                COMMENT "glslc canonical epiC ${stage} ${precision}")
            list(APPEND outputs "${output}")
            list(APPEND receipts ${receipt})
        endforeach()
    endforeach()
    set(output "${shader_dir}/canonical_transform_map.comp.spv")
    mgfx_compile_shader(SOURCE "${generated_dir}/canonical_transform_map.comp"
        OUTPUT "${output}" OUT_RECEIPT receipt
        INCLUDE_DIRECTORIES "${epi_root}/shaders/vulkan"
        COMMENT "glslc canonical epiC transform map")
    list(APPEND outputs "${output}")
    list(APPEND receipts ${receipt})
    add_custom_target(mgfx_epi_native_feedback_shaders DEPENDS ${outputs} ${receipts})

    add_library(mgfx_epi_native_feedback STATIC "${producer}")
    add_library(epiC::native_feedback ALIAS mgfx_epi_native_feedback)
    target_include_directories(mgfx_epi_native_feedback PUBLIC "${epi_root}/src")
    target_compile_features(mgfx_epi_native_feedback PUBLIC cxx_std_23)
    target_link_libraries(mgfx_epi_native_feedback PUBLIC Vulkan::Vulkan)
    add_dependencies(mgfx_epi_native_feedback mgfx_epi_native_feedback_shaders)
    # Consumers choose the runtime root explicitly when constructing the field.
    # These are build-tree properties, not an installed renderer-package claim.
    set_target_properties(mgfx_epi_native_feedback PROPERTIES
        MGFX_EPI_NATIVE_SHADER_DIRECTORY "${shader_dir}"
        MGFX_EPI_NATIVE_SHADER_OUTPUTS "${outputs}")
endfunction()
