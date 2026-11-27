# Application-owned experiment flow and concrete native composition.
#
# runtime -> render bridge -> program/producer/transport capabilities
#
# A renderer adapter must not depend back on its factory/coordinator. Alternate
# hosts link this target to use the same registry and companion lifetime policy;
# MGFX_BUILD_DEMO only controls executable entrypoints, not this capability.
include_guard(GLOBAL)

get_filename_component(_mgfx_experiment_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(_mgfx_experiment_dir "${_mgfx_experiment_root}/3dEpiSculpTMorph")

add_library(mgfx_epi_experiment_runtime STATIC
    "${_mgfx_experiment_dir}/ExperimentRouteFactory.cpp"
    "${_mgfx_experiment_dir}/ExperimentRuntimeCoordinator.cpp"
    "${_mgfx_experiment_dir}/ExperimentEnvironmentCompanion.cpp")
add_library(epiC::experiment_runtime ALIAS mgfx_epi_experiment_runtime)
target_link_libraries(mgfx_epi_experiment_runtime PUBLIC mgfx_epi_sculpt_render_bridge)
target_compile_features(mgfx_epi_experiment_runtime PUBLIC cxx_std_23)
