# Shared epiC sculpture value, authoring, composition and control layers.
# Include only after parent/generated math and the shared resources target exist.
include_guard(GLOBAL)

if(NOT TARGET epiC::sculpt_resources)
    message(FATAL_ERROR "MgfxEpiDomain.cmake requires epiC::sculpt_resources")
endif()
if(NOT EPI_SCULPT_INCLUDE_DIR OR NOT EPI2_GENERATED_INCLUDE_DIR OR
   NOT EPI2_GENERATE_MATH_TARGET)
    message(FATAL_ERROR
        "MgfxEpiDomain.cmake requires the parent include directory and generated math setup")
endif()
if(NOT TARGET ${EPI2_GENERATE_MATH_TARGET})
    message(FATAL_ERROR
        "MgfxEpiDomain.cmake requires generated math target ${EPI2_GENERATE_MATH_TARGET}")
endif()

get_filename_component(_mgfx_epi_domain_dir
    "${CMAKE_CURRENT_LIST_DIR}/../../3dEpiSculpTMorph" ABSOLUTE)

function(_mgfx_epi_domain_setup target language_level)
    target_include_directories(${target} PUBLIC
        "${_mgfx_epi_domain_dir}"
        "${EPI_SCULPT_INCLUDE_DIR}"
        "${EPI2_GENERATED_INCLUDE_DIR}")
    target_compile_features(${target} PUBLIC cxx_std_${language_level})
    add_dependencies(${target} ${EPI2_GENERATE_MATH_TARGET})
endfunction()

add_library(epi_sculpt_math_catalog STATIC
    "${_mgfx_epi_domain_dir}/SculptureFractalCatalog.cpp")
add_library(epiC::sculpt_math_catalog ALIAS epi_sculpt_math_catalog)
_mgfx_epi_domain_setup(epi_sculpt_math_catalog 20)

add_library(epi_sculpt_schema STATIC
    "${_mgfx_epi_domain_dir}/SculptureProgramSchema.cpp")
add_library(epiC::sculpt_schema ALIAS epi_sculpt_schema)
_mgfx_epi_domain_setup(epi_sculpt_schema 20)
target_link_libraries(epi_sculpt_schema PUBLIC epiC::sculpt_math_catalog)

add_library(epi_sculpt_authoring STATIC
    "${_mgfx_epi_domain_dir}/SculptureSerializer.cpp"
    "${_mgfx_epi_domain_dir}/SculptureCanonicalCaptureRestore.cpp"
    "${_mgfx_epi_domain_dir}/SculpturePresets.cpp"
    "${_mgfx_epi_domain_dir}/SculpturePresetLibrary.cpp"
    "${_mgfx_epi_domain_dir}/SculptureWorldRecipe.cpp"
    "${_mgfx_epi_domain_dir}/SculptureModeProjection.cpp"
    "${_mgfx_epi_domain_dir}/SculptureMorphChoreographer.cpp"
    "${_mgfx_epi_domain_dir}/SculptureModulationRoutes.cpp"
    "${_mgfx_epi_domain_dir}/SculptureModulationTransfer.cpp")
add_library(epiC::sculpt_authoring ALIAS epi_sculpt_authoring)
_mgfx_epi_domain_setup(epi_sculpt_authoring 23)
target_link_libraries(epi_sculpt_authoring PUBLIC
    epiC::sculpt_schema epiC::sculpt_resources)

add_library(epi_sculpt_composition STATIC
    "${_mgfx_epi_domain_dir}/SculptureParameterSources.cpp"
    "${_mgfx_epi_domain_dir}/SculptureMorphSpace.cpp"
    "${_mgfx_epi_domain_dir}/SculpturePerformanceDeck.cpp"
    "${_mgfx_epi_domain_dir}/SculptureMacroAutomation.cpp")
add_library(epiC::sculpt_composition ALIAS epi_sculpt_composition)
_mgfx_epi_domain_setup(epi_sculpt_composition 23)
target_link_libraries(epi_sculpt_composition PUBLIC epiC::sculpt_authoring)

add_library(epi_sculpt_control STATIC
    "${_mgfx_epi_domain_dir}/SculptureControlSession.cpp"
    "${_mgfx_epi_domain_dir}/SculptureModulationEngine.cpp"
    "${_mgfx_epi_domain_dir}/SculptureAudioModulation.cpp"
    "${_mgfx_epi_domain_dir}/SculptureAudioResonance.cpp")
add_library(epiC::sculpt_control ALIAS epi_sculpt_control)
_mgfx_epi_domain_setup(epi_sculpt_control 23)
target_link_libraries(epi_sculpt_control PUBLIC epiC::sculpt_composition)
