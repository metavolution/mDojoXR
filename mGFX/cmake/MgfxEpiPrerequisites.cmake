# The current canonical source tree is epiC/src/epi. Standalone worlds and
# device-free contracts do not require its live production adapters.
include_guard(GLOBAL)

function(mgfx_require_epi_domain source_root)
    set(_epi_root "${source_root}/epiC")
    set(_required
        src/epi/core/complex.hpp
        src/epi/core/vec.hpp
        src/epi/core/execution_resilience.hpp
        src/epi/seed/sdf.hpp
        src/epi/backend/gpu_types.hpp
        src/epi/backend/seed_image_input.hpp
        src/epi/backend/seed_image_decode.hpp
        src/epi/backend/seed_image_decode_status.hpp
        src/epi/backend/seed_image_path_policy.hpp
        src/epi/io/bounded_text.hpp
        src/epi/io/sha256.hpp
        src/epi/mode/visual_mode.hpp
        src/epi/mode/pattern_mirror.hpp
        src/epi/mode/mode_runtime_bridge.hpp
        src/epi/presets/pattern_presets.hpp
        src/epi/pipeline/canonical_feedback_producer.hpp
        src/epi/pipeline/feedback_checkpoint.hpp
        src/epi/pipeline/feedback_delivery.hpp
        src/epi/presentation/vulkan_feedback_external_transport.hpp
        tools/codegen_runtime.cpp)
    set(_missing)
    foreach(_path IN LISTS _required)
        if(NOT EXISTS "${_epi_root}/${_path}")
            list(APPEND _missing "epiC/${_path}")
        endif()
    endforeach()
    if(_missing)
        list(JOIN _missing "\n  " _details)
        message(FATAL_ERROR "Sculpture domain requires the checkout-local epiC sources. Missing:\n  ${_details}")
    endif()
endfunction()

function(mgfx_require_epi_parent source_root)
    mgfx_require_epi_domain("${source_root}")
    # Headers live under src/epi; the legacy bridge implementations live under
    # src/pipeline and src/presentation. Existence is only source admission: their
    # producer/transport APIs still need to match current ownership contracts.
    set(_missing)
    foreach(_implementation IN ITEMS
            src/pipeline/canonical_feedback_producer.cpp
            src/presentation/vulkan_feedback_presenter.cpp
            src/presentation/vulkan_feedback_external_transport.cpp)
        if(NOT EXISTS "${source_root}/epiC/${_implementation}")
            list(APPEND _missing "epiC/${_implementation}")
        endif()
    endforeach()
    if(_missing)
        list(JOIN _missing "\n  " _details)
        message(FATAL_ERROR
            "Full epiC integration requires these bridge implementation sources:\n  ${_details}\n"
            "Headers under src/epi are not proof of implementation or API compatibility. MGFX_BUILD_SCULPTURE_DOMAIN, standalone worlds and the optional current native feedback producer are independently available.")
    endif()
endfunction()
