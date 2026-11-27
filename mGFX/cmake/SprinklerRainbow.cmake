# Standalone experiment consumer: no flagship feedback runtime, audio, generated
# canonical math or experimental renderer is required by this route.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/MgfxSculptureContracts.cmake")
mgfx_add_sculpture_resources()
find_package(OpenCL REQUIRED)
get_filename_component(_sprinkler_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(_sprinkler_app "${_sprinkler_root}/3dEpiSculpTMorph")

add_library(epi_sprinkler_rainbow STATIC
    "${_sprinkler_app}/ExperimentCatalog.cpp"
    "${_sprinkler_app}/ExperimentResourceManifest.cpp"
    "${_sprinkler_app}/ExperimentResourceDelivery.cpp"
    "${_sprinkler_app}/ExperimentCaptureProvenance.cpp"
    "${_sprinkler_app}/ExperimentParticleAbi.cpp"
    "${_sprinkler_app}/ExperimentMistFieldAbi.cpp"
    "${_sprinkler_app}/ExperimentMistVolumeGpuAbi.cpp"
    "${_sprinkler_app}/ExperimentImpactSprinkler.cpp"
    "${_sprinkler_app}/ExperimentImpactSprinklerGpuAbi.cpp"
    "${_sprinkler_app}/ExperimentSprinklerObservation.cpp"
    "${_sprinkler_app}/ExperimentSprinklerDiagnostics.cpp"
    "${_sprinkler_app}/ExperimentMistDeposition.cpp"
    "${_sprinkler_app}/ExperimentObservables.cpp"
    "${_sprinkler_app}/CoreOpenClDispatcherBase.cpp"
    "${_sprinkler_app}/ExperimentGroundWetnessOpenClDispatcher.cpp"
    "${_sprinkler_app}/ExperimentParticleOpenClDispatcher.cpp"
    "${_sprinkler_app}/ExperimentResourceOpenClDispatcher.cpp"
    "${_sprinkler_app}/ExperimentResourceExternalTransport.cpp"
    "${_sprinkler_app}/ExperimentResourceExternalComputeRing.cpp"
    "${_sprinkler_app}/ExperimentSprinklerProducer.cpp"
    "${_sprinkler_app}/ExperimentSprinklerObserver.cpp"
    "${_sprinkler_app}/ExperimentSprinklerRenderBridge.cpp"
    "${_sprinkler_app}/ExperimentParticleRenderBridge.cpp"
    "${_sprinkler_app}/ExperimentGroundWetnessRenderBridge.cpp"
    "${_sprinkler_app}/CoreImageRenderBridgeBase.cpp"
    "${_sprinkler_app}/ExperimentMistVolumeRenderBridge.cpp"
    "${_sprinkler_app}/ExperimentMistOptics.cpp"
    "${_sprinkler_app}/ExperimentTerrainMesh.cpp")
target_include_directories(epi_sprinkler_rainbow PUBLIC "${_sprinkler_app}")
target_compile_features(epi_sprinkler_rainbow PUBLIC cxx_std_23)
target_compile_definitions(epi_sprinkler_rainbow PUBLIC
    CL_TARGET_OPENCL_VERSION=300 EPI_OPENCL_NO_GL_INTEROP=1)
target_link_libraries(epi_sprinkler_rainbow PUBLIC
    epiC::sculpt_resources mGFX::vk OpenCL::OpenCL)

add_executable(sprinkler_rainbow_experiment_demo
    "${_sprinkler_app}/sprinkler_rainbow_experiment_demo.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/demo/island01/stb_image_write.cpp")
target_compile_definitions(sprinkler_rainbow_experiment_demo PRIVATE
    MGFX_SPRINKLER_RESOURCE_ROOT="${_sprinkler_root}"
    MGFX_SPRINKLER_SHADER_DIR="${MGFX_SHADER_BIN_DIR}"
    MGFX_SPRINKLER_FONT_PATH="${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/default.ttf")
target_link_libraries(sprinkler_rainbow_experiment_demo PRIVATE
    epi_sprinkler_rainbow mGFX::dep_stb)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    # The legacy launcher passed a string_view through a %s vararg and crashed
    # on preset changes. Keep format/type mistakes out of this host target.
    target_compile_options(sprinkler_rainbow_experiment_demo PRIVATE -Wformat=2 -Werror=format)
endif()
add_dependencies(sprinkler_rainbow_experiment_demo mgfx_shaders)
