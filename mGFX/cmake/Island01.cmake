# Checkout-local Island01 consumer. Simulation remains application-owned; all
# rendering, native buffers and frame settlement use production mGFX owners.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/MgfxSculptureContracts.cmake")
mgfx_add_sculpture_resources()
find_package(OpenCL REQUIRED)
find_package(Threads REQUIRED)
find_package(nlohmann_json 3.2 CONFIG REQUIRED)
get_filename_component(_island_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(_island_app "${_island_root}/3dEpiSculpTMorph")
set(_island_dir "${_island_app}/island01")
set(_island_water "${_island_app}/water")

if(NOT TARGET epiC::water_contracts)
    add_library(epi_water_contracts STATIC
        "${_island_water}/WaterFieldContract.cpp"
        "${_island_water}/WaterMethodRegistry.cpp"
        "${_island_water}/WaterBodySession.cpp")
    add_library(epiC::water_contracts ALIAS epi_water_contracts)
    target_include_directories(epi_water_contracts PUBLIC "${_island_app}")
    target_compile_features(epi_water_contracts PUBLIC cxx_std_23)
    target_link_libraries(epi_water_contracts PUBLIC Threads::Threads)
endif()

add_library(epi_island01_values STATIC
    "${_island_dir}/IslandWorldRecipe.cpp"
    "${_island_dir}/IslandGenerationPlan.cpp"
    "${_island_dir}/IslandPresentationPolicy.cpp"
    "${_island_dir}/IslandEnvironmentSession.cpp"
    "${_island_dir}/IslandTelemetry.cpp"
    "${_island_dir}/IslandComparisonSession.cpp"
    "${_island_dir}/IslandDisturbance.cpp")
target_include_directories(epi_island01_values PUBLIC "${_island_app}")
target_compile_features(epi_island01_values PUBLIC cxx_std_23)
target_link_libraries(epi_island01_values PUBLIC epiC::water_contracts nlohmann_json::nlohmann_json)

# Three native water producers, without the flagship experiment coordinator,
# sculpture program, audio/MIDI or unrelated routes.
add_library(epi_island01_water_producers STATIC
    "${_island_app}/ExperimentCatalog.cpp"
    "${_island_app}/ExperimentResourceManifest.cpp"
    "${_island_app}/ExperimentResourceDelivery.cpp"
    "${_island_app}/ExperimentScientificCheckpointArtifact.cpp"
    "${_island_app}/ExperimentGenericExternalComputeRing.cpp"
    "${_island_app}/ExperimentResourceExternalTransport.cpp"
    "${_island_app}/CoreOpenClDispatcherBase.cpp"
    "${_island_app}/ExperimentParticleFluidRoomProducer.cpp"
    "${_island_app}/ExperimentParticleFluidRoomOpenClDispatcher.cpp"
    "${_island_app}/ExperimentKoiPondRoomProducer.cpp"
    "${_island_app}/ExperimentKoiPondRoomOpenClDispatcher.cpp"
    "${_island_app}/ExperimentClearwaterRoomProducer.cpp"
    "${_island_app}/ExperimentClearwaterRoomOpenClDispatcher.cpp")
target_compile_features(epi_island01_water_producers PUBLIC cxx_std_23)
target_compile_definitions(epi_island01_water_producers PUBLIC
    CL_TARGET_OPENCL_VERSION=300 EPI_OPENCL_NO_GL_INTEROP=1)
target_link_libraries(epi_island01_water_producers PUBLIC
    epiC::sculpt_resources mGFX::vk OpenCL::OpenCL)

add_library(epi_island01_domain STATIC
    "${_island_dir}/IslandTerrainProducer.cpp"
    "${_island_dir}/IslandTerrainSurface.cpp"
    "${_island_dir}/IslandHabitat.cpp"
    "${_island_dir}/IslandBankFootprint.cpp"
    "${_island_dir}/IslandPopulation.cpp"
    "${_island_dir}/IslandWorldSession.cpp"
    "${_island_dir}/IslandWaterWorld.cpp"
    "${_island_dir}/IslandClearwaterProbe.cpp"
    "${_island_dir}/IslandWaterCoverage.cpp"
    "${_island_water}/IslandGerstnerAdapter.cpp"
    "${_island_water}/CoastalWaterProducer.cpp"
    "${_island_water}/adapters/MethodsWaterAdapters.cpp"
    "${_island_water}/adapters/NativeRoomWaterAdapters.cpp"
    "${_island_app}/WaterMethodsSolvers.cpp")
target_link_libraries(epi_island01_domain PUBLIC epi_island01_values
    epi_island01_water_producers mGFX::nature_geometry)

add_library(epi_island01_render STATIC
    "${_island_dir}/IslandGeometryLibrary.cpp"
    "${_island_dir}/IslandMaterialRecipes.cpp"
    "${_island_dir}/IslandMaterialCache.cpp"
    "${_island_dir}/IslandWetnessPresentation.cpp"
    "${_island_dir}/IslandOceanHorizon.cpp"
    "${_island_dir}/IslandSceneStage.cpp"
    "${_island_dir}/IslandCapture.cpp"
    "${_island_water}/WaterExternalChannel.cpp"
    "${_island_water}/IslandKoiPresentation.cpp"
    "${_island_water}/WaterSprayPresentation.cpp"
    "${_island_water}/WaterSurfaceRenderer.cpp"
    "${_island_water}/WaterRawInputHistory.cpp")
target_compile_definitions(epi_island01_render PRIVATE MGFX_ISLAND01_PRODUCTION_WINDING=1)
target_link_libraries(epi_island01_render PUBLIC epi_island01_domain mGFX::nature_material
    PRIVATE mGFX::dep_stb)

add_executable(demo_island01 "${_island_dir}/island01_demo.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/demo/island01/stb_image_write.cpp")
target_compile_definitions(demo_island01 PRIVATE
    MGFX_ISLAND01_RESOURCE_ROOT="${_island_root}"
    MGFX_ISLAND01_SHADER_DIR="${MGFX_SHADER_BIN_DIR}"
    MGFX_ISLAND01_FONT_PATH="${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/default.ttf")
target_link_libraries(demo_island01 PRIVATE epi_island01_render mGFX::dep_stb)
add_dependencies(demo_island01 mgfx_shaders)

if(MGFX_BUILD_TESTS)
    foreach(_fixture island01_values island_completed_telemetry island_water_selection_telemetry
                     island_material_recipes island_emergent_geometry water_body_session)
        add_executable(mgfx_test_${_fixture} "tests/test_${_fixture}.cpp")
        target_link_libraries(mgfx_test_${_fixture} PRIVATE epi_island01_values mGFX::nature_geometry mGFX::core)
        add_test(NAME Island01_${_fixture} COMMAND mgfx_test_${_fixture})
    endforeach()
    target_sources(mgfx_test_island_material_recipes PRIVATE "${_island_dir}/IslandMaterialRecipes.cpp")
    target_link_libraries(mgfx_test_island_material_recipes PRIVATE mGFX::nature_recipe)
    target_sources(mgfx_test_island_emergent_geometry PRIVATE "${_island_dir}/IslandGeometryLibrary.cpp")
    add_executable(mgfx_test_island_resource_budget tests/test_island_resource_budget.cpp)
    target_link_libraries(mgfx_test_island_resource_budget PRIVATE epi_island01_values)
    add_test(NAME Island01_resource_budget COMMAND mgfx_test_island_resource_budget)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME Island01_winding COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_island_winding.py")
    endif()
endif()
