# epiC reusable application boundary ------------------------------------------
#
# Included after the epiC program/producer/render-bridge layers exist. Keeping
# this composition outside MGFX_BUILD_DEMO makes alternate hosts link the same
# runtime instead of copying presentation .cpp files into every executable.
# These are build-tree libraries. Runtime assets are resolved by the
# composition-root resource recipe rather than target-local path macros.
include_guard(GLOBAL)

if(NOT OpenCL_FOUND)
    return()
endif()

# Fail at the composition boundary with the missing prerequisite identified,
# rather than treating a misspelled or unregistered dependency as a library.
foreach(_mgfx_epi_required_target IN ITEMS
        OpenCL::OpenCL
        mgfx_epi_sculpt_render_bridge
        epiC::sculpt_control
        epiC::sculpt_resources
        epiC::experiment_runtime
        epiC::audio
        epiC::midi
        mgfx_shaders)
    if(NOT TARGET ${_mgfx_epi_required_target})
        message(FATAL_ERROR
            "MgfxEpiApplication.cmake requires target ${_mgfx_epi_required_target}; register the epiC integration dependencies before including this module")
    endif()
endforeach()
unset(_mgfx_epi_required_target)

get_filename_component(_mgfx_epi_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(_mgfx_epi_app_dir "${_mgfx_epi_root}/3dEpiSculpTMorph")

# Resource/presentation machinery, with no SculptureApplication dependency.
# Standalone hosts can reuse the native presentation island and optical layer
# without the flagship command, MIDI/audio, preset-session or frame-loop policy.
add_library(mgfx_epi_sculpt_presentation STATIC
    "${_mgfx_epi_app_dir}/SculpturePresentationHost.cpp"
    "${_mgfx_epi_app_dir}/SculpturePresentationDirector.cpp"
    "${_mgfx_epi_app_dir}/SculptureImplicitObservationSession.cpp"
    "${_mgfx_epi_app_dir}/ImplicitFrameProducer.cpp"
    "${_mgfx_epi_app_dir}/ImplicitExternalImageTransport.cpp"
    "${_mgfx_epi_app_dir}/ImplicitSequenceExporter.cpp"
)
add_library(epiC::presentation ALIAS mgfx_epi_sculpt_presentation)
target_link_libraries(mgfx_epi_sculpt_presentation
    PUBLIC mgfx_epi_sculpt_render_bridge
    PRIVATE OpenCL::OpenCL)
target_compile_features(mgfx_epi_sculpt_presentation PUBLIC cxx_std_23)

# One lifecycle/state owner, organized into implementation responsibilities.
# No translation unit below creates a second scheduler or facade instance.
add_library(mgfx_epi_sculpt_app STATIC
    "${_mgfx_epi_app_dir}/SculptureDevicePresentationBindings.cpp"
    "${_mgfx_epi_app_dir}/SculptureApplication.cpp"
    "${_mgfx_epi_app_dir}/SculptureApplicationCommands.cpp"
    "${_mgfx_epi_app_dir}/SculptureApplicationPresets.cpp"
    "${_mgfx_epi_app_dir}/SculptureApplicationPersistence.cpp"
    "${_mgfx_epi_app_dir}/SculptureApplicationSimulation.cpp"
    "${_mgfx_epi_app_dir}/SculptureApplicationProduction.cpp"
    "${_mgfx_epi_app_dir}/SculptureApplicationPresentation.cpp"
    "${_mgfx_epi_app_dir}/SculptureApplicationFrame.cpp"
    "${_mgfx_epi_app_dir}/SculptureApplicationHud.cpp"
    "${_mgfx_epi_app_dir}/SculptureFrameContext.h"
)
add_library(epiC::application ALIAS mgfx_epi_sculpt_app)
target_link_libraries(mgfx_epi_sculpt_app
    PUBLIC epiC::presentation epiC::sculpt_control epiC::sculpt_resources
    PRIVATE epiC::audio epiC::midi epiC::experiment_runtime OpenCL::OpenCL)
target_compile_features(mgfx_epi_sculpt_app PUBLIC cxx_std_23)
# The application configures the engine with this shader asset directory. Keep
# the generation dependency with that consumer, not only with one entrypoint.
add_dependencies(mgfx_epi_sculpt_app mgfx_shaders)
