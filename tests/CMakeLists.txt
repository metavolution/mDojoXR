cmake_minimum_required(VERSION 3.20)
project(mdojoxr_contract_tests CXX)

# Discovery/run layer only. `tools/run_contract_tests.sh` remains the
# canonical build-and-compile recipe (source of truth for flags/link
# order); this file re-registers the same binaries with `ctest` so the
# whole suite is one discoverable command instead of a bash script someone
# has to remember to run. Does not rebuild mGFX or the `mdojoxr` executable.

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

enable_testing()
















add_test(NAME project_build_inputs_contract
    COMMAND python3 -B "${CMAKE_CURRENT_SOURCE_DIR}/project_build_inputs_contract.py")
set_tests_properties(project_build_inputs_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 15
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME ppm_image_contract
    COMMAND python3 -B "${CMAKE_CURRENT_SOURCE_DIR}/ppm_image_contract.py")
set_tests_properties(ppm_image_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 15
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME render_test_contract
    COMMAND python3 -B "${CMAKE_CURRENT_SOURCE_DIR}/render_test_contract.py")
set_tests_properties(render_test_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 120)
add_test(NAME inspection_tour_report_contract
    COMMAND python3 -B "${CMAKE_CURRENT_SOURCE_DIR}/inspection_tour_report_contract.py")
set_tests_properties(inspection_tour_report_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 15
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME visual_runner_deadline_contract
    COMMAND python3 -B "${CMAKE_CURRENT_SOURCE_DIR}/visual_runner_deadline_contract.py")
set_tests_properties(visual_runner_deadline_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME local_runner_limits_contract
    COMMAND python3 -B "${CMAKE_CURRENT_SOURCE_DIR}/local_runner_limits_contract.py")
set_tests_properties(local_runner_limits_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME room03b2_evidence_contract
    COMMAND python3 -B "${CMAKE_CURRENT_SOURCE_DIR}/room03b2_evidence_contract.py")
