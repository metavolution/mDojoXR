# The three native Gallery routes on production mGFX, without the parent
# experiment runtime's unrelated route and sculpture dependencies.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/MgfxSculptureContracts.cmake")
mgfx_add_sculpture_resources()
find_package(OpenCL REQUIRED)
get_filename_component(_water_gallery_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(_water_gallery_dir "${_water_gallery_root}/3dEpiSculpTMorph")
add_executable(demo_water_gallery
    "${_water_gallery_dir}/water_gallery_demo.cpp"
    "${_water_gallery_dir}/WaterGallerySimulation.cpp"
    "${_water_gallery_dir}/WaterGalleryStage.cpp"
    "${_water_gallery_dir}/WaterGalleryCapture.cpp"
    "${_water_gallery_dir}/SculptureIsosurface.cpp"
    "${_water_gallery_dir}/ExperimentCatalog.cpp"
    "${_water_gallery_dir}/ExperimentResourceManifest.cpp"
    "${_water_gallery_dir}/ExperimentResourceDelivery.cpp"
    "${_water_gallery_dir}/ExperimentScientificCheckpointArtifact.cpp"
    "${_water_gallery_dir}/ExperimentGenericExternalComputeRing.cpp"
    "${_water_gallery_dir}/ExperimentResourceExternalTransport.cpp"
    "${_water_gallery_dir}/CoreOpenClDispatcherBase.cpp"
    "${_water_gallery_dir}/ExperimentParticleFluidRoomProducer.cpp"
    "${_water_gallery_dir}/ExperimentParticleFluidRoomOpenClDispatcher.cpp"
    "${_water_gallery_dir}/ExperimentParticleFluidRoomRenderBridge.cpp"
    "${_water_gallery_dir}/ExperimentKoiPondRoomProducer.cpp"
    "${_water_gallery_dir}/ExperimentKoiPondRoomOpenClDispatcher.cpp"
    "${_water_gallery_dir}/ExperimentKoiPondRoomRenderBridge.cpp"
    "${_water_gallery_dir}/ExperimentClearwaterRoomProducer.cpp"
    "${_water_gallery_dir}/ExperimentClearwaterRoomOpenClDispatcher.cpp"
    "${_water_gallery_dir}/ExperimentClearwaterRoomRenderBridge.cpp")
target_include_directories(demo_water_gallery PRIVATE "${_water_gallery_dir}")
target_compile_features(demo_water_gallery PRIVATE cxx_std_23)
target_compile_definitions(demo_water_gallery PRIVATE
    CL_TARGET_OPENCL_VERSION=300 EPI_OPENCL_NO_GL_INTEROP=1
    MGFX_WATER_GALLERY_RESOURCE_ROOT="${_water_gallery_root}"
    MGFX_WATER_GALLERY_SHADER_DIR="${MGFX_SHADER_BIN_DIR}")
target_link_libraries(demo_water_gallery PRIVATE
    epiC::sculpt_resources mGFX::vk mGFX::dep_stb OpenCL::OpenCL)
# SculptureIsosurface also contains an unrelated analytic SculptureProgram
# extractor. Retain the real voxel-buffer fallback without pulling in that
# entire application by discarding the unused analytic entry point.
if(UNIX AND NOT APPLE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(demo_water_gallery PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(demo_water_gallery PRIVATE -Wl,--gc-sections)
endif()
add_dependencies(demo_water_gallery mgfx_shaders)
