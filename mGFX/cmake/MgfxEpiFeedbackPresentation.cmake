# Vulkan feedback presentation is independent of the OpenCL producer and the
# sculpture application. All consumers share this single source owner.
include_guard(GLOBAL)

function(mgfx_add_epi_feedback_presentation epi_root)
    get_filename_component(_epi_root "${epi_root}" REALPATH)
    if(TARGET mgfx_epi_feedback_presenter)
        get_target_property(_registered_root mgfx_epi_feedback_presenter MGFX_EPI_SOURCE_ROOT)
        if(NOT _registered_root STREQUAL _epi_root)
            message(FATAL_ERROR "epiC feedback presentation already registered from ${_registered_root}, not ${_epi_root}")
        endif()
        return()
    endif()
    if(NOT TARGET mGFX::vk)
        message(FATAL_ERROR "epiC feedback presentation requires the mGFX Vulkan backend")
    endif()
    add_library(mgfx_epi_feedback_presenter STATIC
        "${_epi_root}/src/presentation/vulkan_feedback_presenter.cpp"
        "${_epi_root}/src/presentation/vulkan_feedback_external_transport.cpp")
    add_library(epiC::feedback_presentation ALIAS mgfx_epi_feedback_presenter)
    set_property(TARGET mgfx_epi_feedback_presenter PROPERTY MGFX_EPI_SOURCE_ROOT "${_epi_root}")
    target_include_directories(mgfx_epi_feedback_presenter PUBLIC "${_epi_root}/src")
    target_link_libraries(mgfx_epi_feedback_presenter PUBLIC mGFX::vk)
    target_compile_features(mgfx_epi_feedback_presenter PUBLIC cxx_std_23)
endfunction()