set_tests_properties(room03b2_evidence_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME room03a_identity_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/room03a_identity_contract.py")
set_tests_properties(room03a_identity_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME proc2a_rooms_identity_contract
    COMMAND python3 -B "${CMAKE_CURRENT_SOURCE_DIR}/proc2a_rooms_identity_contract.py")
set_tests_properties(proc2a_rooms_identity_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME quest_cadence_context_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/quest_cadence_context_contract.py")
set_tests_properties(quest_cadence_context_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME quest_frame_cadence_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/quest_frame_cadence_contract.py")
set_tests_properties(quest_frame_cadence_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME quest_frame_trace_python_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/quest_frame_trace_contract.py")
set_tests_properties(quest_frame_trace_python_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME quest_diagnostic_view_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/quest_diagnostic_view_contract.py")
set_tests_properties(quest_diagnostic_view_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME quest_cadence_timeline_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/quest_cadence_timeline_contract.py")
set_tests_properties(quest_cadence_timeline_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME quest_runtime_summary_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/quest_runtime_summary_contract.py")
set_tests_properties(quest_runtime_summary_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME room02s_identity_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/room02s_identity_contract.py")
set_tests_properties(room02s_identity_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME reach_map_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; exec python3 '${CMAKE_CURRENT_SOURCE_DIR}/reach_map_contract.py'")
set_tests_properties(reach_map_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." SKIP_RETURN_CODE 77 TIMEOUT 60)
add_test(NAME reach_journey_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/reach_journey_contract.py")
set_tests_properties(reach_journey_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 60
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME report_reach_journey_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/report_reach_journey_contract.py")
set_tests_properties(report_reach_journey_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 60
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME reach_journey_html_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/reach_journey_html_contract.py")
set_tests_properties(reach_journey_html_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 175
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME quest_automated_test_artifacts_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/quest_automated_test_artifacts_contract.py")
set_tests_properties(quest_automated_test_artifacts_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30)
add_test(NAME quest_profile_collection_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/quest_profile_collection_contract.py")
set_tests_properties(quest_profile_collection_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30)
add_test(NAME quest_benchmark_loop_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/quest_benchmark_loop_contract.py")
set_tests_properties(quest_benchmark_loop_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30)
add_test(NAME quest_cleanup_cancellation_contract
    COMMAND python3 -B "${CMAKE_CURRENT_SOURCE_DIR}/quest_cleanup_cancellation_contract.py")
set_tests_properties(quest_cleanup_cancellation_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME room01s_geometry_comparison_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/room01s_geometry_comparison_contract.py")
set_tests_properties(room01s_geometry_comparison_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME room01s_shell_collection_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/room01s_shell_collection_contract.py")
set_tests_properties(room01s_shell_collection_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 90
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME room01s_geometry_matrix_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/room01s_geometry_matrix_contract.py")
set_tests_properties(room01s_geometry_matrix_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 180
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME quest_matrix_stop_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/quest_matrix_stop_contract.py")
set_tests_properties(quest_matrix_stop_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME quest_mesh_shader_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/quest_mesh_shader_contract.py")
set_tests_properties(quest_mesh_shader_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30)
add_test(NAME report_reach_comparison_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; exec python3 '${CMAKE_CURRENT_SOURCE_DIR}/report_reach_comparison_contract.py'")
set_tests_properties(report_reach_comparison_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." SKIP_RETURN_CODE 77 TIMEOUT 60)
add_test(NAME compare_reach_practice_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; exec python3 '${CMAKE_CURRENT_SOURCE_DIR}/compare_reach_practice_contract.py'")
set_tests_properties(compare_reach_practice_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." SKIP_RETURN_CODE 77 TIMEOUT 60)
add_test(NAME reach_discovery_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/reach_discovery_contract.py")
set_tests_properties(reach_discovery_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME report_reach_discovery_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/report_reach_discovery_contract.py")
set_tests_properties(report_reach_discovery_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME operational_failure_context_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; exec python3 '${CMAKE_CURRENT_SOURCE_DIR}/operational_failure_context_contract.py'")
set_tests_properties(operational_failure_context_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." SKIP_RETURN_CODE 77 TIMEOUT 60
    ENVIRONMENT "MDOJO_CONTEXT_EMITTER=$<TARGET_FILE:session_run_context_factory_contract>")
add_test(NAME report_reach_practice_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; exec python3 '${CMAKE_CURRENT_SOURCE_DIR}/report_reach_practice_contract.py'")
set_tests_properties(report_reach_practice_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." SKIP_RETURN_CODE 77 TIMEOUT 60)
add_test(NAME reach_practice_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; exec python3 '${CMAKE_CURRENT_SOURCE_DIR}/reach_practice_contract.py'")
set_tests_properties(reach_practice_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." SKIP_RETURN_CODE 77 TIMEOUT 60)
add_test(NAME native_metal_bitstream_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; exec python3 '${CMAKE_CURRENT_SOURCE_DIR}/native_metal_bitstream_contract.py'")
set_tests_properties(native_metal_bitstream_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." SKIP_RETURN_CODE 77 TIMEOUT 120)
add_test(NAME native_metal_delivery_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; exec python3 '${CMAKE_CURRENT_SOURCE_DIR}/native_metal_delivery_contract.py'")
set_tests_properties(native_metal_delivery_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." SKIP_RETURN_CODE 77 TIMEOUT 120)
add_test(NAME gfx_profile_evidence_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; exec python3 '${CMAKE_CURRENT_SOURCE_DIR}/gfx_profile_evidence_contract.py'")
set_tests_properties(gfx_profile_evidence_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." SKIP_RETURN_CODE 77 TIMEOUT 60)
add_test(NAME desktop_profile_process_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/desktop_profile_process_contract.py")
set_tests_properties(desktop_profile_process_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME desktop_profile_launch_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/desktop_profile_launch_contract.py")
set_tests_properties(desktop_profile_launch_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME native_texture_encoding_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; exec python3 '${CMAKE_CURRENT_SOURCE_DIR}/native_texture_encoding_contract.py'")
set_tests_properties(native_texture_encoding_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." SKIP_RETURN_CODE 77 TIMEOUT 60)
find_package(Threads REQUIRED)

add_test(NAME room02s2_identity_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/room02s2_identity_contract.py")
set_tests_properties(room02s2_identity_contract PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")

set(MDOJO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(MDOJO_BUILD_DIR "${MDOJO_ROOT}/build" CACHE PATH
    "Directory containing the prebuilt mGFX static libs (libmgfx_scene.a etc.), matching MDOJO_BUILD_DIR in tools/run_contract_tests.sh.")

# These exercise the real product's renderer-free delivery entry points.
# Rebuild the product first: a portable policy fixture cannot prove CLI wiring.
if(EXISTS "${MDOJO_BUILD_DIR}/mdojoxr")
    add_test(NAME app_help_contract
        COMMAND python3 -B "${CMAKE_CURRENT_SOURCE_DIR}/app_help_contract.py"
                "${MDOJO_BUILD_DIR}/mdojoxr")
    set_tests_properties(app_help_contract PROPERTIES
        WORKING_DIRECTORY "${MDOJO_ROOT}" TIMEOUT 30)
    add_test(NAME asset_preflight_report_contract
        COMMAND python3 -B "${CMAKE_CURRENT_SOURCE_DIR}/asset_preflight_report_contract.py"
                --binary "${MDOJO_BUILD_DIR}/mdojoxr")
    set_tests_properties(asset_preflight_report_contract PROPERTIES
        WORKING_DIRECTORY "${MDOJO_ROOT}" SKIP_RETURN_CODE 77 TIMEOUT 120)
endif()

set(MGFX_SCENE_LIB "${MDOJO_BUILD_DIR}/mGFX/libmgfx_scene.a")
set(MGFX_VK_LIB    "${MDOJO_BUILD_DIR}/mGFX/libmgfx_vk.a")
set(MGFX_CORE_LIB  "${MDOJO_BUILD_DIR}/mGFX/libmgfx_core.a")
# `mgfx_vk` owns the GLFW-backed desktop Window implementation.  The root
# app receives this transitive dependency from mGFX's CMake target; this
# standalone contract tree links prebuilt archives directly, so it must bind
# GLFW explicitly as part of the SCENE_VK closure.
find_library(MDOJO_GLFW_LIB NAMES glfw glfw3)

set(MDOJO_MGFX_SCENE_LIBS_AVAILABLE TRUE)
set(MDOJO_MISSING_MGFX_SCENE_LIBS)
foreach(lib IN ITEMS "${MGFX_SCENE_LIB}" "${MGFX_CORE_LIB}")
    if(NOT EXISTS "${lib}")
        set(MDOJO_MGFX_SCENE_LIBS_AVAILABLE FALSE)
        list(APPEND MDOJO_MISSING_MGFX_SCENE_LIBS "${lib}")
    endif()
endforeach()
set(MDOJO_MGFX_SCENE_VK_LIBS_AVAILABLE ${MDOJO_MGFX_SCENE_LIBS_AVAILABLE})
if(NOT EXISTS "${MGFX_VK_LIB}" OR NOT MDOJO_GLFW_LIB)
    set(MDOJO_MGFX_SCENE_VK_LIBS_AVAILABLE FALSE)
endif()

if(MDOJO_MGFX_SCENE_VK_LIBS_AVAILABLE)
    message(STATUS "mDojoXR contracts: mGFX scene/Vulkan contracts enabled")
elseif(MDOJO_MGFX_SCENE_LIBS_AVAILABLE)
    message(STATUS
        "mDojoXR contracts: scene contracts enabled; scene/Vulkan contracts are skipped "
        "because this prebuilt library is missing: ${MGFX_VK_LIB}")
else()
    message(STATUS
        "mDojoXR contracts: registering headless contracts only; scene-linked "
        "contracts are skipped because these prebuilt libraries are missing: "
        "${MDOJO_MISSING_MGFX_SCENE_LIBS}")
endif()

add_library(mdojo_contract_common INTERFACE)
target_compile_options(mdojo_contract_common INTERFACE
    -Wall -Wextra -Wno-deprecated-declarations)
target_compile_definitions(mdojo_contract_common INTERFACE GLM_ENABLE_EXPERIMENTAL)
target_include_directories(mdojo_contract_common INTERFACE
    "${MDOJO_ROOT}/src"
    "${MDOJO_ROOT}/mGFX/include"
    "${MDOJO_BUILD_DIR}/_deps/glm-src"
    "${MDOJO_ROOT}/build/_deps/glm-src"
    "${MDOJO_ROOT}/mGFX/build/_deps/glm-src"
    "${MDOJO_ROOT}/mGFX/build/_deps/tinygltf-src"
    "${MDOJO_ROOT}/mGFX/build/_deps/stb-src")

set(MDOJO_TEST_SESSION_DIR "${CMAKE_CURRENT_BINARY_DIR}/sessions")
file(MAKE_DIRECTORY "${MDOJO_TEST_SESSION_DIR}")

# LINK_MODE: NONE (default) | SCENE (matches run_contract_tests.sh's
# MGFX_SCENE_LIBS: scene+core, no vk/vulkan) | SCENE_VK (matches its
# MGFX_ASSET_LINK_ARGS: scene+vk+core grouped, + -lvulkan).
# SESSION_ARG: if set, the test is invoked with one path argument under
# MDOJO_TEST_SESSION_DIR (mirrors `run <name> "$OUT_DIR/sessions/<arg>"`).
function(mdojo_add_contract_test name)
    cmake_parse_arguments(ARG "" "LINK_MODE;SESSION_ARG" "SOURCES" ${ARGN})
    if(ARG_LINK_MODE STREQUAL "SCENE" AND NOT MDOJO_MGFX_SCENE_LIBS_AVAILABLE)
        message(STATUS "mDojoXR contracts: skipping ${name} (requires mGFX SCENE)")
        return()
    endif()
    if(ARG_LINK_MODE STREQUAL "SCENE_VK" AND NOT MDOJO_MGFX_SCENE_VK_LIBS_AVAILABLE)
        message(STATUS "mDojoXR contracts: skipping ${name} (requires mGFX ${ARG_LINK_MODE})")
        return()
    endif()

    add_executable(${name} ${ARG_SOURCES})
    target_link_libraries(${name} PRIVATE mdojo_contract_common)

    if(ARG_LINK_MODE STREQUAL "SCENE")
        target_link_libraries(${name} PRIVATE "${MGFX_SCENE_LIB}" "${MGFX_CORE_LIB}")
    elseif(ARG_LINK_MODE STREQUAL "SCENE_VK")
        # target_link_libraries (not target_link_options) so these flags land
        # after the object files on the link line -- required for
        # --start-group/--end-group to actually resolve the circular
        # mgfx_vk <-> mgfx_core symbol references.
        target_link_libraries(${name} PRIVATE
            -Wl,--start-group "${MGFX_SCENE_LIB}" "${MGFX_VK_LIB}" "${MGFX_CORE_LIB}" -Wl,--end-group
            -lvulkan "${MDOJO_GLFW_LIB}")
    endif()

    if(ARG_SESSION_ARG)
        add_test(NAME ${name} COMMAND ${name} "${MDOJO_TEST_SESSION_DIR}/${ARG_SESSION_ARG}")
    else()
        add_test(NAME ${name} COMMAND ${name})
    endif()
    # Asset-preflight contracts resolve default asset paths (e.g.
    # assets/gltf/room01-complete.glb) relative to the repo root, matching
    # how tools/run_contract_tests.sh is invoked (cwd = repo root).
    set_tests_properties(${name} PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
endfunction()

set(SRC "${MDOJO_ROOT}/src")
set(T   "${MDOJO_ROOT}/tests")

mdojo_add_contract_test(source_anchor_contract
    SOURCES "${T}/source_anchor_contract.cpp"
            "${SRC}/assets/style/SourceAnchor.cpp"
            "${SRC}/assets/AssetContentDigest.cpp")
set_tests_properties(source_anchor_contract PROPERTIES TIMEOUT 15)
mdojo_add_contract_test(room_surface_probe_contract
    SOURCES "${T}/room_surface_probe_contract.cpp"
            "${SRC}/assets/style/RoomSurfaceProbe.cpp"
            "${SRC}/assets/style/SourceAnchor.cpp"
            "${SRC}/assets/AssetContentDigest.cpp")
set_tests_properties(room_surface_probe_contract PROPERTIES TIMEOUT 60)
mdojo_add_contract_test(room_mount_validation_contract
    SOURCES "${T}/room_mount_validation_contract.cpp"
            "${SRC}/assets/style/RoomSurfaceProbe.cpp"
            "${SRC}/assets/style/SourceAnchor.cpp"
            "${SRC}/assets/AssetContentDigest.cpp")
set_tests_properties(room_mount_validation_contract PROPERTIES TIMEOUT 60)
mdojo_add_contract_test(crystal_mount_fit_contract
    SOURCES "${T}/crystal_mount_fit_contract.cpp"
            "${SRC}/render/DojoCrystalMountFit.cpp"
            "${SRC}/render/DojoDecorationLayout.cpp"
            "${SRC}/render/DojoDecorationGeometry.cpp"
            "${SRC}/assets/style/SourceAnchor.cpp"
            "${SRC}/assets/AssetContentDigest.cpp")
set_tests_properties(crystal_mount_fit_contract PROPERTIES TIMEOUT 60)
mdojo_add_contract_test(structural_ornament_contract
    LINK_MODE SCENE
    SOURCES "${T}/structural_ornament_contract.cpp"
            "${SRC}/render/DojoDecorationLayout.cpp"
            "${SRC}/render/DojoDecorationGeometry.cpp"
            "${SRC}/assets/AssetContentDigest.cpp")
set_tests_properties(structural_ornament_contract PROPERTIES TIMEOUT 60)
add_test(NAME room_surface_probe_report_contract
    COMMAND python3 "${T}/room_surface_probe_report_contract.py" "${MDOJO_BUILD_DIR}/mdojo_room_probe")
set_tests_properties(room_surface_probe_report_contract PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}" SKIP_RETURN_CODE 77 TIMEOUT 60)

# Optional native pixel contract: real scene blend state and the same GLSL
# coverage/background helpers as MeshPass + PostProcess. Runs without WSI/XR.
find_program(MDOJO_COVERAGE_GLSLANG NAMES glslangValidator)
if(MDOJO_MGFX_SCENE_VK_LIBS_AVAILABLE AND MDOJO_COVERAGE_GLSLANG)
    set(COVERAGE_SHADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/scene-coverage-shaders")
    set(COVERAGE_SPIRV)
    foreach(shader IN ITEMS scene_coverage.vert scene_coverage.frag scene_background.frag fxaa_signal.frag
                            deck_visibility.vert deck_visibility.frag raster_facing.vert raster_facing.frag)
        set(output "${COVERAGE_SHADER_DIR}/${shader}.spv")
        add_custom_command(OUTPUT "${output}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${COVERAGE_SHADER_DIR}"
            COMMAND "${MDOJO_COVERAGE_GLSLANG}" -V --target-env vulkan1.3
                "-I${MDOJO_ROOT}/mGFX/shaders" -o "${output}" "${T}/shaders/${shader}"
            DEPENDS "${T}/shaders/${shader}"
                "${MDOJO_ROOT}/mGFX/shaders/lib/scene_coverage.glsl"
                "${MDOJO_ROOT}/mGFX/shaders/lib/postfx_fxaa.glsl"
                "${MDOJO_ROOT}/mGFX/shaders/lib/tonemap.glsl"
                "${MDOJO_ROOT}/mGFX/shaders/lib/vertex_transform.glsl"
            VERBATIM)
        list(APPEND COVERAGE_SPIRV "${output}")
    endforeach()
    mdojo_add_contract_test(scene_coverage_gpu_contract LINK_MODE SCENE_VK
        SOURCES "${T}/scene_coverage_gpu_contract.cpp" ${COVERAGE_SPIRV})
    target_compile_definitions(scene_coverage_gpu_contract PRIVATE
        SCENE_COVERAGE_SHADER_DIR="${COVERAGE_SHADER_DIR}")
    set_tests_properties(scene_coverage_gpu_contract PROPERTIES
        LABELS gpu SKIP_RETURN_CODE 77 TIMEOUT 60)
    mdojo_add_contract_test(fxaa_signal_gpu_contract LINK_MODE SCENE_VK
        SOURCES "${T}/fxaa_signal_gpu_contract.cpp" ${COVERAGE_SPIRV})
    target_compile_definitions(fxaa_signal_gpu_contract PRIVATE
        FXAA_SHADER_DIR="${COVERAGE_SHADER_DIR}")
    set_tests_properties(fxaa_signal_gpu_contract PROPERTIES
        LABELS gpu SKIP_RETURN_CODE 77 TIMEOUT 60)
    mdojo_add_contract_test(deck_visibility_gpu_contract LINK_MODE SCENE_VK
        SOURCES "${T}/deck_visibility_gpu_contract.cpp" ${COVERAGE_SPIRV})
    target_compile_definitions(deck_visibility_gpu_contract PRIVATE
        DECK_SHADER_DIR="${COVERAGE_SHADER_DIR}"
        GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS)
    set_tests_properties(deck_visibility_gpu_contract PROPERTIES LABELS gpu TIMEOUT 60)
    mdojo_add_contract_test(raster_facing_gpu_contract LINK_MODE SCENE_VK
        SOURCES "${T}/raster_facing_gpu_contract.cpp" ${COVERAGE_SPIRV})
    target_compile_definitions(raster_facing_gpu_contract PRIVATE
        RASTER_SHADER_DIR="${COVERAGE_SHADER_DIR}" RASTER_ASSET_DIR="${MDOJO_ROOT}/assets"
        GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS)
    target_link_libraries(raster_facing_gpu_contract PRIVATE
        "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
    set_tests_properties(raster_facing_gpu_contract PROPERTIES LABELS gpu TIMEOUT 60)
endif()

mdojo_add_contract_test(room03b2_recipe_contract
    SOURCES "${T}/room03b2_recipe_contract.cpp")
set_tests_properties(room03b2_recipe_contract PROPERTIES TIMEOUT 30)

mdojo_add_contract_test(proc2b_generation_identity_contract
    SOURCES "${T}/proc2b_generation_identity_contract.cpp")
set_tests_properties(proc2b_generation_identity_contract PROPERTIES TIMEOUT 30)

mdojo_add_contract_test(sanctuary_focus_harmony_contract
    SOURCES "${T}/sanctuary_focus_harmony_contract.cpp")
set_tests_properties(sanctuary_focus_harmony_contract PROPERTIES TIMEOUT 30)

# Header-only CPU admission policy; no prebuilt mGFX archive or device required.
mdojo_add_contract_test(room03b2_replacement_budget_contract
    SOURCES "${T}/room03b2_replacement_budget_contract.cpp")
set_tests_properties(room03b2_replacement_budget_contract PROPERTIES TIMEOUT 30)

# Product source payload element accounting; no renderer or native device.
mdojo_add_contract_test(room05c_source_payload_contract
    SOURCES "${T}/room05c_source_payload_contract.cpp")
target_include_directories(room05c_source_payload_contract PRIVATE
    "${MDOJO_ROOT}/mGFX/procedural2B/include")
set_tests_properties(room05c_source_payload_contract PROPERTIES TIMEOUT 15)

# Header-only product accounting; uses the existing Proc2B admission policy.
mdojo_add_contract_test(room03b2_replay_admission_context_contract
    SOURCES "${T}/room03b2_replay_admission_context_contract.cpp")
target_include_directories(room03b2_replay_admission_context_contract PRIVATE
    "${MDOJO_ROOT}/mGFX/procedural2B/include")
set_tests_properties(room03b2_replay_admission_context_contract PROPERTIES TIMEOUT 15)

# Static scene optimization policy, chunk pruning, and batch coalescing contract.
mdojo_add_contract_test(scene_optimization_policy_contract
    SOURCES "${T}/scene_optimization_policy_contract.cpp")
set_tests_properties(scene_optimization_policy_contract PROPERTIES TIMEOUT 15)

# Wave C Option C1: Quest foveation multiview + refresh rate + pipeline cache policy contract.
mdojo_add_contract_test(quest_foveation_multiview_contract
    SOURCES "${T}/quest_foveation_multiview_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/RenderQuality.cpp")
set_tests_properties(quest_foveation_multiview_contract PROPERTIES TIMEOUT 15)

# Wave C Option C3: BlockTextureEncoder + PatternTextureBaker determinism & perf contract.
if(MDOJO_MGFX_SCENE_LIBS_AVAILABLE AND EXISTS "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_surfaces.a")
    mdojo_add_contract_test(block_texture_encoder_perf_contract
        LINK_MODE SCENE
        SOURCES "${T}/block_texture_encoder_perf_contract.cpp")
    if(TARGET block_texture_encoder_perf_contract)
        target_include_directories(block_texture_encoder_perf_contract PRIVATE
            "${MDOJO_ROOT}/mGFX/procedural2B/include"
            "${MDOJO_BUILD_DIR}/mGFX/procedural2B/generated/include")
        target_link_libraries(block_texture_encoder_perf_contract PRIVATE
            "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_surfaces.a"
            "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_patterns.a"
            "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_math.a"
            "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_core.a"
            "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_base.a"
            "${MGFX_SCENE_LIB}"
            "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a"
            "${MGFX_CORE_LIB}")
        set_tests_properties(block_texture_encoder_perf_contract PROPERTIES TIMEOUT 60)
    endif()

    # Wave D Option C3+D3: Concurrent batch texture bake + Quest splash frame pump contract.
    mdojo_add_contract_test(concurrent_bake_splash_pump_contract
        LINK_MODE SCENE
        SOURCES "${T}/concurrent_bake_splash_pump_contract.cpp")
    if(TARGET concurrent_bake_splash_pump_contract)
        target_include_directories(concurrent_bake_splash_pump_contract PRIVATE
            "${MDOJO_ROOT}/mGFX/procedural2B/include"
            "${MDOJO_BUILD_DIR}/mGFX/procedural2B/generated/include")
        target_link_libraries(concurrent_bake_splash_pump_contract PRIVATE
            "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_surfaces.a"
            "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_patterns.a"
            "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_math.a"
            "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_core.a"
            "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_base.a"
            "${MGFX_SCENE_LIB}"
            "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a"
            "${MGFX_CORE_LIB}"
            Threads::Threads)
        set_tests_properties(concurrent_bake_splash_pump_contract PROPERTIES TIMEOUT 60)
    endif()

    # Wave E Option E1: Proc2B unified static/unlit distance-tier promotion & provenance contract.
    if(MDOJO_MGFX_SCENE_VK_LIBS_AVAILABLE AND EXISTS "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_worlds.a")
        mdojo_add_contract_test(proc2b_unified_static_unlit_contract
            SOURCES "${T}/proc2b_unified_static_unlit_contract.cpp"
                    "${SRC}/render/procedural2B/Room03BComposition.cpp"
                    "${SRC}/render/procedural2B/Room03BArchitectureDomain.cpp"
                    "${SRC}/render/procedural2B/Room03BGardenDomain.cpp"
                    "${SRC}/render/procedural2B/Room03BFloorDomain.cpp"
                    "${SRC}/render/procedural2B/Room03BLighting.cpp"
                    "${SRC}/render/procedural2B/Room03BCompositionFacts.cpp"
                    "${SRC}/assets/AssetContentDigest.cpp")
        if(TARGET proc2b_unified_static_unlit_contract)
            target_include_directories(proc2b_unified_static_unlit_contract PRIVATE
                "${MDOJO_ROOT}/mGFX/procedural2B/include"
                "${MDOJO_BUILD_DIR}/mGFX/procedural2B/generated/include")
            target_link_libraries(proc2b_unified_static_unlit_contract PRIVATE
                "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_worlds.a"
                "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_botany.a"
                "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_environment.a"
                "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_surfaces.a"
                "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_geometry.a"
                "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_patterns.a"
                "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_math.a"
                "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_core.a"
                "${MDOJO_BUILD_DIR}/mGFX/procedural2B/libmgfx_proc2B_base.a"
                -Wl,--start-group "${MGFX_SCENE_LIB}" "${MGFX_VK_LIB}" "${MGFX_CORE_LIB}" -Wl,--end-group
                "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a"
                -lvulkan "${MDOJO_GLFW_LIB}"
                Threads::Threads)
            set_tests_properties(proc2b_unified_static_unlit_contract PROPERTIES TIMEOUT 60)
        endif()
    endif()
endif()

# The resolver uses the real procedural URI parser, without building the renderer.
foreach(variant IN ITEMS off on)
    set(target "world_render_contract_${variant}")
    mdojo_add_contract_test(${target} SOURCES
        "${T}/world_render_contract_contract.cpp"
        "${MDOJO_ROOT}/mGFX/src/RenderQuality.cpp"
        "${SRC}/render/procedural/ProceduralDojoRoom.cpp")
    target_compile_options(${target} PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(${target} PRIVATE -Wl,--gc-sections)
    if(variant STREQUAL "on")
        target_compile_definitions(${target} PRIVATE MDOJO_HAS_PROC2B=1)
        target_include_directories(${target} PRIVATE "${MDOJO_BUILD_DIR}/mGFX/procedural2B/generated/include")
    else()
        target_compile_options(${target} PRIVATE -UMDOJO_HAS_PROC2B)
    endif()
    set_tests_properties(${target} PROPERTIES TIMEOUT 15)
endforeach()

if(EXISTS "${MDOJO_BUILD_DIR}/mGFX/procedural2A/generated/mgfx/procedural2A/Config.h")
    mdojo_add_contract_test(room03m_cadence_selection_contract SOURCES
        "${T}/room03m_cadence_selection_contract.cpp"
        "${MDOJO_ROOT}/mGFX/procedural2A/src/CodeRain.cpp"
        "${MDOJO_ROOT}/mGFX/src/RenderQuality.cpp"
        "${SRC}/render/procedural/ProceduralDojoRoom.cpp")
    target_compile_definitions(room03m_cadence_selection_contract PRIVATE MDOJO_HAS_PROC2A=1)
    target_include_directories(room03m_cadence_selection_contract PRIVATE
        "${MDOJO_ROOT}/mGFX/procedural2A/include"
        "${MDOJO_BUILD_DIR}/mGFX/procedural2A/generated")
    target_compile_options(room03m_cadence_selection_contract PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(room03m_cadence_selection_contract PRIVATE -Wl,--gc-sections)
    set_tests_properties(room03m_cadence_selection_contract PROPERTIES TIMEOUT 15)
else()
    message(STATUS "mDojoXR contracts: skipping room03m_cadence_selection_contract (no generated Proc2A config)")
endif()

mdojo_add_contract_test(app_options_contract
    SOURCES "${T}/app_options_contract.cpp" "${SRC}/app/AppOptions.cpp")
# Match the canonical shell recipe: quality policy calls mgfx_core symbols.
target_link_libraries(app_options_contract PRIVATE "${MGFX_CORE_LIB}")
mdojo_add_contract_test(session_run_context_factory_contract
    SOURCES "${T}/session_run_context_factory_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/RenderQuality.cpp")
mdojo_add_contract_test(session_outcome_input_factory_contract
    SOURCES "${T}/session_outcome_input_factory_contract.cpp")
mdojo_add_contract_test(desktop_tracking_contract
    SOURCES "${T}/desktop_tracking_contract.cpp")
mdojo_add_contract_test(desktop_basic_demo_contract
    SOURCES "${T}/desktop_basic_demo_contract.cpp")
set_tests_properties(desktop_basic_demo_contract PROPERTIES TIMEOUT 15)
mdojo_add_contract_test(desktop_auto_deflect_contract
    SOURCES "${T}/desktop_auto_deflect_contract.cpp")
mdojo_add_contract_test(screenshot_writer_contract
    SOURCES "${T}/screenshot_writer_contract.cpp")
mdojo_add_contract_test(screenshot_evidence_contract
    SOURCES "${T}/screenshot_evidence_contract.cpp")
mdojo_add_contract_test(desktop_timed_test_contract
    SOURCES "${T}/desktop_timed_test_contract.cpp")
mdojo_add_contract_test(desktop_inspection_view_contract
    SOURCES "${T}/desktop_inspection_view_contract.cpp")
mdojo_add_contract_test(screenshot_capture_contract
    SESSION_ARG "screenshot_capture"
    SOURCES "${T}/screenshot_capture_contract.cpp")
mdojo_add_contract_test(sidecar_file_contract
    SOURCES "${T}/sidecar_file_contract.cpp")
mdojo_add_contract_test(basic_practice_pair_contract
    SOURCES "${T}/basic_practice_pair_contract.cpp")
mdojo_add_contract_test(basic_mode_continuity_contract
    SOURCES "${T}/basic_mode_continuity_contract.cpp")
mdojo_add_contract_test(quest_runtime_manifest_contract
    SOURCES "${T}/quest_runtime_manifest_contract.cpp")
mdojo_add_contract_test(quest_runtime_content_contract
    SESSION_ARG "quest-runtime-content"
    SOURCES "${T}/quest_runtime_content_contract.cpp" "${SRC}/assets/AssetContentDigest.cpp")
mdojo_add_contract_test(quest_automation_identity_contract
    SESSION_ARG "quest-automation-identity"
    SOURCES "${T}/quest_automation_identity_contract.cpp")
mdojo_add_contract_test(mock_gameplay_contract
    SOURCES "${T}/mock_gameplay_contract.cpp")
mdojo_add_contract_test(smoothness_focus_contract
    SOURCES "${T}/smoothness_focus_contract.cpp")
mdojo_add_contract_test(drone_deflect_contract
    SOURCES "${T}/drone_deflect_contract.cpp")
mdojo_add_contract_test(saber_combo_contract
    SOURCES "${T}/saber_combo_contract.cpp")
mdojo_add_contract_test(saber_sweep_contract
    SOURCES "${T}/saber_sweep_contract.cpp")
mdojo_add_contract_test(saber_impact_contract
    SOURCES "${T}/saber_impact_contract.cpp")
mdojo_add_contract_test(saber_physical_response_contract
    SOURCES "${T}/saber_physical_response_contract.cpp")
mdojo_add_contract_test(bolt_energy_feedback_contract
    SOURCES "${T}/bolt_energy_feedback_contract.cpp")
mdojo_add_contract_test(melee_contact_contract
    SOURCES "${T}/melee_contact_contract.cpp")
mdojo_add_contract_test(basic_exercise_contract
    SOURCES "${T}/basic_exercise_contract.cpp")
mdojo_add_contract_test(attack_schedule_contract
    SOURCES "${T}/attack_schedule_contract.cpp")
mdojo_add_contract_test(attack_exposure_contract
    SOURCES "${T}/attack_exposure_contract.cpp")
mdojo_add_contract_test(quest_haptic_feedback_contract
    SOURCES "${T}/quest_haptic_feedback_contract.cpp")
mdojo_add_contract_test(metaimmortal_level_contract
    SOURCES "${T}/metaimmortal_level_contract.cpp")
mdojo_add_contract_test(combat_summary_contract
    SOURCES "${T}/combat_summary_contract.cpp")
mdojo_add_contract_test(movement_summary_contract
    SOURCES "${T}/movement_summary_contract.cpp")
mdojo_add_contract_test(reach_amplitude_contract
    SOURCES "${T}/reach_amplitude_contract.cpp")
add_test(NAME reach_amplitude_review_parity_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${T}/reach_amplitude_contract.py' '$<TARGET_FILE:reach_amplitude_contract>'")
set_tests_properties(reach_amplitude_review_parity_contract PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}"
    SKIP_RETURN_CODE 77
    TIMEOUT 60)
mdojo_add_contract_test(bounded_format_contract
    SOURCES "${T}/bounded_format_contract.cpp")
mdojo_add_contract_test(session_grade_contract
    SOURCES "${T}/session_grade_contract.cpp")
mdojo_add_contract_test(session_grade_parity_contract
    SOURCES "${T}/session_grade_parity_contract.cpp")
mdojo_add_contract_test(training_focus_contract
    SOURCES "${T}/training_focus_contract.cpp")
mdojo_add_contract_test(session_achievements_contract
    SOURCES "${T}/session_achievements_contract.cpp")
mdojo_add_contract_test(career_profile_contract
    SOURCES "${T}/career_profile_contract.cpp")
mdojo_add_contract_test(achievement_tracker_contract
    SOURCES "${T}/achievement_tracker_contract.cpp")
mdojo_add_contract_test(achievement_identity_contract
    SOURCES "${T}/achievement_identity_contract.cpp")
mdojo_add_contract_test(reach_coverage_contract
    SOURCES "${T}/reach_coverage_contract.cpp")
mdojo_add_contract_test(reach_explorer_contract
    SOURCES "${T}/reach_explorer_contract.cpp")
mdojo_add_contract_test(guided_reach_calibration_contract
    SOURCES "${T}/guided_reach_calibration_contract.cpp")
mdojo_add_contract_test(xr_frame_receipt_contract
    SOURCES "${T}/xr_frame_receipt_contract.cpp")
mdojo_add_contract_test(quest_frame_trace_contract
    SOURCES "${T}/quest_frame_trace_contract.cpp")
set_tests_properties(quest_frame_trace_contract PROPERTIES TIMEOUT 15)
mdojo_add_contract_test(recorded_view_origins_contract
    SOURCES "${T}/recorded_view_origins_contract.cpp")
set_tests_properties(recorded_view_origins_contract PROPERTIES TIMEOUT 15)
mdojo_add_contract_test(xr_reference_space_continuity_contract
    SOURCES "${T}/xr_reference_space_continuity_contract.cpp")
set_tests_properties(xr_reference_space_continuity_contract PROPERTIES TIMEOUT 15)
# Actual bootstrap source, fake native entry points; no loader/GPU library.
mdojo_add_contract_test(xr_context_disabled_contract
    SOURCES "${T}/xr_context_bootstrap_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/vk/XRContext.cpp")
set_tests_properties(xr_context_disabled_contract PROPERTIES TIMEOUT 15)
find_path(MDOJO_OPENXR_INCLUDE_DIR NAMES openxr/openxr.h)
if(MDOJO_OPENXR_INCLUDE_DIR)
    mdojo_add_contract_test(xr_context_bootstrap_contract
        SOURCES "${T}/xr_context_bootstrap_contract.cpp"
                "${MDOJO_ROOT}/mGFX/src/vk/XRContext.cpp")
    target_include_directories(xr_context_bootstrap_contract PRIVATE "${MDOJO_OPENXR_INCLUDE_DIR}")
    target_compile_definitions(xr_context_bootstrap_contract PRIVATE MGFX_ENABLE_XR)
    set_tests_properties(xr_context_bootstrap_contract PROPERTIES TIMEOUT 15)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        mdojo_add_contract_test(openxr_session_startup_contract
            SOURCES "${T}/openxr_session_startup_contract.cpp"
                    "${SRC}/xr/OpenXRSession.cpp")
        target_include_directories(openxr_session_startup_contract PRIVATE "${MDOJO_OPENXR_INCLUDE_DIR}")
        target_compile_definitions(openxr_session_startup_contract PRIVATE MDOJO_HAS_OPENXR)
        set_tests_properties(openxr_session_startup_contract PROPERTIES TIMEOUT 15)
    endif()
else()
    message(STATUS "mDojoXR contracts: skipping XR bootstrap contract (OpenXR headers unavailable)")
    message(STATUS "mDojoXR contracts: skipping headless XR startup contract (OpenXR headers unavailable)")
endif()
mdojo_add_contract_test(mgfx_xr_tracking_adapter_contract
    SOURCES "${T}/mgfx_xr_tracking_adapter_contract.cpp")
mdojo_add_contract_test(session_outcome_contract
    SESSION_ARG "session_outcome"
    SOURCES "${T}/session_outcome_contract.cpp")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    mdojo_add_contract_test(session_sidecar_path_contract
        SESSION_ARG "session_sidecar_path"
        SOURCES "${T}/session_sidecar_path_contract.cpp")
    set_tests_properties(session_sidecar_path_contract PROPERTIES TIMEOUT 15)
endif()
mdojo_add_contract_test(hud_layout_contract
    SOURCES "${T}/hud_layout_contract.cpp")
mdojo_add_contract_test(presentation_feedback_contract
    SOURCES "${T}/presentation_feedback_contract.cpp")
mdojo_add_contract_test(tracking_resume_feedback_contract
    SOURCES "${T}/tracking_resume_feedback_contract.cpp")
mdojo_add_contract_test(quest_hud_priority_contract
    SOURCES "${T}/quest_hud_priority_contract.cpp")
mdojo_add_contract_test(movement_coverage_contract
    SOURCES "${T}/movement_coverage_contract.cpp")
mdojo_add_contract_test(flow_quality_contract
    SOURCES "${T}/flow_quality_contract.cpp")
mdojo_add_contract_test(wellness_flow_contract
    SOURCES "${T}/wellness_flow_contract.cpp")
mdojo_add_contract_test(flow_progress_contract
    SOURCES "${T}/flow_progress_contract.cpp")
mdojo_add_contract_test(game_system_factory_contract
    SOURCES "${T}/game_system_factory_contract.cpp")
mdojo_add_contract_test(frame_stats_contract
    SOURCES "${T}/frame_stats_contract.cpp")
mdojo_add_contract_test(gfx_profile_contract
    SOURCES "${T}/gfx_profile_contract.cpp" "${SRC}/app/GfxProfileReport.cpp"
    SESSION_ARG "gfx-profile")
mdojo_add_contract_test(gfx_graph_pass_profile_contract
    SOURCES "${T}/gfx_graph_pass_profile_contract.cpp" "${SRC}/app/GfxProfileReport.cpp")
mdojo_add_contract_test(frame_gpu_timing_contract
    SOURCES "${T}/frame_gpu_timing_contract.cpp")
mdojo_add_contract_test(presentation_profile_contract
    SOURCES "${T}/presentation_profile_contract.cpp")
mdojo_add_contract_test(graphics_quality_control_contract
    SOURCES "${T}/graphics_quality_control_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/RenderQuality.cpp")
mdojo_add_contract_test(quest_room03m_launch_policy_contract
    SOURCES "${T}/quest_room03m_launch_policy_contract.cpp")
mdojo_add_contract_test(quest_room05c_launch_policy_contract
    SOURCES "${T}/quest_room05c_launch_policy_contract.cpp")
mdojo_add_contract_test(quest_room05b_launch_policy_contract
    SOURCES "${T}/quest_room05b_launch_policy_contract.cpp")
mdojo_add_contract_test(quest_launch_intent_decoder_contract
    SOURCES "${T}/quest_launch_intent_decoder_contract.cpp")
mdojo_add_contract_test(quest_adaptive_refresh_contract
    SOURCES "${T}/quest_adaptive_refresh_contract.cpp"
            "${SRC}/app/AppOptions.cpp")
target_link_libraries(quest_adaptive_refresh_contract PRIVATE "${MGFX_CORE_LIB}")
set_tests_properties(quest_adaptive_refresh_contract PROPERTIES TIMEOUT 15)
mdojo_add_contract_test(presentation_outcome_summary_contract
    SOURCES "${T}/presentation_outcome_summary_contract.cpp")
mdojo_add_contract_test(submitted_presentation_notice_contract
    SOURCES "${T}/submitted_presentation_notice_contract.cpp")
mdojo_add_contract_test(presentation_head_pose_contract
    SOURCES "${T}/presentation_head_pose_contract.cpp")
mdojo_add_contract_test(frame_outcome_contract
    SOURCES "${T}/frame_outcome_contract.cpp")
mdojo_add_contract_test(frame_slot_policy_contract
    SOURCES "${T}/frame_slot_policy_contract.cpp")
mdojo_add_contract_test(frame_submission_budget_contract
    SOURCES "${T}/frame_submission_budget_contract.cpp")
mdojo_add_contract_test(frame_presentation_policy_contract
    SOURCES "${T}/frame_presentation_policy_contract.cpp")
mdojo_add_contract_test(present_mode_policy_contract
    SOURCES "${T}/present_mode_policy_contract.cpp")
mdojo_add_contract_test(desktop_visual_profile_contract
    SOURCES "${T}/desktop_visual_profile_contract.cpp")
mdojo_add_contract_test(presentation_resource_refresh_contract
    SOURCES "${T}/presentation_resource_refresh_contract.cpp")
mdojo_add_contract_test(presentation_pipeline_plan_contract
    SOURCES "${T}/presentation_pipeline_plan_contract.cpp")
if(MDOJO_MGFX_SCENE_VK_LIBS_AVAILABLE)
    # Compile the material admission implementation from the current tree;
    # native context/buffer/image support comes from the configured archives.
    mdojo_add_contract_test(material_finite_native_contract LINK_MODE SCENE_VK
        SOURCES "${T}/material_finite_native_contract.cpp"
                "${MDOJO_ROOT}/mGFX/src/MaterialLibrary.cpp"
                "${MDOJO_ROOT}/mGFX/src/pbr/MaterialPack.cpp")
    set_tests_properties(material_finite_native_contract PROPERTIES LABELS gpu TIMEOUT 60)
    mdojo_add_contract_test(bolt_submission_contract LINK_MODE SCENE_VK
        SOURCES "${T}/bolt_submission_contract.cpp")
    set_tests_properties(bolt_submission_contract PROPERTIES LABELS gpu TIMEOUT 60)
    mdojo_add_contract_test(static_scene_draw_cache_contract LINK_MODE SCENE_VK
        SOURCES "${T}/static_scene_draw_cache_contract.cpp"
                "${MDOJO_ROOT}/mGFX/src/DrawQueue.cpp")
    set_tests_properties(static_scene_draw_cache_contract PROPERTIES LABELS gpu TIMEOUT 60)
    mdojo_add_contract_test(direct_scene_gpu_contract LINK_MODE SCENE_VK
        SOURCES "${T}/direct_scene_gpu_contract.cpp"
                "${MDOJO_ROOT}/mGFX/src/ScenePass.cpp"
                "${MDOJO_ROOT}/mGFX/src/ScenePass_Direct.cpp"
                "${MDOJO_ROOT}/mGFX/src/HZBPass.cpp"
                "${MDOJO_ROOT}/mGFX/src/CullingPass.cpp"
                "${MDOJO_ROOT}/mGFX/src/LightCullingPass.cpp"
                "${MDOJO_ROOT}/mGFX/src/TextPass.cpp"
                "${MDOJO_ROOT}/mGFX/src/ShadowPass.cpp"
                "${MDOJO_ROOT}/mGFX/src/MeshPass.cpp"
                "${MDOJO_ROOT}/mGFX/src/DrawQueue.cpp")
    target_include_directories(direct_scene_gpu_contract PRIVATE "${MDOJO_ROOT}/mGFX/src")
    # ScenePass pulls optional pass constructors that reflect shader bindings.
    # Standalone archive consumers must include that native provider explicitly.
    find_library(MDOJO_DIRECT_SCENE_REFLECT_LIB NAMES spirv-reflect-static
        PATHS "${MDOJO_BUILD_DIR}/_deps/spirv_reflect-build"
              "${MDOJO_ROOT}/build/_deps/spirv_reflect-build"
        NO_DEFAULT_PATH REQUIRED)
    mdojo_add_contract_test(composite_exposure_admission_contract LINK_MODE SCENE_VK
        SOURCES "${T}/composite_exposure_admission_contract.cpp"
                "${MDOJO_ROOT}/mGFX/src/PostProcessPipeline.cpp"
                "${MDOJO_ROOT}/mGFX/src/PostProcessPass.cpp"
                "${MDOJO_ROOT}/mGFX/src/AutoExposurePass.cpp"
                "${MDOJO_ROOT}/mGFX/src/HDRPass.cpp"
                "${MDOJO_ROOT}/mGFX/src/vk/RenderGraph.cpp")
    target_include_directories(composite_exposure_admission_contract PRIVATE "${MDOJO_ROOT}/mGFX/src")
    target_link_libraries(composite_exposure_admission_contract PRIVATE "${MDOJO_DIRECT_SCENE_REFLECT_LIB}")
    # Keep failure injection local to this executable; production Vulkan calls
    # and other contract targets are unchanged.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_definitions(composite_exposure_admission_contract PRIVATE MDOJO_WRAP_DESCRIPTOR_ALLOC=1)
        target_link_options(composite_exposure_admission_contract PRIVATE "-Wl,--wrap=vkAllocateDescriptorSets")
    endif()
    set_tests_properties(composite_exposure_admission_contract PROPERTIES LABELS gpu TIMEOUT 60
        WORKING_DIRECTORY "${MDOJO_BUILD_DIR}/mGFX")
    mdojo_add_contract_test(translucent_queue_contract LINK_MODE SCENE_VK
        SOURCES "${T}/translucent_queue_contract.cpp")
    target_include_directories(translucent_queue_contract PRIVATE "${MDOJO_ROOT}/mGFX/src")
    target_link_libraries(translucent_queue_contract PRIVATE "${MDOJO_DIRECT_SCENE_REFLECT_LIB}")
    set_tests_properties(translucent_queue_contract PROPERTIES LABELS gpu TIMEOUT 60
        WORKING_DIRECTORY "${MDOJO_BUILD_DIR}/mGFX")
    target_link_libraries(direct_scene_gpu_contract PRIVATE
        "${MDOJO_DIRECT_SCENE_REFLECT_LIB}" "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
    target_link_libraries(static_scene_draw_cache_contract PRIVATE "${MDOJO_DIRECT_SCENE_REFLECT_LIB}")
    # Optional hidden desktop integration; uses current production Engine/libs
    # and shaders. It skips without WSI rather than opening a visible fallback.
    mdojo_add_contract_test(visibility_policy_gpu_contract LINK_MODE SCENE_VK
        SOURCES "${T}/visibility_policy_gpu_contract.cpp")
    target_link_libraries(visibility_policy_gpu_contract PRIVATE
        "${MDOJO_DIRECT_SCENE_REFLECT_LIB}" "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
    set_tests_properties(visibility_policy_gpu_contract PROPERTIES LABELS gpu SKIP_RETURN_CODE 77 TIMEOUT 55
        WORKING_DIRECTORY "${MDOJO_BUILD_DIR}/mGFX")
    foreach(tier IN ITEMS mobile standard high)
        add_test(NAME visibility_policy_gpu_${tier} COMMAND visibility_policy_gpu_contract ${tier})
        set_tests_properties(visibility_policy_gpu_${tier} PROPERTIES LABELS gpu SKIP_RETURN_CODE 77 TIMEOUT 55
            WORKING_DIRECTORY "${MDOJO_BUILD_DIR}/mGFX")
    endforeach()
    target_link_libraries(bolt_submission_contract PRIVATE "${MDOJO_DIRECT_SCENE_REFLECT_LIB}")
    target_compile_definitions(direct_scene_gpu_contract PRIVATE
        DIRECT_SCENE_FONT="${MDOJO_ROOT}/mGFX/assets/fonts/default.ttf")
    set_tests_properties(direct_scene_gpu_contract PROPERTIES LABELS gpu TIMEOUT 60
        WORKING_DIRECTORY "${MDOJO_BUILD_DIR}/mGFX")
    mdojo_add_contract_test(direct_pipeline_gpu_contract LINK_MODE SCENE_VK
        SOURCES "${T}/direct_pipeline_gpu_contract.cpp")
    target_include_directories(direct_pipeline_gpu_contract PRIVATE "${MDOJO_ROOT}/mGFX/src")
    target_link_libraries(direct_pipeline_gpu_contract PRIVATE
        "${MDOJO_DIRECT_SCENE_REFLECT_LIB}" "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
    set_tests_properties(direct_pipeline_gpu_contract PROPERTIES LABELS gpu TIMEOUT 60
        WORKING_DIRECTORY "${MDOJO_BUILD_DIR}/mGFX")
    mdojo_add_contract_test(unlit_compact_shadow_contract LINK_MODE SCENE_VK
        SOURCES "${T}/unlit_compact_shadow_contract.cpp")
    target_include_directories(unlit_compact_shadow_contract PRIVATE "${MDOJO_ROOT}/mGFX/src")
    target_link_libraries(unlit_compact_shadow_contract PRIVATE
        "${MDOJO_DIRECT_SCENE_REFLECT_LIB}" "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
    set_tests_properties(unlit_compact_shadow_contract PROPERTIES LABELS gpu TIMEOUT 60
        WORKING_DIRECTORY "${MDOJO_BUILD_DIR}/mGFX")
    mdojo_add_contract_test(unlit_domain_array_earlyz_contract LINK_MODE SCENE_VK
        SOURCES "${T}/unlit_domain_array_earlyz_contract.cpp")
    target_include_directories(unlit_domain_array_earlyz_contract PRIVATE "${MDOJO_ROOT}/mGFX/src")
    target_link_libraries(unlit_domain_array_earlyz_contract PRIVATE
        "${MDOJO_DIRECT_SCENE_REFLECT_LIB}" "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
    set_tests_properties(unlit_domain_array_earlyz_contract PROPERTIES LABELS gpu TIMEOUT 60
        WORKING_DIRECTORY "${MDOJO_BUILD_DIR}/mGFX")
    mdojo_add_contract_test(direct_depth_mediump_contract LINK_MODE SCENE_VK
        SOURCES "${T}/direct_depth_mediump_contract.cpp")
    target_include_directories(direct_depth_mediump_contract PRIVATE "${MDOJO_ROOT}/mGFX/src")
    target_link_libraries(direct_depth_mediump_contract PRIVATE
        "${MDOJO_DIRECT_SCENE_REFLECT_LIB}" "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
    set_tests_properties(direct_depth_mediump_contract PROPERTIES LABELS gpu TIMEOUT 60
        WORKING_DIRECTORY "${MDOJO_BUILD_DIR}/mGFX")
endif()
mdojo_add_contract_test(simulation_clock_contract
    SOURCES "${T}/simulation_clock_contract.cpp")
mdojo_add_contract_test(session_runtime_contract
    SOURCES "${T}/session_runtime_contract.cpp")
mdojo_add_contract_test(session_execution_contract
    SOURCES "${T}/session_execution_contract.cpp"
            "${SRC}/app/SessionExecution.cpp"
            "${SRC}/tracking/TrackingPipeline.cpp"
            "${SRC}/tracking/ReplayTrackingSource.cpp"
            "${SRC}/persistence/BinarySessionReader.cpp"
            "${SRC}/persistence/BinarySessionWriter.cpp"
            "${SRC}/xr/OpenXRSession.cpp"
            "${MDOJO_ROOT}/mGFX/src/RenderQuality.cpp")
mdojo_add_contract_test(tracking_transition_effects_contract
    SOURCES "${T}/tracking_transition_effects_contract.cpp")
mdojo_add_contract_test(tracking_transition_notice_contract
    SOURCES "${T}/tracking_transition_notice_contract.cpp")
mdojo_add_contract_test(session_snapshot_contract
    SOURCES "${T}/session_snapshot_contract.cpp")
mdojo_add_contract_test(session_read_view_contract
    SOURCES "${T}/session_read_view_contract.cpp")
mdojo_add_contract_test(run_termination_contract
    SOURCES "${T}/run_termination_contract.cpp")
mdojo_add_contract_test(session_run_failure_contract
    SOURCES "${T}/session_run_failure_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/RenderQuality.cpp")
mdojo_add_contract_test(active_run_teardown_contract
    SOURCES "${T}/active_run_teardown_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/RenderQuality.cpp")
mdojo_add_contract_test(finalized_recording_contract
    SOURCES "${T}/finalized_recording_contract.cpp")
mdojo_add_contract_test(run_objective_contract
    SOURCES "${T}/run_objective_contract.cpp")
mdojo_add_contract_test(audio_contract
    SOURCES "${T}/audio_contract.cpp"
            "${SRC}/audio/AudioEngineFactory.cpp"
            "${SRC}/audio/MiniaudioEngine.cpp")
mdojo_add_contract_test(bounded_play_queue_contract
    SOURCES "${T}/bounded_play_queue_contract.cpp")
mdojo_add_contract_test(render_state_contract
    SOURCES "${T}/render_state_contract.cpp")
mdojo_add_contract_test(wind_uniform_contract
    SOURCES "${T}/wind_uniform_contract.cpp")
mdojo_add_contract_test(bounds_numeric_contract
    SOURCES "${T}/bounds_numeric_contract.cpp")
mdojo_add_contract_test(gameplay_analytical_bounds_contract
    SOURCES "${T}/gameplay_analytical_bounds_contract.cpp")
mdojo_add_contract_test(saber_trail_contract
    SOURCES "${T}/saber_trail_contract.cpp")

mdojo_add_contract_test(gameplay_impact_fx_contract
    SOURCES "${T}/gameplay_impact_fx_contract.cpp")
mdojo_add_contract_test(culling_stream_contract
    SOURCES "${T}/culling_stream_contract.cpp")
mdojo_add_contract_test(visibility_policy_contract
    SOURCES "${T}/visibility_policy_contract.cpp")
mdojo_add_contract_test(visibility_policy_implicit_contract
    SOURCES "${T}/visibility_policy_implicit_contract.cpp")
add_test(NAME culling_shader_boundary_contract
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/culling_shader_boundary_contract.py")
mdojo_add_contract_test(culling_descriptor_contract
    SOURCES "${T}/culling_descriptor_contract.cpp")
target_include_directories(culling_descriptor_contract PRIVATE
    "${MDOJO_ROOT}/mGFX/src")
mdojo_add_contract_test(vrs_capability_contract
    SOURCES "${T}/vrs_capability_contract.cpp")
mdojo_add_contract_test(post_process_ownership_contract
    SOURCES "${T}/post_process_ownership_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/RenderQuality.cpp")
mdojo_add_contract_test(environment_ibl_policy_contract
    SOURCES "${T}/environment_ibl_policy_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/RenderQuality.cpp")
mdojo_add_contract_test(scene_optional_pass_policy_contract
    SOURCES "${T}/scene_optional_pass_policy_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/RenderQuality.cpp")
mdojo_add_contract_test(render_ownership_drift_contract
    SOURCES "${T}/render_ownership_drift_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/RenderQuality.cpp")
mdojo_add_contract_test(presentation_path_policy_contract
    SOURCES "${T}/presentation_path_policy_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/RenderQuality.cpp")
mdojo_add_contract_test(presentation_attachment_policy_contract
    SOURCES "${T}/presentation_attachment_policy_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/RenderQuality.cpp")
mdojo_add_contract_test(shadow_ownership_policy_contract
    SOURCES "${T}/shadow_ownership_policy_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/RenderQuality.cpp")
mdojo_add_contract_test(render_speckle_safety_contract
    SOURCES "${T}/render_speckle_safety_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/RenderQuality.cpp")
mdojo_add_contract_test(render_publication_contract
    SOURCES "${T}/render_publication_contract.cpp")
mdojo_add_contract_test(transfer_acquire_contract
    SOURCES "${T}/transfer_acquire_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/TransferAcquireQueue.cpp")
# Compile the production queue against isolated immutable native-owner doubles;
# no GPU library may be linked into this headless transaction contract.
target_include_directories(transfer_acquire_contract BEFORE PRIVATE
    "${T}/support/transfer_acquire")
target_link_libraries(transfer_acquire_contract PRIVATE Threads::Threads)
mdojo_add_contract_test(render_submission_contract
    SOURCES "${T}/render_submission_contract.cpp")
mdojo_add_contract_test(asset_skinning_validation_contract
    SOURCES "${T}/asset_skinning_validation_contract.cpp")
mdojo_add_contract_test(source_skin_palette_contract
    SOURCES "${T}/source_skin_palette_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/AssetValidation.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/TexturePayload.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/Animator.cpp")
target_link_libraries(source_skin_palette_contract PRIVATE Threads::Threads)
mdojo_add_contract_test(mesh_admission_contract
    SOURCES "${T}/mesh_admission_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/AssetValidation.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/TexturePayload.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/Animator.cpp")
target_link_libraries(mesh_admission_contract PRIVATE Threads::Threads)
mdojo_add_contract_test(material_finite_admission_contract
    SOURCES "${T}/material_finite_admission_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/pbr/MaterialPack.cpp")
mdojo_add_contract_test(material_texture_assignments_contract
    SOURCES "${T}/material_texture_assignments_contract.cpp")
mdojo_add_contract_test(texture_decode_contract
    SOURCES "${T}/texture_decode_contract.cpp")
target_include_directories(texture_decode_contract PRIVATE
    "${MDOJO_BUILD_DIR}/_deps/tinygltf-src"
    "${MDOJO_ROOT}/build/_deps/tinygltf-src")
target_link_libraries(texture_decode_contract PRIVATE Threads::Threads)
set_tests_properties(texture_decode_contract PROPERTIES TIMEOUT 15)
mdojo_add_contract_test(embedded_scene_sources_contract
    SOURCES "${T}/embedded_scene_sources_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/core/TaskGraph.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/TextureDecode.cpp")
# Isolated real stb implementation: no loader or prebuilt scene archive.
target_compile_definitions(embedded_scene_sources_contract PRIVATE STB_IMAGE_IMPLEMENTATION)
target_include_directories(embedded_scene_sources_contract SYSTEM PRIVATE
    "${MDOJO_BUILD_DIR}/_deps/tinygltf-src"
    "${MDOJO_ROOT}/build/_deps/tinygltf-src")
target_link_libraries(embedded_scene_sources_contract PRIVATE Threads::Threads)
set_tests_properties(embedded_scene_sources_contract PROPERTIES TIMEOUT 15)
add_test(NAME material_texture_assignments_python_contract
    COMMAND python3 "${T}/material_texture_assignments_contract.py")
set_tests_properties(material_texture_assignments_python_contract PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}" TIMEOUT 30
    ENVIRONMENT "MDOJO_MATERIAL_ASSIGNMENTS_EMITTER=$<TARGET_FILE:material_texture_assignments_contract>;PYTHONDONTWRITEBYTECODE=1")
add_test(NAME texture_content_policy_contract
    COMMAND python3 "${T}/texture_content_policy_contract.py")
set_tests_properties(texture_content_policy_contract PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}" TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME desktop_demo_evidence_contract
    COMMAND python3 "${T}/desktop_demo_evidence_contract.py")
set_tests_properties(desktop_demo_evidence_contract PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}" TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME recording_activity_contract
    COMMAND python3 "${T}/recording_activity_contract.py")
set_tests_properties(recording_activity_contract PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}" TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME report_activity_review_contract
    COMMAND python3 "${T}/report_activity_review_contract.py")
set_tests_properties(report_activity_review_contract PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}" TIMEOUT 30
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
mdojo_add_contract_test(frame_pass_admission_contract
    SOURCES "${T}/frame_pass_admission_contract.cpp")
mdojo_add_contract_test(vertex_input_layout_contract
    SOURCES "${T}/vertex_input_layout_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/vk/Mesh.cpp")
# Mesh.cpp also contains device-owning helpers that this ABI-only contract
# never reaches. Keep the test headless by discarding those unused sections
# rather than requiring the full mGFX/Vulkan link closure.
target_compile_options(vertex_input_layout_contract PRIVATE
    -ffunction-sections -fdata-sections)
target_link_options(vertex_input_layout_contract PRIVATE
    -Wl,--gc-sections)
mdojo_add_contract_test(refraction_capture_contract
    SOURCES "${T}/refraction_capture_contract.cpp")
add_test(NAME preview_capture_health_contract
    COMMAND python3 "${MDOJO_ROOT}/tools/check_preview_capture_health.py" --self-test)
set_tests_properties(preview_capture_health_contract PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}"
    TIMEOUT 15)
add_test(NAME ambient_probe_evidence_contract
    COMMAND python3 "${MDOJO_ROOT}/tools/compare_ambient_probe_evidence.py" --self-test)
set_tests_properties(ambient_probe_evidence_contract PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}"
    TIMEOUT 15)
mdojo_add_contract_test(scene_layout_contract
    LINK_MODE SCENE_VK
    SOURCES "${T}/scene_layout_contract.cpp")
mdojo_add_contract_test(hex_glow_mipmap_contract
    SOURCES "${T}/hex_glow_mipmap_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/TexturePayload.cpp")
mdojo_add_contract_test(asset_placement_contract
    SOURCES "${T}/asset_placement_contract.cpp")
mdojo_add_contract_test(asset_bounds_contract
    SOURCES "${T}/asset_bounds_contract.cpp")
mdojo_add_contract_test(asset_adoption_contract
    SOURCES "${T}/asset_adoption_contract.cpp")
mdojo_add_contract_test(session_writer_contract
    SESSION_ARG "session_writer"
    SOURCES "${T}/session_writer_contract.cpp" "${SRC}/persistence/BinarySessionWriter.cpp")
mdojo_add_contract_test(recording_start_failure_contract
    SESSION_ARG "recording_start_failure"
    SOURCES "${T}/recording_start_failure_contract.cpp"
            "${SRC}/persistence/BinarySessionWriter.cpp"
            "${SRC}/persistence/BinarySessionReader.cpp")
set_tests_properties(recording_start_failure_contract PROPERTIES TIMEOUT 15)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    mdojo_add_contract_test(recording_publication_contract
        SESSION_ARG "recording_publication"
        SOURCES "${T}/recording_publication_contract.cpp"
                "${SRC}/persistence/BinarySessionWriter.cpp"
                "${SRC}/persistence/BinarySessionReader.cpp")
    set_tests_properties(recording_publication_contract PROPERTIES TIMEOUT 15)
    mdojo_add_contract_test(recording_final_io_contract
        SESSION_ARG "recording_final_io"
        SOURCES "${T}/recording_final_io_contract.cpp"
                "${SRC}/persistence/BinarySessionWriter.cpp"
                "${SRC}/persistence/BinarySessionReader.cpp")
    target_link_options(recording_final_io_contract PRIVATE
        "-Wl,--wrap=fwrite" "-Wl,--wrap=fflush"
        "-Wl,--wrap=fsync" "-Wl,--wrap=fclose")
    set_tests_properties(recording_final_io_contract PROPERTIES TIMEOUT 15)
    mdojo_add_contract_test(recording_chunk_io_contract
        SESSION_ARG "recording_chunk_io"
        SOURCES "${T}/recording_chunk_io_contract.cpp"
                "${SRC}/persistence/BinarySessionWriter.cpp"
                "${SRC}/persistence/BinarySessionReader.cpp")
    target_link_options(recording_chunk_io_contract PRIVATE
        "-Wl,--wrap=fwrite" "-Wl,--wrap=fflush")
    set_tests_properties(recording_chunk_io_contract PROPERTIES TIMEOUT 15)
    mdojo_add_contract_test(recording_file_adoption_contract
        SESSION_ARG "recording_file_adoption"
        SOURCES "${T}/recording_file_adoption_contract.cpp"
                "${SRC}/persistence/BinarySessionWriter.cpp"
                "${SRC}/persistence/BinarySessionReader.cpp")
    target_link_options(recording_file_adoption_contract PRIVATE "-Wl,--wrap=fdopen")
    set_tests_properties(recording_file_adoption_contract PROPERTIES TIMEOUT 15)
    mdojo_add_contract_test(recording_descriptor_contract
        SESSION_ARG "recording_descriptor"
        SOURCES "${T}/recording_descriptor_contract.cpp"
                "${SRC}/persistence/BinarySessionWriter.cpp"
                "${SRC}/persistence/BinarySessionReader.cpp")
    set_tests_properties(recording_descriptor_contract PROPERTIES TIMEOUT 15)
    mdojo_add_contract_test(recording_start_rollback_contract
        SESSION_ARG "recording_start_rollback"
        SOURCES "${T}/recording_start_rollback_contract.cpp"
                "${SRC}/persistence/BinarySessionWriter.cpp")
    target_link_options(recording_start_rollback_contract PRIVATE
        "-Wl,--wrap=fwrite" "-Wl,--wrap=fflush")
    set_tests_properties(recording_start_rollback_contract PROPERTIES TIMEOUT 15)
endif()
mdojo_add_contract_test(empty_recording_cleanup_contract
    SESSION_ARG "empty_recording_cleanup"
    SOURCES "${T}/empty_recording_cleanup_contract.cpp"
            "${SRC}/persistence/BinarySessionWriter.cpp"
            "${SRC}/persistence/BinarySessionReader.cpp")
set_tests_properties(empty_recording_cleanup_contract PROPERTIES TIMEOUT 15)
mdojo_add_contract_test(mock_recording_smoke
    SESSION_ARG "mock_recording"
    SOURCES "${T}/mock_recording_smoke.cpp"
            "${SRC}/persistence/BinarySessionReader.cpp"
            "${SRC}/tracking/ReplayTrackingSource.cpp"
            "${SRC}/persistence/BinarySessionWriter.cpp")
# The fixture-based Python checks below cannot prove that the current C++
# writer still produces reviewable output. Generate one fresh raw-only session,
# then require both Python consumers to preserve its structural and provenance
# facts without inventing sidecar evidence.
add_test(NAME fresh_recording_review_closure
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
recording_dir='${MDOJO_TEST_SESSION_DIR}/fresh_recording_review'; path_file='${MDOJO_TEST_SESSION_DIR}/fresh_recording_review.path'; rm -rf \"\$recording_dir\" \"\$path_file\"; \
mkdir -p \"\$recording_dir\" && '$<TARGET_FILE:mock_recording_smoke>' \"\$recording_dir\" > \"\$path_file\" && \
session_path=\$(tail -n 1 \"\$path_file\") && \
exec python3 '${MDOJO_ROOT}/tools/check_fresh_recording_review.py' \"\$session_path\"")
set_tests_properties(fresh_recording_review_closure PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}"
    SKIP_RETURN_CODE 77
    TIMEOUT 60)
mdojo_add_contract_test(tracking_pipeline_contract
    SESSION_ARG "tracking_pipeline"
    SOURCES "${T}/tracking_pipeline_contract.cpp"
            "${SRC}/tracking/TrackingPipeline.cpp"
            "${SRC}/tracking/ReplayTrackingSource.cpp"
            "${SRC}/persistence/BinarySessionReader.cpp"
            "${SRC}/xr/OpenXRSession.cpp"
            "${SRC}/persistence/BinarySessionWriter.cpp")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    mdojo_add_contract_test(session_run_preparation_contract
        SESSION_ARG "session_run_preparation"
        SOURCES "${T}/session_run_preparation_contract.cpp"
                "${SRC}/tracking/TrackingPipeline.cpp"
                "${SRC}/tracking/ReplayTrackingSource.cpp"
                "${SRC}/persistence/BinarySessionReader.cpp"
                "${SRC}/persistence/BinarySessionWriter.cpp"
                "${SRC}/xr/OpenXRSession.cpp")
    target_link_libraries(session_run_preparation_contract PRIVATE Threads::Threads)
    set_tests_properties(session_run_preparation_contract PROPERTIES TIMEOUT 15)
endif()
mdojo_add_contract_test(tracking_shutdown_failure_contract
    SESSION_ARG "tracking_shutdown_failure"
    SOURCES "${T}/tracking_shutdown_failure_contract.cpp"
            "${SRC}/tracking/TrackingPipeline.cpp"
            "${SRC}/tracking/ReplayTrackingSource.cpp"
            "${SRC}/persistence/BinarySessionReader.cpp"
            "${SRC}/persistence/BinarySessionWriter.cpp"
            "${SRC}/xr/OpenXRSession.cpp")
set_tests_properties(tracking_shutdown_failure_contract PROPERTIES TIMEOUT 15)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    mdojo_add_contract_test(session_finalization_contract
        SESSION_ARG "session_finalization"
        SOURCES "${T}/session_finalization_contract.cpp"
                "${MDOJO_ROOT}/mGFX/src/RenderQuality.cpp"
                "${SRC}/app/SessionFinalization.cpp"
                "${SRC}/tracking/TrackingPipeline.cpp"
                "${SRC}/tracking/ReplayTrackingSource.cpp"
                "${SRC}/persistence/BinarySessionReader.cpp"
                "${SRC}/persistence/BinarySessionWriter.cpp"
                "${SRC}/xr/OpenXRSession.cpp")
    set_tests_properties(session_finalization_contract PROPERTIES TIMEOUT 15)
endif()
mdojo_add_contract_test(replay_tracking_contract
    SESSION_ARG "replay_tracking"
    SOURCES "${T}/replay_tracking_contract.cpp"
            "${SRC}/app/AppOptions.cpp"
            "${SRC}/tracking/TrackingPipeline.cpp"
            "${SRC}/tracking/ReplayTrackingSource.cpp"
            "${SRC}/persistence/BinarySessionReader.cpp"
            "${SRC}/persistence/BinarySessionWriter.cpp"
            "${SRC}/xr/OpenXRSession.cpp")

# The C++ contract generates CRC-valid semantic mutations; run the Python
# review reader over the same artifacts so replay and offline analysis cannot
# silently drift on which recordings they accept.
add_test(NAME replay_semantic_parity
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
'${CMAKE_CURRENT_BINARY_DIR}/replay_tracking_contract' '${MDOJO_TEST_SESSION_DIR}/replay_semantic_parity' && \
python3 '${MDOJO_ROOT}/tools/check_replay_semantic_parity.py' '${MDOJO_TEST_SESSION_DIR}/replay_semantic_parity'")
set_tests_properties(replay_semantic_parity PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}"
    SKIP_RETURN_CODE 77
    TIMEOUT 60)

add_test(NAME achievement_identity_parity
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
'${CMAKE_CURRENT_BINARY_DIR}/achievement_identity_contract' > '${MDOJO_TEST_SESSION_DIR}/achievement_identity.txt' && \
python3 '${MDOJO_ROOT}/tools/check_achievement_identity_parity.py' '${MDOJO_TEST_SESSION_DIR}/achievement_identity.txt'")
set_tests_properties(achievement_identity_parity PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}"
    SKIP_RETURN_CODE 77
    TIMEOUT 60)
mdojo_add_contract_test(scene_theme_selection_contract
    LINK_MODE SCENE
    SOURCES "${T}/scene_theme_selection_contract.cpp"
            "${SRC}/render/DojoForestRoom.cpp"
            "${SRC}/render/DojoForestAstraRoom.cpp"
            "${SRC}/render/forest/ForestBotanyGeometry.cpp"
            "${SRC}/app/AppOptions.cpp"
            "${SRC}/assets/style/DojoRoomStyle.cpp"
            "${SRC}/assets/style/SceneStyleAssets.cpp"
            "${SRC}/assets/style/SceneStyle.cpp"
            "${SRC}/assets/style/SurfaceCatalog.cpp"
            "${SRC}/assets/style/SurfaceMapping.cpp"
            "${SRC}/assets/style/SourceAnchor.cpp"
            "${SRC}/assets/style/SurfacePartition.cpp"
            "${SRC}/assets/AssetContentDigest.cpp"
            "${SRC}/render/DojoStylePublicationIdentity.cpp")
if(TARGET scene_theme_selection_contract)
    target_link_libraries(scene_theme_selection_contract PRIVATE
        "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
endif()
mdojo_add_contract_test(theme_palette_contract
    LINK_MODE SCENE
    SESSION_ARG theme-palette
    SOURCES "${T}/theme_palette_contract.cpp"
            "${SRC}/assets/style/SourceAnchor.cpp"
            "${SRC}/assets/style/SceneStyleAssets.cpp"
            "${SRC}/assets/style/SceneStyle.cpp"
            "${SRC}/assets/style/SurfaceCatalog.cpp"
            "${SRC}/assets/style/SurfaceMapping.cpp"
            "${SRC}/assets/AssetContentDigest.cpp")
if(TARGET theme_palette_contract)
    target_link_libraries(theme_palette_contract PRIVATE
        "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
endif()
mdojo_add_contract_test(implicit_surface_style_contract
    LINK_MODE SCENE
    SOURCES "${T}/implicit_surface_style_contract.cpp"
            "${SRC}/assets/style/SceneStyle.cpp"
            "${SRC}/assets/style/SurfaceCatalog.cpp"
            "${SRC}/assets/style/SurfaceMapping.cpp"
            "${SRC}/assets/AssetContentDigest.cpp")
if(TARGET implicit_surface_style_contract)
    target_link_libraries(implicit_surface_style_contract PRIVATE
        "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
endif()
# Compile the current cache/encoded-source boundary directly; an older mGFX
# archive must not accidentally qualify a recent inline URI or LRU change.
mdojo_add_contract_test(gltf_accessor_animation_contract
    LINK_MODE SCENE
    SESSION_ARG gltf-accessor-animation
    SOURCES "${T}/gltf_accessor_animation_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/gltf/GLTFLoader.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/UniversalAssetLoader.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/Animator.cpp")
if(TARGET gltf_accessor_animation_contract)
    target_include_directories(gltf_accessor_animation_contract PRIVATE
        "${MDOJO_BUILD_DIR}/_deps/tinygltf-src")
    target_link_libraries(gltf_accessor_animation_contract PRIVATE
        "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a" Threads::Threads)
    set_tests_properties(gltf_accessor_animation_contract PROPERTIES TIMEOUT 60)
endif()
mdojo_add_contract_test(asset_loader_failure_contract
    LINK_MODE SCENE
    SESSION_ARG asset-loader-failure
    SOURCES "${T}/asset_loader_failure_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/UniversalAssetLoader.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/TextureDecode.cpp"
            "${SRC}/assets/ScenePreparation.cpp")
if(TARGET asset_loader_failure_contract)
    target_include_directories(asset_loader_failure_contract PRIVATE
        "${MDOJO_BUILD_DIR}/_deps/stb-src")
    target_link_libraries(asset_loader_failure_contract PRIVATE
        "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
endif()
mdojo_add_contract_test(asset_loader_cache_contract
    LINK_MODE SCENE
    SESSION_ARG asset-loader-cache
    SOURCES "${T}/asset_loader_cache_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/UniversalAssetLoader.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/TextureDecode.cpp"
            "${SRC}/assets/ScenePreparation.cpp")
if(TARGET asset_loader_cache_contract)
    target_include_directories(asset_loader_cache_contract PRIVATE
        "${MDOJO_BUILD_DIR}/_deps/stb-src")
    target_link_libraries(asset_loader_cache_contract PRIVATE
        "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a" Threads::Threads)
    set_tests_properties(asset_loader_cache_contract PROPERTIES TIMEOUT 15)
endif()
mdojo_add_contract_test(scene_preparation_contract
    LINK_MODE SCENE
    SOURCES "${T}/scene_preparation_contract.cpp"
            "${SRC}/assets/ScenePreparation.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/TextureDecode.cpp")
if(TARGET scene_preparation_contract)
    target_include_directories(scene_preparation_contract PRIVATE
        "${MDOJO_BUILD_DIR}/_deps/stb-src")
    target_link_libraries(scene_preparation_contract PRIVATE
        "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
endif()
mdojo_add_contract_test(asset_cpu_preparation_contract
    LINK_MODE SCENE
    SOURCES "${T}/asset_cpu_preparation_contract.cpp"
            "${SRC}/assets/ScenePreparation.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/TextureDecode.cpp")
if(TARGET asset_cpu_preparation_contract)
    target_include_directories(asset_cpu_preparation_contract PRIVATE
        "${MDOJO_BUILD_DIR}/_deps/stb-src")
    target_link_libraries(asset_cpu_preparation_contract PRIVATE
        "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
endif()
# Keep both CPU preflight entry points on the same source/link closure. The
# standalone tree consumes prebuilt mGFX libraries and never builds the app.
set(MDOJO_PREFLIGHT_SOURCES
    "${SRC}/assets/DojoAssetPreflight.cpp"
    "${SRC}/assets/DojoDecorationPreparation.cpp"
    "${SRC}/render/DojoDecorationGeometry.cpp"
    "${SRC}/render/DojoDecorationLayout.cpp"
    "${SRC}/assets/DojoAssetCpuLoad.cpp"
    "${SRC}/assets/ScenePreparation.cpp"
    "${SRC}/assets/AssetContentDigest.cpp"
    "${SRC}/assets/style/DojoRoomStyle.cpp"
    "${SRC}/assets/style/SceneStyle.cpp"
    "${SRC}/assets/style/SurfaceMapping.cpp"
    "${SRC}/assets/style/SceneStyleAssets.cpp"
    "${SRC}/assets/style/SourceAnchor.cpp"
    "${SRC}/assets/style/SurfaceCatalog.cpp"
    "${SRC}/assets/style/SurfacePartition.cpp")
mdojo_add_contract_test(saber_asset_preparation_contract
    LINK_MODE SCENE
    SOURCES "${T}/saber_asset_preparation_contract.cpp"
            "${SRC}/assets/DojoAssetPreparation.cpp"
            "${SRC}/assets/DojoSaberPresentationPrep.cpp"
            ${MDOJO_PREFLIGHT_SOURCES})
if(TARGET saber_asset_preparation_contract)
    target_link_libraries(saber_asset_preparation_contract PRIVATE
        "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
endif()
mdojo_add_contract_test(asset_preflight_contract
    LINK_MODE SCENE
    SOURCES "${T}/asset_preflight_contract.cpp"
            "${SRC}/app/AppOptions.cpp"
            ${MDOJO_PREFLIGHT_SOURCES})
mdojo_add_contract_test(asset_preflight_command_contract
    LINK_MODE SCENE
    SOURCES "${T}/asset_preflight_command_contract.cpp"
            "${SRC}/app/AssetPreflightCommand.cpp"
            ${MDOJO_PREFLIGHT_SOURCES})
foreach(preflight_target IN ITEMS asset_preflight_contract asset_preflight_command_contract)
    if(TARGET ${preflight_target})
        target_link_libraries(${preflight_target} PRIVATE
            "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
    endif()
endforeach()

# The command contract emits both selected-room variants; parse the reports
# independently so a syntactically broken JSON writer cannot pass on string
# fragments alone. The command target is scene-linked and may be intentionally
# absent in headless-only discovery, so never leave a dangling generator
# expression when its prebuilt libraries are unavailable.
if(TARGET asset_preflight_command_contract)
    add_test(NAME asset_preflight_report_json_contract
        COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
report_dir='${MDOJO_TEST_SESSION_DIR}/asset_preflight_json'; rm -rf \"\$report_dir\"; \
mkdir -p \"\$report_dir\" && '$<TARGET_FILE:asset_preflight_command_contract>' \"\$report_dir\" && \
python3 '${MDOJO_ROOT}/tools/check_asset_preflight_report.py' \"\$report_dir\" && \
exec python3 '${MDOJO_ROOT}/tests/asset_preflight_style_report_contract.py' \"\$report_dir\"")
    set_tests_properties(asset_preflight_report_json_contract PROPERTIES
        WORKING_DIRECTORY "${MDOJO_ROOT}"
        SKIP_RETURN_CODE 77
        TIMEOUT 60)

    add_test(NAME asset_preflight_session_provenance_join_contract
        COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
report_dir='${MDOJO_TEST_SESSION_DIR}/asset_preflight_session_join'; rm -rf \"\$report_dir\"; \
mkdir -p \"\$report_dir\" && '$<TARGET_FILE:asset_preflight_command_contract>' \"\$report_dir\" && \
exec python3 '${MDOJO_ROOT}/tools/compare_asset_provenance.py' \
\"\$report_dir/default.json\" \"\$report_dir/session-context-default.json\"")
    set_tests_properties(asset_preflight_session_provenance_join_contract PROPERTIES
        WORKING_DIRECTORY "${MDOJO_ROOT}"
        SKIP_RETURN_CODE 77
        TIMEOUT 60)
endif()

# The preflight/session join is a pure Python review contract. Keep it in the
# standalone CTest tree as well as the shell runner so current receipt-schema
# and fallback-transition validation cannot silently drop out of either path.
add_test(NAME asset_provenance_comparison_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_asset_provenance_comparison.py'")
set_tests_properties(asset_provenance_comparison_contract PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}"
    SKIP_RETURN_CODE 77
    TIMEOUT 60)

# ── Python session-tool trust ────────────────────────────────────────────────
# The tools under tools/ are the *reference* validators for the .mdojoxr
# format and its JSON sidecars; running them here means a writer/format
# change cannot silently break the review layer while the C++ contracts
# stay green. Both run against the committed replay fixture (the same one
# the visual goldens use). report_session additionally exercises its
# degrade-gracefully branch: the fixture has no sidecars beside it.
# Skips cleanly (exit 77) when python3 is absent.
set(MDOJO_SESSION_FIXTURE "${MDOJO_ROOT}/tests/fixtures/golden_tracking.mdojoxr")

add_test(NAME session_tools_inspect_fixture
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/inspect_session.py' '${MDOJO_SESSION_FIXTURE}'")
add_test(NAME session_tools_inspect_tracking_loss_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/inspect_session.py' --self-test")
add_test(NAME session_tools_report_fixture
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/report_session.py' '${MDOJO_SESSION_FIXTURE}'")
add_test(NAME report_movement_evidence_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_report_movement_evidence.py'")
add_test(NAME report_objective_outcome_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_report_objective_outcome.py'")
add_test(NAME report_continuation_actions_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_report_continuation_actions.py'")
add_test(NAME report_preview_provenance_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_report_preview_provenance.py'")
add_test(NAME report_presentation_evidence_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_report_presentation_evidence.py'")
add_test(NAME report_presentation_outcomes_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_report_presentation_outcomes.py'")
add_test(NAME report_recording_policy_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_report_recording_policy.py'")
add_test(NAME report_summary_provenance_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_report_summary_provenance.py'")
add_test(NAME report_cli_provenance_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tests/report_cli_provenance_contract.py'")
set_tests_properties(report_cli_provenance_contract PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}" SKIP_RETURN_CODE 77 TIMEOUT 60
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME interruption_checkpoint_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tests/interruption_checkpoint_contract.py'")
set_tests_properties(interruption_checkpoint_contract PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}" SKIP_RETURN_CODE 77 TIMEOUT 60
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME report_numeric_context_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tests/report_numeric_context_contract.py'")
set_tests_properties(report_numeric_context_contract PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}" SKIP_RETURN_CODE 77 TIMEOUT 60
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME report_career_numeric_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tests/report_career_numeric_contract.py'")
set_tests_properties(report_career_numeric_contract PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}" SKIP_RETURN_CODE 77 TIMEOUT 60
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME report_sidecar_type_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tests/report_sidecar_type_contract.py'")
set_tests_properties(report_sidecar_type_contract PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}" SKIP_RETURN_CODE 77 TIMEOUT 60
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME report_admission_flow_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tests/report_admission_flow_contract.py'")
set_tests_properties(report_admission_flow_contract PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}" SKIP_RETURN_CODE 77 TIMEOUT 60
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
add_test(NAME reinterpretation_review_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_reinterpretation_review.py'")
add_test(NAME progress_report_provenance_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_progress_report_provenance.py'")
add_test(NAME progress_report_cohort_timeline_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_progress_report_cohort_timeline.py'")
add_test(NAME basic_exercise_review_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_basic_exercise_review.py'")
add_test(NAME attack_schedule_review_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_attack_schedule_review.py'")
add_test(NAME attack_exposure_review_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_attack_exposure_review.py'")
add_test(NAME progress_report_incomplete_session_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_progress_report_incomplete_session.py'")
add_test(NAME career_ingress_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_career_ingress.py'")
add_test(NAME report_tracking_provenance_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_report_tracking_provenance.py'")
add_test(NAME session_tools_reachmap_fixture
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/reach_map.py' '${MDOJO_SESSION_FIXTURE}'")
add_test(NAME session_report_achievement_targets
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_report_achievement_targets.py'")
add_test(NAME visual_golden_provenance
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_visual_provenance.py'")
add_test(NAME tier_smoke_provenance_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_tier_smoke_provenance.py' --self-test")
add_test(NAME pacing_probe_evidence_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_pacing_probe_evidence.py' --self-test")
add_test(NAME source_composition_contract
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_source_composition.py'")
# Cross-language guard: report_session.py's session_grade must reproduce the
# committed golden (tests/fixtures/session_grade_cases.json) that the C++
# session_grade_parity_contract generates from movement/SessionGrade.h, so the
# two grade implementations can never silently diverge.
add_test(NAME session_grade_parity
    COMMAND bash -c "command -v python3 >/dev/null 2>&1 || exit 77; \
exec python3 '${MDOJO_ROOT}/tools/check_session_grade_parity.py'")
set_tests_properties(session_tools_inspect_fixture session_tools_inspect_tracking_loss_contract
                     session_tools_report_fixture
                     session_tools_reachmap_fixture session_report_achievement_targets
                     report_objective_outcome_contract
                     report_presentation_outcomes_contract
                     report_recording_policy_contract
                     report_tracking_provenance_contract
                     reinterpretation_review_contract
                     progress_report_cohort_timeline_contract
                     basic_exercise_review_contract
                     attack_schedule_review_contract
                     attack_exposure_review_contract
                     session_grade_parity visual_golden_provenance
                     tier_smoke_provenance_contract source_composition_contract
                     pacing_probe_evidence_contract
    PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}"
    SKIP_RETURN_CODE 77
    TIMEOUT 60)

# ── Visual golden regression ─────────────────────────────────────────────────
# Renders each mode through the real app + GPU and block-diffs a deterministic
# frame against tests/goldens/*.golden.json (the executable definition of
# "the dojo scene looks right"). Skips cleanly (exit 77) when the mdojoxr
# binary or a display is absent, so headless ctest runs stay green.
add_test(NAME visual_golden_regression
    COMMAND bash "${MDOJO_ROOT}/tools/run_visual_goldens.sh")
set_tests_properties(visual_golden_regression PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}"
    SKIP_RETURN_CODE 77
    TIMEOUT 175)

# ── Render-tier boot smoke ───────────────────────────────────────────────────
# Boots every render preset and asserts basic/mobile/standard/high exit clean
# while ultra merely does not hard-crash. Fences the clustered-lighting
# refactor's ungated-shadow-pass regression (basic/mobile segfaulted on frame 0;
# only standard was ever exercised). Skips cleanly (exit 77) with no binary/display.
add_test(NAME render_tier_smoke
    COMMAND bash "${MDOJO_ROOT}/tools/run_tier_smoke.sh")
set_tests_properties(render_tier_smoke PROPERTIES
    WORKING_DIRECTORY "${MDOJO_ROOT}"
    SKIP_RETURN_CODE 77
    TIMEOUT 175)

mdojo_add_contract_test(player_turn_contract
    SOURCES "${T}/player_turn_contract.cpp")

mdojo_add_contract_test(forest_lichtung_room_contract
    LINK_MODE SCENE
    SOURCES "${T}/forest_lichtung_room_contract.cpp"
            "${SRC}/app/AppOptions.cpp"
            "${SRC}/assets/ScenePreparation.cpp"
            "${SRC}/render/DojoForestRoom.cpp"
            "${SRC}/render/forest/ForestBotanyGeometry.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/TextureDecode.cpp")
if(TARGET forest_lichtung_room_contract)
    target_include_directories(forest_lichtung_room_contract PRIVATE
        "${MDOJO_BUILD_DIR}/_deps/stb-src")
    target_link_libraries(forest_lichtung_room_contract PRIVATE
        "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
    add_test(NAME forest_staged_detail_contract
        COMMAND forest_lichtung_room_contract --staged-detail)
    set_tests_properties(forest_staged_detail_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME forest_petal_output_contract
        COMMAND forest_lichtung_room_contract --petal-output)
    set_tests_properties(forest_petal_output_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME forest_colony_rig_contract
        COMMAND forest_lichtung_room_contract --colony-rig)
    set_tests_properties(forest_colony_rig_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME forest_petal_orientation_contract
        COMMAND forest_lichtung_room_contract --petal-orientation)
    set_tests_properties(forest_petal_orientation_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
endif()

mdojo_add_contract_test(forest_astra_room_contract
    LINK_MODE SCENE
    SOURCES "${T}/forest_astra_room_contract.cpp"
            "${SRC}/app/AppOptions.cpp"
            "${SRC}/assets/ScenePreparation.cpp"
            "${SRC}/render/DojoForestRoom.cpp"
            "${SRC}/render/DojoForestAstraRoom.cpp"
            "${SRC}/render/forest/ForestBotanyGeometry.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/TextureDecode.cpp")
if(TARGET forest_astra_room_contract)
    target_include_directories(forest_astra_room_contract PRIVATE "${MDOJO_BUILD_DIR}/_deps/stb-src")
    target_link_libraries(forest_astra_room_contract PRIVATE "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
    add_test(NAME forest_astra_blossom_resource_demand_contract
        COMMAND forest_astra_room_contract --blossom-resource-demand)
    set_tests_properties(forest_astra_blossom_resource_demand_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME forest_astra_blossom_extraction_contract
        COMMAND forest_astra_room_contract --blossom-extraction)
    set_tests_properties(forest_astra_blossom_extraction_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
endif()

mdojo_add_contract_test(procedural_room_publication_contract
    SOURCES "${T}/procedural_room_publication_contract.cpp")

mdojo_add_contract_test(optional_scene_publication_contract
    SOURCES "${T}/optional_scene_publication_contract.cpp")

mdojo_add_contract_test(procedural_light_policy_contract
    SOURCES "${T}/procedural_light_policy_contract.cpp")

mdojo_add_contract_test(light_radiance_finite_contract
    SOURCES "${T}/light_radiance_finite_contract.cpp"
            "${MDOJO_ROOT}/mGFX/src/pbr/Light.cpp")

mdojo_add_contract_test(light_registry_update_contract
    SOURCES "${T}/light_registry_update_contract.cpp")
target_include_directories(light_registry_update_contract PRIVATE "${MDOJO_ROOT}/mGFX/src")
mdojo_add_contract_test(light_timeline_failure_contract
    SOURCES "${T}/light_timeline_failure_contract.cpp")

mdojo_add_contract_test(procedural_dojo_room_contract
    LINK_MODE SCENE
    SOURCES "${T}/procedural_dojo_room_contract.cpp"
            "${SRC}/app/AppOptions.cpp"
            "${SRC}/assets/AssetContentDigest.cpp"
            "${SRC}/assets/ScenePreparation.cpp"
            "${SRC}/assets/style/DojoRoomStyle.cpp"
            "${SRC}/assets/style/RoomSurfaceProbe.cpp"
            "${SRC}/assets/style/SceneStyle.cpp"
            "${SRC}/assets/style/SceneStyleAssets.cpp"
            "${SRC}/assets/style/SourceAnchor.cpp"
            "${SRC}/assets/style/SurfaceCatalog.cpp"
            "${SRC}/assets/style/SurfaceMapping.cpp"
            "${SRC}/assets/style/SurfacePartition.cpp"
            "${SRC}/render/procedural/ProceduralDojoRoom.cpp"
            "${SRC}/render/procedural/ProceduralDojoTextures.cpp"
            "${SRC}/render/procedural/ProceduralRoomDecorator.cpp"
            "${MDOJO_ROOT}/mGFX/src/pbr/Light.cpp"
            "${MDOJO_ROOT}/mGFX/src/scene/TextureDecode.cpp")
if(TARGET procedural_dojo_room_contract)
    add_test(NAME procedural_room02s_recipe_contract COMMAND procedural_dojo_room_contract --room02s1)
    add_test(NAME procedural_room02s2_recipe_contract COMMAND procedural_dojo_room_contract --room02s2)
    set_tests_properties(procedural_room02s_recipe_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    target_include_directories(procedural_dojo_room_contract PRIVATE "${MDOJO_BUILD_DIR}/_deps/stb-src")
    target_link_libraries(procedural_dojo_room_contract PRIVATE "${MDOJO_BUILD_DIR}/mGFX/libmgfx_mikktspace.a")
    add_test(NAME procedural_decoration_family_density_contract
        COMMAND procedural_dojo_room_contract --decoration-family-density)
    set_tests_properties(procedural_decoration_family_density_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_independent_geode_contract
        COMMAND procedural_dojo_room_contract --independent-geodes)
    set_tests_properties(procedural_independent_geode_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_decoration_mesh_demand_contract
        COMMAND procedural_dojo_room_contract --decoration-mesh-demand)
    set_tests_properties(procedural_decoration_mesh_demand_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_decoration_placement_seed_contract
        COMMAND procedural_dojo_room_contract --decoration-placement-seed)
    set_tests_properties(procedural_decoration_placement_seed_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_decoration_append_transaction_contract
        COMMAND procedural_dojo_room_contract --decoration-append-transaction)
    set_tests_properties(procedural_decoration_append_transaction_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_textured_decoration_append_transaction_contract
        COMMAND procedural_dojo_room_contract --textured-decoration-append-transaction)
    set_tests_properties(procedural_textured_decoration_append_transaction_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_decoration_placement_transaction_contract
        COMMAND procedural_dojo_room_contract --decoration-placement-transaction)
    set_tests_properties(procedural_decoration_placement_transaction_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_mount_placement_contract
        COMMAND procedural_dojo_room_contract --mount-placement)
    set_tests_properties(procedural_mount_placement_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_decoration_pass_budget_contract
        COMMAND procedural_dojo_room_contract --decoration-pass-budget)
    set_tests_properties(procedural_decoration_pass_budget_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_decoration_light_budget_contract
        COMMAND procedural_dojo_room_contract --decoration-light-budget)
    set_tests_properties(procedural_decoration_light_budget_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_lantern_light_placement_contract
        COMMAND procedural_dojo_room_contract --lantern-light-placement)
    set_tests_properties(procedural_lantern_light_placement_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_nurse_boulder_crown_placement_contract
        COMMAND procedural_dojo_room_contract --nurse-boulder-crown-placement)
    set_tests_properties(procedural_nurse_boulder_crown_placement_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_botanical_material_demand_contract
        COMMAND procedural_dojo_room_contract --botanical-material-demand)
    set_tests_properties(procedural_botanical_material_demand_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_dependent_attachment_placement_contract
        COMMAND procedural_dojo_room_contract --dependent-attachment-placement)
    set_tests_properties(procedural_dependent_attachment_placement_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_alcove_light_emission_contract
        COMMAND procedural_dojo_room_contract --alcove-light-emission)
    set_tests_properties(procedural_alcove_light_emission_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_ordinary_light_emission_contract
        COMMAND procedural_dojo_room_contract --ordinary-light-emission)
    set_tests_properties(procedural_ordinary_light_emission_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_texture_demand_contract
        COMMAND procedural_dojo_room_contract --texture-demand)
    set_tests_properties(procedural_texture_demand_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_sanctuary_lag_contract
        COMMAND procedural_dojo_room_contract --sanctuary-lag)
    set_tests_properties(procedural_sanctuary_lag_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_breathing_hold_contract
        COMMAND procedural_dojo_room_contract --breathing-hold)
    set_tests_properties(procedural_breathing_hold_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
    add_test(NAME procedural_light_packing_contract
        COMMAND procedural_dojo_room_contract --light-packing)
    set_tests_properties(procedural_light_packing_contract PROPERTIES WORKING_DIRECTORY "${MDOJO_ROOT}")
endif()
