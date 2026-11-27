cmake_minimum_required(VERSION 3.24)
# Declared engine baseline: mGFX-v0.2.0-alpha01. Read the shared public version.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/include/mgfx/Version.h"
    _mgfx_version_line REGEX "^inline constexpr char string\\[\\] = ")
if(NOT _mgfx_version_line MATCHES "\"([0-9]+\\.[0-9]+\\.[0-9]+)(-[^\"]+)?\"")
    message(FATAL_ERROR "Cannot read mGFX version from include/mgfx/Version.h")
endif()
set(MGFX_VERSION_STRING "${CMAKE_MATCH_1}${CMAKE_MATCH_2}")
set(MGFX_VERSION_BASE "${CMAKE_MATCH_1}")
set(MGFX_VERSION_LABEL "mGFX-v${MGFX_VERSION_STRING}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/include/mgfx/Version.h")
project(mGFX
    VERSION ${MGFX_VERSION_BASE}
    DESCRIPTION "Compact, modern, educational PBR rendering library"
    LANGUAGES C CXX
)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# ─────────────────────────────────────────────────────────────────────────────
# Standards
#
# C++23 chosen for: deducing this, std::expected, std::print, ranges/views,
# constexpr <cmath>. We use them for ergonomic error handling in backend
# code and for terse pipeline expressions in the render-graph layer.
# ─────────────────────────────────────────────────────────────────────────────
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ─────────────────────────────────────────────────────────────────────────────
# Options
#
# Standalone-only-first: phase 0 ships math + pbr (no Vulkan). Phase 2 ships
# a standalone GLFW window + Vulkan 1.3. XR is deliberately out of scope for
# the first runnable; the backend interface keeps it possible without making
# it a dependency of the math/pbr layers.
# ─────────────────────────────────────────────────────────────────────────────
option(MGFX_BUILD_TESTS    "Build mGFX invariant tests"         ON)
option(MGFX_BUILD_DEMO     "Build mGFX standalone demo"         ON)
option(MGFX_BUILD_ENGINE_MINIMAL "Build the minimal engine desktop sample" OFF)
option(MGFX_BUILD_QUEST3_ROOM "Build the desktop TV-card room preparation sample" OFF)
option(MGFX_ENABLE_DUOTONE_POST "Build and admit optional smoothstep/linear duotone post recipes" OFF)
option(MGFX_BUILD_POST_DUOTONE_DEMO "Build the bounded duotone implementation comparison sample" OFF)
option(MGFX_ENABLE_BLEACH_BYPASS_POST "Build and admit optional overlay/luma-chroma bleach-bypass post recipes" OFF)
option(MGFX_BUILD_POST_BLEACH_DEMO "Build the bounded bleach-bypass implementation comparison sample" OFF)
option(MGFX_ENABLE_COLOR_VISION_POST "Build optional heuristic color-vision previews" OFF)
option(MGFX_BUILD_POST_COLORVISION_DEMO "Build the bounded color-vision preview sample" OFF)
option(MGFX_ENABLE_COLOR_INVERT_POST "Build optional photographic negative post recipes" OFF)
option(MGFX_BUILD_POST_NEGATIVE_DEMO "Build the bounded photographic negative sample" OFF)
option(MGFX_ENABLE_DEPTH_TAA "Build and admit rigid/wind depth-qualified TAA recipes" OFF)
option(MGFX_BUILD_TEMPORAL_DEPTH_DEMO "Build the rigid/wind temporal depth comparison sample" OFF)
option(MGFX_BUILD_SHADER_PROFILE_TOOL "Build device-free declarations for named shader consumer profiles" OFF)
option(MGFX_ENABLE_SHADER_BUILD_RECEIPTS "Record compiler, invocation and input hashes per shader output" OFF)
option(MGFX_BUILD_TERRAIN_LAYERS_DEMO "Build the optional cold-authored layered terrain consumer" OFF)
option(MGFX_BUILD_BACKEND  "Build the Vulkan 1.3 backend layer" ON)
option(MGFX_BUILD_ANDROID_POST_SHADERS "Build Android post and bloom shader artifacts" ON)
set(MGFX_SHADER_BUNDLE_MANIFEST "" CACHE FILEPATH
    "Optional exact shader artifact list for the separate mgfx_shader_bundle target (not a complete renderer package)")
set(MGFX_SHADER_PROFILE_STAGE_DIRECTORY "" CACHE PATH
    "Optional dedicated build-directory child for mgfx_shader_profile_stage; requires bundle manifest and companion source/probe receipts")
if(MGFX_BUILD_TERRAIN_LAYERS_DEMO AND (NOT MGFX_BUILD_DEMO OR NOT MGFX_BUILD_BACKEND))
    message(FATAL_ERROR "MGFX_BUILD_TERRAIN_LAYERS_DEMO requires MGFX_BUILD_DEMO and MGFX_BUILD_BACKEND")
endif()
option(MGFX_ENABLE_IMPLICIT_GBUFFER "Build optional depth-replacing implicit G-buffer mesh recipes" OFF)
if(MGFX_BUILD_TEMPORAL_DEPTH_DEMO AND
   (NOT MGFX_BUILD_BACKEND OR NOT MGFX_ENABLE_DEPTH_TAA OR MGFX_ENABLE_IMPLICIT_GBUFFER))
    message(FATAL_ERROR "MGFX_BUILD_TEMPORAL_DEPTH_DEMO requires backend, depth TAA, and implicit G-buffer OFF")
endif()
option(MGFX_ENABLE_HZB_GATHER "Use experimental 2x2 texture gathers for HZB reduction (measure on target hardware)" OFF)
# Only the cold HZB pipeline recipe consumes this choice. It creates no second
# scheduler or per-frame branch and leaves the scalar production default intact.
set_property(SOURCE src/HZBPass.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    "MGFX_ENABLE_HZB_GATHER=$<BOOL:${MGFX_ENABLE_HZB_GATHER}>")
option(MGFX_BUILD_SCENE "Build the CPU scene and asset pipeline" ON)
option(MGFX_BUILD_EPI_INTEGRATION "Build the optional parent epiC integration" OFF)
option(MGFX_ENABLE_EPI_NATIVE_FEEDBACK "Build the current epiC native Vulkan feedback producer and its shaders" OFF)
option(MGFX_ENABLE_EPI_FEEDBACK_PRODUCER "Build the strict epiC OpenCL producer independently of the renderer and flagship" OFF)
option(MGFX_ENABLE_EPI_PRESET_PLAYER "Build the epiC OpenCL preset player independently of the renderer and flagship" OFF)
option(MGFX_ENABLE_EPI_FEEDBACK_PRESENTATION "Build the epiC Vulkan feedback presentation bridge" OFF)
option(MGFX_BUILD_EPI_FEEDBACK_DEMO "Build the standalone staged epiC feedback demo" OFF)
option(MGFX_BUILD_SCULPTURE_CONTRACTS "Build device-free sculpture packing, recursive geometry and resource contracts" OFF)
option(MGFX_BUILD_SCULPTURE_DOMAIN "Build sculpture schema, authoring, control and preset inspection using checkout-local epiC" OFF)
option(MGFX_EPI_ENABLE_AUDIO_IO "Enable optional epiC audio hardware I/O (offline DSP remains available)" OFF)
option(MGFX_EPI_ENABLE_MIDI "Enable optional epiC MIDI device input (semantic mapping remains available)" OFF)
option(MGFX_ENABLE_PROC2A "Build independent Procedural 2A CPU generation" OFF)
option(MGFX_ENABLE_PROC2B "Enable Procedural 2B modular synthesis framework" ON)
option(MGFX_ENABLE_NATURE_RECIPE "Build CPU procedural nature material recipes" OFF)
option(MGFX_ENABLE_NATURE_MATERIAL "Build Vulkan nature material baker (also enables recipes)" OFF)
option(MGFX_BUILD_WATER_METHODS "Build the optional six-method OpenCL water host against production mGFX" OFF)
option(MGFX_BUILD_WATER_GALLERY "Build the optional three-exhibit OpenCL water gallery against production mGFX" OFF)
option(MGFX_BUILD_VOLCANIC_WORLD "Build the optional OpenCL volcanic world demo against production mGFX" OFF)
option(MGFX_BUILD_FOREST_OPUS "Build the optional Forest Opus demo against production mGFX" OFF)
option(MGFX_BUILD_ISLAND01 "Build the optional OpenCL Island01 world against production mGFX" OFF)
option(MGFX_BUILD_SPRINKLER_RAINBOW "Build the standalone OpenCL sprinkler rainbow experiment on production mGFX" OFF)
option(MGFX_BUILD_NATURE_EXAMPLES "Build nature CPU geometry/OBJ export and, with the backend, native/wind examples" OFF)
option(MGFX_BUILD_NATURE_RAY_LAB "Build the independent static nature ray-query laboratory" OFF)
option(MGFX_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

# OpenUSD is auto-detected. Set MGFX_USE_USD=OFF to force-disable even when
# a usable install is present (useful for CI jobs that don't need USD support
# or for trimming compile time when only GLB assets matter).
option(MGFX_USE_USD        "Enable USD/USDZ asset loader if OpenUSD is found" ON)
option(MGFX_ENABLE_XR      "Enable OpenXR integration (Phase 4)" ON)

# CTest must be enabled before procedural subdirectories declare contracts.
if(MGFX_BUILD_TESTS OR (MGFX_ENABLE_PROC2A AND MGFX_PROC2A_TESTS))
    enable_testing()
endif()

# Dependencies between targets are explicit; do not silently override a request.
if(MGFX_BUILD_BACKEND AND ANDROID AND NOT MGFX_BUILD_ANDROID_POST_SHADERS)
    message(FATAL_ERROR "Android backend requires MGFX_BUILD_ANDROID_POST_SHADERS=ON for its post and bloom shaders")
endif()
if(MGFX_SHADER_BUNDLE_MANIFEST AND NOT MGFX_BUILD_BACKEND)
    message(FATAL_ERROR "MGFX_SHADER_BUNDLE_MANIFEST requires MGFX_BUILD_BACKEND=ON")
endif()
if(MGFX_SHADER_PROFILE_STAGE_DIRECTORY AND NOT MGFX_SHADER_BUNDLE_MANIFEST)
    message(FATAL_ERROR "MGFX_SHADER_PROFILE_STAGE_DIRECTORY requires MGFX_SHADER_BUNDLE_MANIFEST")
endif()
if(MGFX_BUILD_DEMO AND NOT MGFX_BUILD_BACKEND)
    message(FATAL_ERROR "MGFX_BUILD_DEMO requires MGFX_BUILD_BACKEND=ON")
endif()
if(MGFX_BUILD_ENGINE_MINIMAL AND NOT MGFX_BUILD_BACKEND)
    message(FATAL_ERROR "MGFX_BUILD_ENGINE_MINIMAL requires MGFX_BUILD_BACKEND=ON")
endif()
if(MGFX_BUILD_QUEST3_ROOM AND (NOT MGFX_BUILD_BACKEND OR ANDROID OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    message(FATAL_ERROR "MGFX_BUILD_QUEST3_ROOM requires the Linux desktop Vulkan backend; an Android app host is separate")
endif()
if(MGFX_BUILD_POST_DUOTONE_DEMO AND
   (NOT MGFX_BUILD_BACKEND OR NOT MGFX_ENABLE_DUOTONE_POST))
    message(FATAL_ERROR "MGFX_BUILD_POST_DUOTONE_DEMO requires MGFX_BUILD_BACKEND and MGFX_ENABLE_DUOTONE_POST")
endif()
if(MGFX_BUILD_POST_BLEACH_DEMO AND
   (NOT MGFX_BUILD_BACKEND OR NOT MGFX_ENABLE_BLEACH_BYPASS_POST))
    message(FATAL_ERROR "MGFX_BUILD_POST_BLEACH_DEMO requires MGFX_BUILD_BACKEND and MGFX_ENABLE_BLEACH_BYPASS_POST")
endif()
if(MGFX_BUILD_POST_COLORVISION_DEMO AND
   (NOT MGFX_BUILD_BACKEND OR NOT MGFX_ENABLE_COLOR_VISION_POST))
    message(FATAL_ERROR "MGFX_BUILD_POST_COLORVISION_DEMO requires MGFX_BUILD_BACKEND and MGFX_ENABLE_COLOR_VISION_POST")
endif()
if(MGFX_BUILD_POST_NEGATIVE_DEMO AND
   (NOT MGFX_BUILD_BACKEND OR NOT MGFX_ENABLE_COLOR_INVERT_POST))
    message(FATAL_ERROR "MGFX_BUILD_POST_NEGATIVE_DEMO requires MGFX_BUILD_BACKEND and MGFX_ENABLE_COLOR_INVERT_POST")
endif()
if(MGFX_BUILD_BACKEND AND NOT MGFX_BUILD_SCENE)
    message(FATAL_ERROR "MGFX_BUILD_BACKEND requires MGFX_BUILD_SCENE=ON")
endif()
if(MGFX_ENABLE_PROC2B AND NOT MGFX_BUILD_SCENE)
    message(FATAL_ERROR "Procedural 2B currently requires MGFX_BUILD_SCENE=ON")
endif()
if(MGFX_BUILD_EPI_INTEGRATION AND NOT MGFX_BUILD_BACKEND)
    message(FATAL_ERROR "MGFX_BUILD_EPI_INTEGRATION currently requires MGFX_BUILD_BACKEND=ON; renderer-free authoring is not implemented")
endif()
if(MGFX_ENABLE_EPI_NATIVE_FEEDBACK AND NOT MGFX_BUILD_BACKEND)
    message(FATAL_ERROR "MGFX_ENABLE_EPI_NATIVE_FEEDBACK requires MGFX_BUILD_BACKEND=ON")
endif()
if(MGFX_ENABLE_EPI_FEEDBACK_PRESENTATION AND NOT MGFX_BUILD_BACKEND)
    message(FATAL_ERROR "MGFX_ENABLE_EPI_FEEDBACK_PRESENTATION requires MGFX_BUILD_BACKEND=ON")
endif()
if(MGFX_BUILD_EPI_FEEDBACK_DEMO AND NOT MGFX_BUILD_BACKEND)
    message(FATAL_ERROR "MGFX_BUILD_EPI_FEEDBACK_DEMO requires MGFX_BUILD_BACKEND=ON")
endif()
if(MGFX_BUILD_EPI_FEEDBACK_DEMO AND ANDROID)
    message(FATAL_ERROR "MGFX_BUILD_EPI_FEEDBACK_DEMO is desktop-only")
endif()
if(MGFX_ENABLE_NATURE_MATERIAL AND NOT MGFX_BUILD_BACKEND)
    message(FATAL_ERROR "MGFX_ENABLE_NATURE_MATERIAL requires MGFX_BUILD_BACKEND=ON")
endif()
if(MGFX_BUILD_NATURE_RAY_LAB AND NOT MGFX_BUILD_BACKEND)
    message(FATAL_ERROR "MGFX_BUILD_NATURE_RAY_LAB requires MGFX_BUILD_BACKEND=ON")
endif()
# Native examples reuse the production recipe/baker owners. Do not duplicate
# those libraries or change the user's cached material-module preference.
set(_mgfx_nature_material ${MGFX_ENABLE_NATURE_MATERIAL})
if((MGFX_BUILD_NATURE_EXAMPLES AND MGFX_BUILD_BACKEND) OR MGFX_BUILD_ISLAND01)
    set(_mgfx_nature_material ON)
endif()
if(MGFX_BUILD_WATER_METHODS AND NOT MGFX_BUILD_BACKEND)
    message(FATAL_ERROR "MGFX_BUILD_WATER_METHODS requires MGFX_BUILD_BACKEND=ON")
endif()
if(MGFX_BUILD_WATER_GALLERY AND NOT MGFX_BUILD_BACKEND)
    message(FATAL_ERROR "MGFX_BUILD_WATER_GALLERY requires MGFX_BUILD_BACKEND=ON")
endif()
if((MGFX_BUILD_VOLCANIC_WORLD OR MGFX_BUILD_FOREST_OPUS OR MGFX_BUILD_ISLAND01 OR MGFX_BUILD_SPRINKLER_RAINBOW) AND NOT MGFX_BUILD_BACKEND)
    message(FATAL_ERROR "Optional world demos require MGFX_BUILD_BACKEND=ON")
endif()
if(MGFX_BUILD_SCULPTURE_DOMAIN)
    include(cmake/MgfxEpiPrerequisites.cmake)
    mgfx_require_epi_domain("${CMAKE_CURRENT_SOURCE_DIR}/..")
endif()
if(MGFX_BUILD_EPI_INTEGRATION)
    include(cmake/MgfxEpiPrerequisites.cmake)
    mgfx_require_epi_parent("${CMAKE_CURRENT_SOURCE_DIR}/..")
endif()

include(cmake/MgfxDependencies.cmake)
mgfx_resolve_glm()
if(MGFX_BUILD_SCENE)
    mgfx_resolve_stb()
    mgfx_resolve_tinygltf()
    mgfx_resolve_mikktspace()
endif()

# ─────────────────────────────────────────────────────────────────────────────
# Layer 0 + 1 — math + pbr (mostly header-only; no Vulkan dependency)
# ─────────────────────────────────────────────────────────────────────────────
add_library(mgfx_core STATIC
    src/pbr/MaterialPack.cpp
    src/pbr/BRDF.cpp
    src/pbr/Tonemap.cpp
    src/pbr/Light.cpp
    src/pbr/RenderSchemaValidator.cpp
    src/pbr/Weather.cpp
    # Phase 3.8 — temporally-amortized environment IBL bake scheduler.
    # Pure pbr-layer planning component (no Vulkan); decomposes the
    # cube bake into tile-sized work units for cross-frame distribution.
    src/pbr/EnvironmentCubePayload.cpp
    src/pbr/IBLBakeScheduler.cpp
    # Phase 3.8 — per-frame cadence shaper over IBLBakeScheduler. Owns
    # the Cold/Warm/Idle phase machine + cold-start escalation safety
    # net so the renderer never sits without IBL on boot. Pure pbr —
    # no Vulkan; the future Engine_IBL.cpp per-frame ticker calls into
    # this driver instead of constructing a one-shot scheduler.
    src/pbr/IBLBakeDriver.cpp
    # Phase 3.8 — deterministic time-of-day → Atmosphere driver. Pure
    # pbr-layer keyframe interpolator; produces the upstream signal that
    # exercises IBLBakeScheduler's soft/hard drift policy under realistic
    # animated-sky motion.
    src/pbr/TimeOfDay.cpp
    # Flexible N-keyframe SkySchedule (post-3.8). Strict superset of
    # TimeOfDayConfig's expressive range; produces an Atmosphere snapshot
    # the same way TimeOfDay does, so it slots into the same downstream
    # IBLBakeScheduler / Engine::setAtmosphere wiring without ceremony.
    src/pbr/SkySchedule.cpp
    # Transient atmospheric events (lightning, eclipse, meteor shower,
    # sandstorm). Bounded fade-in / peak-hold / fade-out envelope over an
    # Atmosphere snapshot, layered orthogonally on top of any SkySchedule
    # via blendAtmosphere. P1-sentinel outside-window pass-through.
    src/pbr/SkyEvent.cpp
    # Stateful sky authority (P3: Authority → Snapshot → GPU). Owns the
    # clock, the base SkySchedule, and the transient SkyEvent queue.
    # tick(dt) → current() → engine.setAtmosphere() is the integration loop.
    src/pbr/SkyDriver.cpp
    # N-keyframe camera path schedule — the camera-domain analogue of
    # SkySchedule. Sequences CameraPose snapshots via blendCameras()
    # (lerp on positions, slerpUnit on up vectors). TimelineDriver<T>
    # compatible via cycleSpan(). Built-in presets: orbitDolly +
    # establisherPushIn. Pure pbr/ layer (P2) — no Vulkan, no engine.
    src/pbr/CameraSchedule.cpp
    # N-keyframe color-grade timeline — the look-domain analogue of
    # SkySchedule/CameraSchedule. Sequences ColorGrade snapshots (ASC-CDL +
    # exposure + tonemap) via blendColorGrades(); sampling delegates to the
    # shared detail::sampleKeyframes (KeyframeSampler.h). TimelineDriver<T>
    # compatible; fields map 1:1 onto PostProcessConfig::colorGrading*. It is
    # the fourth CinematicShot axis (the look). Pure pbr/ layer (P2).
    src/pbr/ColorGradeSchedule.cpp
    src/RenderQuality.cpp
    src/core/TaskGraph.cpp
)
add_library(mGFX::core ALIAS mgfx_core)
set_target_properties(mgfx_core PROPERTIES EXPORT_NAME core)

target_include_directories(mgfx_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
# Keep the install-time target name literal: FETCH may define glm::glm as an
# alias of a producer-local target, which must not enter our export set.
target_link_libraries(mgfx_core PUBLIC
    $<BUILD_INTERFACE:mGFX::dep_glm>
    $<INSTALL_INTERFACE:$<1:glm::glm>>)

# GLM behaviour:
#   GLM_FORCE_DEPTH_ZERO_TO_ONE   — Vulkan clip-space [0,1] (not GL's [-1,1])
#   GLM_FORCE_RADIANS             — radians everywhere; no degree confusion
#   GLM_ENABLE_EXPERIMENTAL       — quaternion ⇄ matrix conversions live there
target_compile_definitions(mgfx_core PUBLIC
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    GLM_FORCE_RADIANS
    GLM_ENABLE_EXPERIMENTAL
    MGFX_ENABLE_DUOTONE_POST=$<BOOL:${MGFX_ENABLE_DUOTONE_POST}>
    MGFX_ENABLE_BLEACH_BYPASS_POST=$<BOOL:${MGFX_ENABLE_BLEACH_BYPASS_POST}>
    MGFX_ENABLE_COLOR_VISION_POST=$<BOOL:${MGFX_ENABLE_COLOR_VISION_POST}>
    MGFX_ENABLE_COLOR_INVERT_POST=$<BOOL:${MGFX_ENABLE_COLOR_INVERT_POST}>
    MGFX_ENABLE_DEPTH_TAA=$<BOOL:${MGFX_ENABLE_DEPTH_TAA}>
)

target_compile_features(mgfx_core PUBLIC cxx_std_23)

if(MGFX_BUILD_SHADER_PROFILE_TOOL)
    add_executable(mgfx_shader_profile tools/shader_profile/main.cpp)
    target_link_libraries(mgfx_shader_profile PRIVATE mGFX::core)
    target_compile_definitions(mgfx_shader_profile PRIVATE
        MGFX_PROFILE_IMPLICIT_GBUFFER=$<BOOL:${MGFX_ENABLE_IMPLICIT_GBUFFER}>)
endif()

if(MGFX_ENABLE_NATURE_RECIPE OR _mgfx_nature_material)
    # Recipe/value code has no forest, scene, or Vulkan dependency.
    add_library(mgfx_nature_recipe STATIC src/nature/ProceduralMaterial.cpp)
    add_library(mGFX::nature_recipe ALIAS mgfx_nature_recipe)
    target_include_directories(mgfx_nature_recipe PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
    target_compile_features(mgfx_nature_recipe PUBLIC cxx_std_23)
endif()

if(MSVC)
    target_compile_options(mgfx_core PRIVATE /W4 /permissive-)
    if(MGFX_WARNINGS_AS_ERRORS)
        target_compile_options(mgfx_core PRIVATE /WX)
    endif()
else()
    target_compile_options(mgfx_core PRIVATE
        -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
        -Wnon-virtual-dtor -Woverloaded-virtual -Wno-unused-parameter
    )
    if(MGFX_WARNINGS_AS_ERRORS)
        target_compile_options(mgfx_core PRIVATE -Werror)
    endif()
endif()

# ─────────────────────────────────────────────────────────────────────────────
# Layer 2 — Asset / scene pipeline (mgfx::scene::*)
#
# Pure CPU-side: loaders produce a `Scene` (vector<MeshData> + materials +
# textures + lights + atmosphere). NO Vulkan. Sits between the math/pbr
# core and the Vulkan backend so loaders can be unit-tested without a
# physical device.
#
# Phase 1: foundation (Scene + ILoader + UniversalAssetLoader + the four
# support modules). Phase 2 adds GLTFLoader (vendored tinygltf).
# Phase 3 adds USDLoader (find_package(pxr) at /opt/openusd, default-ON).
# ─────────────────────────────────────────────────────────────────────────────
# ─── OpenUSD optional detection (Phase 4 — USD/USDZ asset loader) ───────────
# OpenUSD ships a CMake config at /opt/openusd/lib/cmake/pxr (the standard
# install prefix the project's docu/assetsInfo-USD-GLB-GLTF.txt documents).
# We probe with `find_package(pxr CONFIG QUIET)` so an absent install
# degrades gracefully — `MGFX_HAS_USD` then stays undefined and the
# USD loader compiles to a stub.
set(MGFX_HAS_USD OFF)
if(MGFX_BUILD_SCENE AND MGFX_USE_USD)
    # Pixar's CMake config installs at the prefix root; let the user point
    # CMAKE_PREFIX_PATH or pxr_DIR at it. Default to /opt/openusd if
    # neither is set, matching the project's install convention.
    if(NOT pxr_DIR AND NOT DEFINED ENV{pxr_DIR})
        set(pxr_DIR "/opt/openusd" CACHE PATH "OpenUSD install prefix")
    endif()
    find_package(pxr CONFIG QUIET)
    if(pxr_FOUND)
        set(MGFX_HAS_USD ON)
        message(STATUS "mGFX: OpenUSD found at ${pxr_DIR} — USD/USDZ loader enabled")
    else()
        message(STATUS "mGFX: OpenUSD not found — USD/USDZ loader disabled "
                       "(set pxr_DIR to enable, e.g. -Dpxr_DIR=/opt/openusd)")
    endif()
endif()

if(MGFX_BUILD_SCENE)
set(MGFX_SCENE_SOURCES
    src/scene/UniversalAssetLoader.cpp
    src/scene/AssetCapabilityGate.cpp
    src/scene/AssetValidation.cpp
    src/scene/GeometryProcessing.cpp
    src/scene/SceneGeometryBounds.cpp
    src/scene/StaticMeshPartition.cpp
    src/scene/TangentSpace.cpp
    # Cold QEM edge-collapse for generated mesh LOD chains (index-only output).
    src/scene/MeshSimplify.cpp
    src/scene/BoundaryDropLogger.cpp
    # Texture preparation stays CPU-side. TextureDecode owns encoded-image
    # decoding; TexturePayload turns that result (or host-cooked native bytes)
    # into one immutable, validated complete mip chain before mgfx_vk sees it.
    # stb_image's IMPLEMENTATION symbols still live via tinygltf in GLTFLoader.
    src/scene/TextureDecode.cpp
    src/scene/TextureMipChain.cpp
    src/scene/TexturePayload.cpp
    src/scene/BlockTextureEncoder.cpp
    # Phase 4.opt — asset-inspection helpers (auto-orient + AABB fit
    # ported from the legacy AssetGridShowcaseSystem). Pure CPU code,
    # depends only on Scene + GLM math.
    src/scene/asset_inspect/AutoFit.cpp
    # Phase 2: glTF + GLB. TINYGLTF_IMPLEMENTATION is defined inside this TU
    # exactly once (single-TU rule — see file header).
    src/scene/gltf/GLTFLoader.cpp
    
    # Phase 7: Host-side skeletal animation component
    src/scene/Animator.cpp
    # Parallel Procedural Spaceship Temple Meditation Zen Dojo & Algebraic Extension Ring
    src/procedural/SpaceshipDojoRoom.cpp
)
if(MGFX_HAS_USD)
    list(APPEND MGFX_SCENE_SOURCES
        src/scene/usd/USDLoader.cpp
        src/scene/usd/USDMeshUploader.cpp
        src/scene/usd/USDMaterialExtractor.cpp
        src/scene/usd/USDLightExtractor.cpp
    )
endif()

add_library(mgfx_scene STATIC ${MGFX_SCENE_SOURCES})
add_library(mGFX::scene ALIAS mgfx_scene)

target_include_directories(mgfx_scene PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(mgfx_scene PUBLIC mGFX::core
    PRIVATE mGFX::dep_mikktspace mGFX::dep_tinygltf mGFX::dep_stb)
target_compile_features(mgfx_scene PUBLIC cxx_std_23)

if(MGFX_HAS_USD)
    target_compile_definitions(mgfx_scene PUBLIC MGFX_HAS_USD=1)
    # The Pixar CMake config exports per-library targets (usd, sdf, tf,
    # usdGeom, usdShade, usdLux, ar). Link the minimum surface our
    # one-shot loader actually uses.
    target_link_libraries(mgfx_scene PUBLIC
        usd sdf tf usdGeom usdShade usdLux ar
    )
endif()

if(MSVC)
    target_compile_options(mgfx_scene PRIVATE /W4 /permissive-)
    if(MGFX_WARNINGS_AS_ERRORS)
        target_compile_options(mgfx_scene PRIVATE /WX)
    endif()
else()
    target_compile_options(mgfx_scene PRIVATE
        -Wall -Wextra -Wpedantic -Wshadow
        -Wnon-virtual-dtor -Woverloaded-virtual -Wno-unused-parameter
    )
    if(MGFX_WARNINGS_AS_ERRORS)
        target_compile_options(mgfx_scene PRIVATE -Werror)
    endif()
endif()

endif() # MGFX_BUILD_SCENE

if(MGFX_ENABLE_PROC2A)
    add_subdirectory(procedural2A)
endif()

if(MGFX_ENABLE_PROC2B)
    add_subdirectory(procedural2B)
endif()

# Optional one-way bridge: 2A room payloads reuse bounded 2B pattern mathematics.
# Existing 2A targets retain no dependency on 2B surfaces/worlds or their renderer.
option(MGFX_PROC2A_CONTEMPLATIVE "Build the optional Room04a1 pattern adapter" ON)
if(MGFX_PROC2A_CONTEMPLATIVE AND TARGET mgfx_proc2a_scene AND TARGET mgfx_proc2B_patterns)
    add_library(mgfx_proc2a_contemplative STATIC procedural2A/src/ContemplativeRoom.cpp)
    add_library(mGFX::proc2a_contemplative ALIAS mgfx_proc2a_contemplative)
    target_link_libraries(mgfx_proc2a_contemplative PUBLIC mGFX::proc2a_scene mGFX::proc2B_patterns)
endif()

# ─────────────────────────────────────────────────────────────────────────────
# Layer 3 — Vulkan 1.3 backend (mgfx::vk::*)
#
# Headers:    include/mgfx/vk/{Context,Window,Swapchain,Buffer,Image,Pipeline,
#                              DescriptorBuilder,FrameLoop,Mesh}.h
# Sources:    src/vk/*.cpp
#
# We require Vulkan 1.3 at find time. The 1.3 features we lean on:
#   - dynamic rendering (no render passes / framebuffers)
#   - synchronization2 (vkCmdPipelineBarrier2 with VkDependencyInfo)
#   - timeline semaphores
#   - descriptor indexing (set 1 textures)
#   - bufferDeviceAddress (VMA suballocation)
# ─────────────────────────────────────────────────────────────────────────────
if(MGFX_BUILD_BACKEND)
    find_package(Vulkan 1.3 REQUIRED)
    # GLFW is the desktop window host only. On Android the platform window is
    # AndroidWindow.cpp + the NDK's native_app_glue (wired below), so GLFW is
    # neither found nor linked there.
    if(NOT ANDROID)
        find_package(glfw3 3.3 REQUIRED)
    endif()

    mgfx_resolve_stb()
    mgfx_resolve_spirv_reflect()

    add_library(mgfx_vk STATIC
        src/vk/Common.cpp
        src/vk/ShaderReflect.cpp
        src/vk/Window.cpp
        src/vk/AndroidWindow.cpp
        src/vk/AndroidVulkan13Shims.cpp
        src/vk/Context.cpp
        src/vk/XRContext.cpp
        src/vk/Swapchain.cpp
    src/vk/Semaphore.cpp
        src/vk/XRSwapchain.cpp
        src/vk/FrameLoop.cpp
        src/vk/PresentationRecovery.cpp
        src/PresentationDeviceHost.cpp
        src/vk/Buffer.cpp
        src/vk/Mesh.cpp
        src/vk/Pipeline.cpp
        src/vk/Descriptor.cpp
        src/vk/Image.cpp
        src/vk/Font.cpp
        src/vk/RenderGraph.cpp
        # Engine façade is split per render-pass owner so each TU stays
        # below the ~2k-LOC navigation ceiling. All five .cpp share the
        # same Engine class declared in include/mgfx/Engine.h; helpers
        # they have in common live in src/EnginePrivate.h.
        src/Engine.cpp
        # Renderer-facing schedule adapter; CPU scene loading must not depend on Engine.
        src/Director.cpp
        src/Engine_SceneColorProbe.cpp
        src/Engine_FramePlan.cpp
        src/ViewOrchestrator.cpp
        src/FrameOrchestrator.cpp
        src/PresentationViewFamily.cpp
        src/TransferAcquireQueue.cpp
        src/Drawable.cpp
        # Retained mesh LOD groups + accepted-selection helper (app layer).
        src/MeshLodGroup.cpp
        src/FrameSlotBufferCache.cpp
        src/RenderBufferView.cpp
        src/NativeBufferReadView.cpp
        src/StorageComputeResources.cpp
        src/DrawQueue.cpp
        src/MaterialLibrary.cpp
        src/TextureLoader.cpp
        src/MeshPass.cpp
        src/DigitalPanel.cpp
        src/DigitalPanelValidation.cpp
        src/PostProcessPass.cpp
        src/PostProcessPipeline.cpp
        src/AutoExposurePass.cpp
        src/HDRPass.cpp
        src/DirectForwardTargets.cpp
        src/BloomPass.cpp
        src/ShadowPass.cpp
        src/TAAPass.cpp
        src/IBLPass.cpp
        src/TextPass.cpp
        src/SkyPass.cpp
        # Phase 4 — asset adoption seam. Lives next to its Engine sibling
        # TUs so it shares the same out-of-line Engine class declaration.
        src/ScenePass.cpp
        src/ScenePass_Direct.cpp
        src/PlanarReflectionPass.cpp
        src/ProceduralWorldPass.cpp
        src/Engine_Scene.cpp
        src/procedural/SpaceshipDojoRoomHost.cpp
        src/scene_adopt/TextureAdoptionPlan.cpp
        src/scene_adopt/MaterialClassifier.cpp
        src/scene_adopt/StaticBatchZoner.cpp
        src/scene_adopt/AdoptionTransaction.cpp
        src/CullingPass.cpp
        src/SkinningPass.cpp
        src/HZBPass.cpp
        src/OpaqueDepthIntervalPass.cpp
        src/LightCullingPass.cpp
        src/VolumetricFogPass.cpp
        src/SSCSPass.cpp
        src/VRSPass.cpp
        src/vk/AsyncUploader.cpp
    )
    add_library(mGFX::vk ALIAS mgfx_vk)
    target_compile_definitions(mgfx_vk PRIVATE
        MGFX_ENABLE_IMPLICIT_GBUFFER=$<BOOL:${MGFX_ENABLE_IMPLICIT_GBUFFER}>)

    target_include_directories(mgfx_vk PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    )
    # stb is a header-only collection — only Font.cpp pulls stb_truetype.h
    # (and only one TU defines STB_TRUETYPE_IMPLEMENTATION), so PRIVATE
    # include is enough; downstream targets never see stb directly.

    target_link_libraries(mgfx_vk PUBLIC
        mGFX::core
        mGFX::scene
        Vulkan::Vulkan
    )

    # SPIRV-Reflect: PRIVATE — only ShaderReflect.cpp uses it, and the header
    # must not leak to downstream targets. Include dir is exported by the
    # spirv-reflect-static target.
    target_link_libraries(mgfx_vk PRIVATE mGFX::dep_spirv_reflect mGFX::dep_stb)

    # Platform windowing host. The surface/lifecycle seam
    # (Context::CreateInfo.surfaceFactory + callbacks) is identical on both;
    # Window.cpp (#ifndef ANDROID) and AndroidWindow.cpp (#ifdef ANDROID) pick
    # themselves at compile time. Only the linked host libraries differ.
    if(ANDROID)
        # native_app_glue ships inside the NDK; compile it as a static lib and
        # expose its header so AndroidWindow.cpp finds <android_native_app_glue.h>.
        add_library(mgfx_android_glue STATIC
            ${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c)
        target_include_directories(mgfx_android_glue PUBLIC
            ${ANDROID_NDK}/sources/android/native_app_glue)
        target_link_libraries(mgfx_vk PUBLIC mgfx_android_glue android log)
    else()
        target_link_libraries(mgfx_vk PUBLIC glfw)
    endif()

    if(MGFX_ENABLE_XR)
        find_package(OpenXR REQUIRED)
        target_link_libraries(mgfx_vk PUBLIC OpenXR::openxr_loader)
        target_compile_definitions(mgfx_vk PUBLIC MGFX_ENABLE_XR=1)
    endif()

    target_compile_features(mgfx_vk PUBLIC cxx_std_23)

    if(MSVC)
        target_compile_options(mgfx_vk PRIVATE /W4 /permissive-)
        if(MGFX_WARNINGS_AS_ERRORS)
            target_compile_options(mgfx_vk PRIVATE /WX)
        endif()
    else()
        target_compile_options(mgfx_vk PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow
            -Wnon-virtual-dtor -Woverloaded-virtual -Wno-unused-parameter
        )
        if(MGFX_WARNINGS_AS_ERRORS)
            target_compile_options(mgfx_vk PRIVATE -Werror)
        endif()
    endif()
endif()

# ─────────────────────────────────────────────────────────────────────────────
# Shader compilation — GLSL → SPIR-V via glslc at build time.
#
# We compile every shaders/*.{vert,frag,comp} to ${CMAKE_CURRENT_BINARY_DIR}
# /shaders/<name>.<ext>.spv. Most demos depend on the `mgfx_shaders` target;
# the feedback demos instead depend on their focused presentation pair.
#
# Broad-demo binaries find the .spv at relative path
# `shaders/<name>.<ext>.spv` when run from the build dir.
# ─────────────────────────────────────────────────────────────────────────────
if(MGFX_BUILD_BACKEND)
    if(NOT Vulkan_GLSLC_EXECUTABLE)
        message(FATAL_ERROR "mGFX backend requires glslc (Vulkan_GLSLC_EXECUTABLE)")
    endif()
    include(cmake/MgfxShader.cmake)

    file(GLOB MGFX_SHADER_SRCS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.vert"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.frag"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.comp")

    # This laboratory requires optional ray-query compiler support. Baseline
    # raster consumers must not acquire that dependency through the glob.
    list(REMOVE_ITEM MGFX_SHADER_SRCS
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/nature_ray_shadow_lab.comp"
        # The material baker owns its exact artifact only when enabled.
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/island_material.comp"
        # Retained research sources, excluded from the production pipeline:
        # motion blur is prohibited; SSR has one stable-source post consumer.
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/motion_blur.comp"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/sssr.comp"
        # Orphan / conditional shaders excluded from core glob (L05):
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/taa_wind_pilot.comp"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/hzb_spd.comp"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/relief_displacement.comp"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/lib_compile_probe.frag")
    if(NOT MGFX_ENABLE_IMPLICIT_GBUFFER)
        list(REMOVE_ITEM MGFX_SHADER_SRCS
            "${CMAKE_CURRENT_SOURCE_DIR}/shaders/implicit_gbuffer.frag")
    endif()
    if(NOT MGFX_ENABLE_DEPTH_TAA)
        list(REMOVE_ITEM MGFX_SHADER_SRCS
            "${CMAKE_CURRENT_SOURCE_DIR}/shaders/taa_depth.comp")
    endif()

    # Android post/bloom shaders and shared sky shaders are cooked under
    # shaders/mobile/<name>.spv. Direct desktop rendering also uses the sky.
    file(GLOB MGFX_MOBILE_SHADER_SRCS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/mobile/*.vert"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/mobile/*.frag")
    if(NOT MGFX_BUILD_ANDROID_POST_SHADERS)
        list(REMOVE_ITEM MGFX_MOBILE_SHADER_SRCS
            "${CMAKE_CURRENT_SOURCE_DIR}/shaders/mobile/post_quest.frag"
            "${CMAKE_CURRENT_SOURCE_DIR}/shaders/mobile/bloom_quest.frag")
    endif()
    list(APPEND MGFX_SHADER_SRCS ${MGFX_MOBILE_SHADER_SRCS})

    # Variant directives are read at configure time below. Content edits can
    # add/remove a cooked artifact without changing the glob's file list, so
    # they must also invalidate configuration (not only the base SPIR-V).
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${MGFX_SHADER_SRCS})

    # List shared source files for IDE discovery. Individual outputs use the
    # compiler's depfiles, so unrelated library edits do not rebuild them.
    file(GLOB_RECURSE MGFX_SHADER_LIBS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/lib/*.glsl")
    list(APPEND MGFX_SHADER_LIBS
        "${CMAKE_CURRENT_SOURCE_DIR}/include/mgfx/MeshLightingContract.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include/mgfx/MaterialFlagsContract.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include/mgfx/TemporalMotionContract.h")

    set(MGFX_SHADER_BIN_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    file(MAKE_DIRECTORY ${MGFX_SHADER_BIN_DIR} ${MGFX_SHADER_BIN_DIR}/mobile)

    set(MGFX_SHADER_SPVS "")
    set(MGFX_SHADER_BUILD_RECEIPTS "")
    foreach(_src ${MGFX_SHADER_SRCS})
        get_filename_component(_name ${_src} NAME)
        # Preserve a shaders/mobile/ subdirectory in the output path.
        get_filename_component(_srcdir ${_src} DIRECTORY)
        get_filename_component(_srcdirname ${_srcdir} NAME)
        set(_outdir "${MGFX_SHADER_BIN_DIR}")
        if(_srcdirname STREQUAL "mobile")
            set(_outdir "${MGFX_SHADER_BIN_DIR}/mobile")
        endif()
        set(_spv "${_outdir}/${_name}.spv")

        # Base compile — every shader always produces its canonical <name>.spv
        # with no extra defines (matching the shader's own #ifndef defaults).
        mgfx_compile_shader(SOURCE "${_src}" OUTPUT "${_spv}" OUT_RECEIPT _shader_receipt
            INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
                                "${CMAKE_CURRENT_SOURCE_DIR}/include"
            COMMENT "glslc ${_name}")
        list(APPEND MGFX_SHADER_SPVS ${_spv})
        list(APPEND MGFX_SHADER_BUILD_RECEIPTS ${_shader_receipt})

        # Build variants — each `//!variant NAME=VAL [NAME2=VAL2 ...]` line in
        # the shader source asks for one extra .spv compiled with those -D
        # defines. The output name is deterministic and MUST match
        # vk::shaderVariantPath(): sort the "NAME=VAL" tokens, then append
        # ".NAME_VAL" per token. Shaders with no directive cost nothing.
        file(STRINGS ${_src} _variant_lines REGEX "^//!variant ")
        # Optional post implementations use distinct names rather than changing
        # canonical shader bytes when reconfiguring an existing Make/Ninja tree.
        # Keep definitions sorted by the common variant loop below.
        if(_name STREQUAL "post.frag" AND MGFX_ENABLE_DUOTONE_POST)
            list(APPEND _variant_lines
                "//!variant MGFX_ENABLE_DUOTONE_POST=1"
                "//!variant MGFX_ENABLE_DUOTONE_POST=1 MGFX_POST_DUOTONE_LINEAR=1")
        endif()
        if(_name STREQUAL "post.frag" AND MGFX_ENABLE_BLEACH_BYPASS_POST)
            list(APPEND _variant_lines
                "//!variant MGFX_ENABLE_BLEACH_BYPASS_POST=1"
                "//!variant MGFX_ENABLE_BLEACH_BYPASS_POST=1 MGFX_POST_BLEACH_LUMA_CHROMA=1")
        endif()
        if(_name STREQUAL "post.frag" AND MGFX_ENABLE_COLOR_VISION_POST)
            list(APPEND _variant_lines
                "//!variant MGFX_ENABLE_COLOR_VISION_POST=1"
                "//!variant MGFX_ENABLE_COLOR_VISION_POST=1 MGFX_POST_COLORVISION_DISPLAY=1")
        endif()
        if(_name STREQUAL "post.frag" AND MGFX_ENABLE_COLOR_INVERT_POST)
            list(APPEND _variant_lines
                "//!variant MGFX_ENABLE_COLOR_INVERT_POST=1"
                "//!variant MGFX_ENABLE_COLOR_INVERT_POST=1 MGFX_POST_COLORINVERT_DISPLAY=1")
        endif()
        # Every admitted ordinary mesh material recipe also has a cutout
        # companion. Keep the same tier/output defines and suffix ordering;
        # the mask bit changes fragment depth/discard behavior only.
        if(_name STREQUAL "mesh.frag")
            set(_mesh_mask_variants "")
            foreach(_mesh_variant ${_variant_lines})
                if(NOT _mesh_variant MATCHES "MGFX_MESH_ARRAY_MATERIAL=1")
                    list(APPEND _mesh_mask_variants "${_mesh_variant} MGFX_MESH_ALPHA_MASK=1")
                endif()
            endforeach()
            list(APPEND _variant_lines ${_mesh_mask_variants})
            if(MGFX_ENABLE_DEPTH_TAA)
                # Exact noncompact, ordinary opaque normal+velocity recipes
                # selected by MeshShaderRecipe. Do not cross these with masks,
                # direct output, reflection, or no-velocity variants.
                set(_temporal_mesh_lighting
                    "MGFX_MESH_LIGHTING_STAGE=1"
                    "MGFX_MESH_LIGHTING_STAGE=3"
                    "MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=3"
                    "MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=1"
                    "MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=2"
                    "MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_PROBE=2")
                foreach(_lighting ${_temporal_mesh_lighting})
                    foreach(_depth_mode 1 2)
                        list(APPEND _variant_lines
                            "//!variant MGFX_MESH_STABLE_BASE=1 ${_lighting} MGFX_TEMPORAL_DEPTH_MODE=${_depth_mode}"
                            "//!variant MGFX_MESH_STABLE_BASE=1 ${_lighting} MGFX_MESH_CORE_MATERIAL=1 MGFX_TEMPORAL_DEPTH_MODE=${_depth_mode}")
                    endforeach()
                endforeach()
            endif()
        endif()
        foreach(_vline ${_variant_lines})
            string(REGEX REPLACE "^//!variant[ \t]+" "" _defs "${_vline}")
            string(STRIP "${_defs}" _defs)
            separate_arguments(_deftokens UNIX_COMMAND "${_defs}")
            list(SORT _deftokens)  # lexicographic on the full NAME=VAL token
            set(_suffix "")
            foreach(_tok ${_deftokens})
                string(REPLACE "=" "_" _san "${_tok}")
                string(APPEND _suffix ".${_san}")
            endforeach()
            set(_vspv "${_outdir}/${_name}${_suffix}.spv")
            mgfx_compile_shader(SOURCE "${_src}" OUTPUT "${_vspv}" OUT_RECEIPT _shader_receipt
                DEFINITIONS ${_deftokens}
                INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
                                    "${CMAKE_CURRENT_SOURCE_DIR}/include"
                COMMENT "glslc ${_name} [variant${_suffix}]")
            list(APPEND MGFX_SHADER_SPVS ${_vspv})
            list(APPEND MGFX_SHADER_BUILD_RECEIPTS ${_shader_receipt})
        endforeach()
    endforeach()

    add_custom_target(mgfx_shaders DEPENDS ${MGFX_SHADER_SPVS} ${MGFX_SHADER_BUILD_RECEIPTS}
                       SOURCES ${MGFX_SHADER_SRCS} ${MGFX_SHADER_LIBS})

    # Exact subset delivery is independent of the broad default target. A family
    # manifest alone does not prove closure for an Engine or a sample program.
    include(cmake/MgfxShaderBundle.cmake)
    if(MGFX_SHADER_BUNDLE_MANIFEST)
        cmake_path(ABSOLUTE_PATH MGFX_SHADER_BUNDLE_MANIFEST
            BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE
            OUTPUT_VARIABLE _mgfx_shader_bundle_manifest)
        mgfx_add_shader_bundle(TARGET mgfx_shader_bundle
            MANIFEST "${_mgfx_shader_bundle_manifest}"
            ARTIFACTS ${MGFX_SHADER_SPVS})
        if(MGFX_SHADER_PROFILE_STAGE_DIRECTORY)
            cmake_path(ABSOLUTE_PATH MGFX_SHADER_PROFILE_STAGE_DIRECTORY
                BASE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}" NORMALIZE
                OUTPUT_VARIABLE _mgfx_profile_stage_directory)
            include(cmake/MgfxShaderProfileStage.cmake)
            set(_mgfx_profile_identity_args)
            if(EXISTS "${_mgfx_shader_bundle_manifest}.identity")
                list(APPEND _mgfx_profile_identity_args
                    IDENTITY_MANIFEST "${_mgfx_shader_bundle_manifest}.identity")
            endif()
            if(MGFX_ENABLE_SHADER_BUILD_RECEIPTS)
                list(APPEND _mgfx_profile_identity_args REQUIRE_BUILD_RECEIPTS)
            endif()
            mgfx_add_shader_profile_stage(TARGET mgfx_shader_profile_stage
                BUNDLE_TARGET mgfx_shader_bundle
                SOURCE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}"
                SOURCE_MANIFEST "${_mgfx_shader_bundle_manifest}.sources"
                PROBE_MANIFEST "${_mgfx_shader_bundle_manifest}.probes"
                DESTINATION "${_mgfx_profile_stage_directory}"
                ${_mgfx_profile_identity_args})
        endif()
    endif()

    if(_mgfx_nature_material)
        set(_nature_material_shader "${CMAKE_CURRENT_SOURCE_DIR}/shaders/island_material.comp")
        set(_nature_material_spv "${MGFX_SHADER_BIN_DIR}/island_material.comp.spv")
        if(NOT EXISTS "${_nature_material_shader}")
            message(FATAL_ERROR "Nature material baker requires ${_nature_material_shader}")
        endif()
        mgfx_compile_shader(SOURCE "${_nature_material_shader}"
            OUTPUT "${_nature_material_spv}" OUT_RECEIPT _nature_material_receipt
            INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
                                "${CMAKE_CURRENT_SOURCE_DIR}/include"
            COMMENT "glslc island_material.comp")
        add_custom_target(mgfx_nature_material_shader
            DEPENDS "${_nature_material_spv}" ${_nature_material_receipt})
        add_library(mgfx_nature_material STATIC src/nature/ProceduralMaterialBake.cpp)
        add_library(mGFX::nature_material ALIAS mgfx_nature_material)
        target_link_libraries(mgfx_nature_material PUBLIC mGFX::nature_recipe mGFX::vk)
        add_dependencies(mgfx_nature_material mgfx_nature_material_shader)
    endif()
endif()

# ─────────────────────────────────────────────────────────────────────────────
# Demos — standalone executables exercising the backend
# ─────────────────────────────────────────────────────────────────────────────
if(MGFX_ENABLE_EPI_NATIVE_FEEDBACK)
    include(cmake/MgfxEpiNativeFeedback.cmake)
    mgfx_add_epi_native_feedback("${CMAKE_CURRENT_SOURCE_DIR}/../epiC")
endif()
include(cmake/MgfxSculptureContracts.cmake)
if(MGFX_BUILD_SCULPTURE_CONTRACTS OR MGFX_BUILD_SCULPTURE_DOMAIN OR MGFX_BUILD_EPI_INTEGRATION)
    mgfx_add_sculpture_contracts()
endif()
if(MGFX_BUILD_WATER_METHODS)
    include(cmake/WaterMethods.cmake)
endif()
if(MGFX_BUILD_WATER_GALLERY)
    include(cmake/WaterGallery.cmake)
endif()
if(MGFX_BUILD_VOLCANIC_WORLD)
    include(cmake/VolcanicWorld.cmake)
endif()
if(MGFX_BUILD_FOREST_OPUS)
    include(cmake/ForestOpus.cmake)
endif()
if(MGFX_BUILD_NATURE_EXAMPLES OR MGFX_BUILD_NATURE_RAY_LAB OR MGFX_BUILD_ISLAND01)
    include(cmake/NatureExamples.cmake)
endif()
if(MGFX_BUILD_ISLAND01)
    include(cmake/Island01.cmake)
endif()
if(MGFX_BUILD_SPRINKLER_RAINBOW)
    include(cmake/SprinklerRainbow.cmake)
endif()
# Text-enabled application and demo targets share one configurable system-font
# default. Define it before any target consumes it so fresh build trees behave
# the same as reconfigured ones.
if(NOT DEFINED MGFX_DEMO_FONT_PATH)
    set(MGFX_DEMO_FONT_PATH "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"
        CACHE STRING "TTF path used by mGFX text overlays")
endif()

# Optional application layers use the actual checkout-local canonical headers.
# The mGFX libraries remain standalone and domain-agnostic below this boundary.
set(EPI_SCULPT_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../epiC/src")
if(MGFX_BUILD_SCULPTURE_DOMAIN OR MGFX_BUILD_EPI_INTEGRATION OR MGFX_ENABLE_EPI_FEEDBACK_PRODUCER OR MGFX_ENABLE_EPI_PRESET_PLAYER OR MGFX_BUILD_EPI_FEEDBACK_DEMO OR
   (MGFX_ENABLE_EPI_NATIVE_FEEDBACK AND MGFX_BUILD_DEMO AND NOT ANDROID))
    include(cmake/MgfxEpiGeneratedMath.cmake)
    mgfx_configure_epi_generated_math("${CMAKE_CURRENT_SOURCE_DIR}/.." "${CMAKE_CURRENT_BINARY_DIR}")
endif()
if(MGFX_ENABLE_EPI_FEEDBACK_PRODUCER OR MGFX_ENABLE_EPI_PRESET_PLAYER OR MGFX_BUILD_EPI_FEEDBACK_DEMO)
    find_package(OpenCL REQUIRED)
endif()
if(MGFX_ENABLE_EPI_FEEDBACK_PRODUCER OR MGFX_BUILD_EPI_FEEDBACK_DEMO)
    include(cmake/MgfxEpiFeedbackCompute.cmake)
    mgfx_add_epi_feedback_compute("${CMAKE_CURRENT_SOURCE_DIR}/../epiC")
endif()
if(MGFX_ENABLE_EPI_PRESET_PLAYER OR MGFX_BUILD_EPI_FEEDBACK_DEMO)
    include(cmake/MgfxEpiPresetPlayer.cmake)
    mgfx_add_epi_preset_player("${CMAKE_CURRENT_SOURCE_DIR}/../epiC")
endif()
if(MGFX_ENABLE_EPI_FEEDBACK_PRESENTATION OR MGFX_BUILD_EPI_FEEDBACK_DEMO OR
   (MGFX_ENABLE_EPI_NATIVE_FEEDBACK AND MGFX_BUILD_DEMO AND NOT ANDROID))
    include(cmake/MgfxEpiFeedbackPresentation.cmake)
    mgfx_add_epi_feedback_presentation("${CMAKE_CURRENT_SOURCE_DIR}/../epiC")
endif()
if(MGFX_BUILD_SCULPTURE_DOMAIN OR MGFX_BUILD_EPI_INTEGRATION)
    include(cmake/MgfxEpiDomain.cmake)

    add_executable(mgfx_epi_sculpt_preset_inspect
        ../3dEpiSculpTMorph/SculpturePresetLibraryInspector.cpp)
    target_link_libraries(mgfx_epi_sculpt_preset_inspect PRIVATE epiC::sculpt_composition)
    target_compile_features(mgfx_epi_sculpt_preset_inspect PRIVATE cxx_std_23)
    target_compile_definitions(mgfx_epi_sculpt_preset_inspect PRIVATE
        MGFX_EPI_SCULPT_PRESET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/presets")
endif()
if(MGFX_BUILD_EPI_INTEGRATION)
    add_compile_definitions(CL_TARGET_OPENCL_VERSION=300)
    add_library(epi2 INTERFACE)
    target_include_directories(epi2 INTERFACE "${EPI_SCULPT_INCLUDE_DIR}")
    include(cmake/MgfxEpiCapabilities.cmake)
    mgfx_add_epi_audio_capability("${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph")
    target_compile_definitions(mgfx_epi_sculpt_resources PRIVATE
        MGFX_EPI_RESOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/.."
        MGFX_EPI_SHADER_BINARY_DIR="${MGFX_SHADER_BIN_DIR}"
        EPI2_GENERATED_KERNEL_DIR="${EPI2_GENERATED_KERNEL_DIR}"
        MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}")
    add_library(mgfx_epi_sculpt_program STATIC
        ../3dEpiSculpTMorph/SculptureRemoteServer.cpp
        ../3dEpiSculpTMorph/SculptureProgram.cpp
        ../3dEpiSculpTMorph/stb_image_write.cpp
        ../3dEpiSculpTMorph/SculptureKernelAssembler.cpp
        ../3dEpiSculpTMorph/ExperimentResourceManifest.cpp
        ../3dEpiSculpTMorph/ExperimentResourceDelivery.cpp
        ../3dEpiSculpTMorph/ExperimentCatalog.cpp
        ../3dEpiSculpTMorph/ExperimentCaptureProvenance.cpp
        ../3dEpiSculpTMorph/ExperimentParticleAbi.cpp
        ../3dEpiSculpTMorph/ExperimentMistFieldAbi.cpp
        ../3dEpiSculpTMorph/ExperimentMistVolumeGpuAbi.cpp
        ../3dEpiSculpTMorph/ExperimentImpactSprinkler.cpp
        ../3dEpiSculpTMorph/ExperimentImpactSprinklerGpuAbi.cpp
        ../3dEpiSculpTMorph/ExperimentSprinklerObservation.cpp
        ../3dEpiSculpTMorph/ExperimentSprinklerDiagnostics.cpp
        ../3dEpiSculpTMorph/ExperimentMistDeposition.cpp
        ../3dEpiSculpTMorph/ExperimentGroundWetnessOpenClDispatcher.cpp
        ../3dEpiSculpTMorph/CoreOpenClDispatcherBase.cpp
        ../3dEpiSculpTMorph/ExperimentReactionDiffusionOpenClDispatcher.cpp
        ../3dEpiSculpTMorph/ExperimentPhaseFieldOpenClDispatcher.cpp
            ../3dEpiSculpTMorph/ExperimentQuantumWaveOpenClDispatcher.cpp
            ../3dEpiSculpTMorph/ExperimentLeniaOpenClDispatcher.cpp
            ../3dEpiSculpTMorph/ExperimentEpimorphismOpenClDispatcher.cpp
        ../3dEpiSculpTMorph/ExperimentPhaseFieldProducer.cpp
            ../3dEpiSculpTMorph/ExperimentQuantumWaveProducer.cpp
            ../3dEpiSculpTMorph/ExperimentLeniaProducer.cpp
            ../3dEpiSculpTMorph/ExperimentSpatialFluidProducer.cpp
            ../3dEpiSculpTMorph/ExperimentSpatialFluidOpenClDispatcher.cpp
            ../3dEpiSculpTMorph/ExperimentEpimorphismProducer.cpp
        ../3dEpiSculpTMorph/ExperimentGenericExternalComputeRing.cpp
        ../3dEpiSculpTMorph/ExperimentResourceExternalTransport.cpp
        ../3dEpiSculpTMorph/ExperimentResourceExternalComputeRing.cpp
        ../3dEpiSculpTMorph/ExperimentReactionDiffusionProducer.cpp
        ../3dEpiSculpTMorph/ExperimentResourceOpenClDispatcher.cpp
        ../3dEpiSculpTMorph/ExperimentApplication.cpp
        ../3dEpiSculpTMorph/ExperimentObservables.cpp
        ../3dEpiSculpTMorph/ExperimentParticleOpenClDispatcher.cpp
        ../3dEpiSculpTMorph/ExperimentSprinklerProducer.cpp
        ../3dEpiSculpTMorph/SculptureWorldProducer.cpp
        ../3dEpiSculpTMorph/SculptureWorldExternalTransport.cpp
        ../3dEpiSculpTMorph/SculptureWorldOpenClDispatcher.cpp
        ../3dEpiSculpTMorph/SculptureOpenClContext.cpp
        ../3dEpiSculpTMorph/SculptureGridExternalTransport.cpp
        ../3dEpiSculpTMorph/SculptureGridOpenClDispatcher.cpp
        ../3dEpiSculpTMorph/SculptureRaymarcher.cpp
        ../3dEpiSculpTMorph/SculptureIsosurface.cpp
        ../3dEpiSculpTMorph/SculptureGeometryExporter.cpp
        ../3dEpiSculpTMorph/SculpturePipeline.cpp
        ../3dEpiSculpTMorph/SculpturePaletteAgent.cpp
        ../3dEpiSculpTMorph/Sculpture3DProceduralWorld.cpp
        ../3dEpiSculpTMorph/SculptureSpatialMemoryField.cpp
        ../3dEpiSculpTMorph/Sculpture4DFoliation.cpp
        ../3dEpiSculpTMorph/SculptureSpatialSonifier.cpp
        ../3dEpiSculpTMorph/SculptureSpatialLBVH.cpp
        ../3dEpiSculpTMorph/SculpturePipelineCoordinator.cpp
        ../3dEpiSculpTMorph/SculptureSpatialGestureEngine.cpp

        ../3dEpiSculpTMorph/SculptureLodEngine.cpp
        ../3dEpiSculpTMorph/SculptureHopfEngine.cpp
        ../3dEpiSculpTMorph/SculptureTelemetry.cpp
        ../3dEpiSculpTMorph/SculptureMultirateEngine.cpp
        ../3dEpiSculpTMorph/SculptureStagedComputeGovernor.cpp
        ../3dEpiSculpTMorph/SculptureProgramBinaryCache.cpp
        ../3dEpiSculpTMorph/SculptureProgramSourceFingerprint.cpp
        ../3dEpiSculpTMorph/SculptureFieldGeometry.cpp
        ../3dEpiSculpTMorph/SculptureParameterComposer.cpp
        ../3dEpiSculpTMorph/SculptureKnotHomotopy.cpp
        ../3dEpiSculpTMorph/SculptureTwistorSpacetime.cpp
        ../3dEpiSculpTMorph/SculptureAtmosphereEngine.cpp
        ../3dEpiSculpTMorph/SculptureVolumetricAtmosphere.cpp
        ../3dEpiSculpTMorph/SculptureSpatialGestureFilter.cpp
        ../3dEpiSculpTMorph/SculptureOctonionFibration.cpp
        ../3dEpiSculpTMorph/SculptureAutoDirector.cpp
        ../3dEpiSculpTMorph/SculptureRibbonBraider.cpp
        ../3dEpiSculpTMorph/SculptureLiveCaptureController.cpp
        ../3dEpiSculpTMorph/SculptureGeodesicFlow.cpp
        ../3dEpiSculpTMorph/SculptureShaderSynthesizer.cpp
        ../3dEpiSculpTMorph/SculptureKernelSpecializer.cpp
        ../3dEpiSculpTMorph/SculptureControlSurfaceMapper.cpp
        ../3dEpiSculpTMorph/SculptureVariableResolutionStage.cpp
        ../3dEpiSculpTMorph/EpimorphicReliefGenerator.cpp
        ../3dEpiSculpTMorph/SculptureSequenceRecorder.cpp
        ../3dEpiSculpTMorph/SculptureTimelineSequencer.cpp
        ../3dEpiSculpTMorph/SculptureVolumetricMemory.cpp
        ../3dEpiSculpTMorph/SculptureVolumetricFieldCoupler.cpp
        ../3dEpiSculpTMorph/Sculpture4DPolychoronHomotopy.cpp
    )
    target_include_directories(mgfx_epi_sculpt_program
        PUBLIC  "${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph"
        PUBLIC  "${EPI_SCULPT_INCLUDE_DIR}"
        PUBLIC  "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_link_libraries(mgfx_epi_sculpt_program
        PUBLIC  epiC::sculpt_control
        PUBLIC  epiC::sculpt_gpu_abi
        PUBLIC  epiC::recursive_hopf_math
        PUBLIC  epiC::sculpt_resources
        PUBLIC  glm
        PUBLIC  mGFX::core
        PUBLIC  mGFX::vk
        PRIVATE epiC::audio
    )
    target_compile_features(mgfx_epi_sculpt_program PUBLIC cxx_std_23)
    target_compile_definitions(mgfx_epi_sculpt_program PUBLIC
        EPI2_GENERATED_KERNEL_DIR="${EPI2_GENERATED_KERNEL_DIR}"
        EPI2_RESOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/../epiC")

    # This legacy native composition requires OpenCL. Renderer-free math and
    # authoring are separately selectable through the domain option above.
    find_package(OpenCL REQUIRED)
    if(OpenCL_FOUND)
        target_link_libraries(mgfx_epi_sculpt_program PUBLIC OpenCL::OpenCL)
        target_compile_definitions(mgfx_epi_sculpt_program PUBLIC EPI_SCULPT_HAS_OPENCL=1 HAVE_OPENCL=1)
    endif()
    include(cmake/MgfxEpiFeedback.cmake)
    add_library(epi_sculpt_morph STATIC
        ../3dEpiSculpTMorph/SculptureFrameProducer.cpp
        ../3dEpiSculpTMorph/EpiFeedbackFieldProducer.cpp
    )
    target_include_directories(epi_sculpt_morph
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph"
    )
    target_link_libraries(epi_sculpt_morph
        PUBLIC mgfx_epi_sculpt_program epiC::feedback_compute
    )
    target_compile_features(epi_sculpt_morph PUBLIC cxx_std_23)
    # The canonical OpenCL producer is also consumed by Vulkan-only launchers.
    # Exclude GL texture ownership instead of requiring an unused GL renderer.
    target_compile_definitions(epi_sculpt_morph PUBLIC EPI_OPENCL_NO_GL_INTEROP=1)
    if(OpenCL_FOUND)
        target_link_libraries(epi_sculpt_morph PRIVATE OpenCL::OpenCL)
        target_compile_definitions(epi_sculpt_morph
            PUBLIC EPI_SCULPT_HAS_OPENCL=1 HAVE_OPENCL=1
        )
    else()
        target_compile_definitions(epi_sculpt_morph
            PRIVATE EPI_SCULPT_HAS_OPENCL=0
        )
        message(STATUS
            "mGFX: OpenCL not found; live 3dEpiSculpTMorph target is disabled")
    endif()

    # Renderer adapter kept separate from the procedural program: it consumes
    # the stable packed snapshot ABI and emits mGFX's existing instance type.
    add_library(mgfx_epi_sculpt_render_bridge STATIC
        ../3dEpiSculpTMorph/SculptureRenderBridge.cpp
        ../3dEpiSculpTMorph/EpiFeedbackFieldExternalTransport.cpp
        ../3dEpiSculpTMorph/SculptureWorldRenderBridge.cpp
        ../3dEpiSculpTMorph/SculptureExperimentRenderBridge.cpp
        ../3dEpiSculpTMorph/SculptureAcousticMistBridge.cpp
        ../3dEpiSculpTMorph/SculptureTelemetrySession.cpp
        ../3dEpiSculpTMorph/ExperimentParticleRenderBridge.cpp
        ../3dEpiSculpTMorph/ExperimentSprinklerRenderBridge.cpp
        ../3dEpiSculpTMorph/ExperimentSprinklerObserver.cpp
        ../3dEpiSculpTMorph/ExperimentMistOptics.cpp
        ../3dEpiSculpTMorph/ExperimentMistVolumeRenderBridge.cpp
        ../3dEpiSculpTMorph/ExperimentGroundWetnessRenderBridge.cpp
        ../3dEpiSculpTMorph/CoreImageRenderBridgeBase.cpp
        ../3dEpiSculpTMorph/ExperimentGenericImageRenderBridge.cpp
        ../3dEpiSculpTMorph/IExperimentExternalProducer.cpp
        ../3dEpiSculpTMorph/ExperimentTerrainMesh.cpp
        ../3dEpiSculpTMorph/SculptureWorldNavigator.cpp
        ../3dEpiSculpTMorph/SculptureWorldTourChoreographer.cpp
        ../3dEpiSculpTMorph/SculptureTimelineDirector.cpp
        ../3dEpiSculpTMorph/SculptureWorldObserver.cpp
        ../3dEpiSculpTMorph/SculpturePerformanceMonitor.cpp
        ../3dEpiSculpTMorph/SculptureFluidAtmosphereManager.cpp
        ../3dEpiSculpTMorph/SculptureAudioFeedDirector.cpp
        ../3dEpiSculpTMorph/SculptureWorldBenchmarkProfile.cpp
    )
    target_include_directories(mgfx_epi_sculpt_render_bridge
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph"
    )
    target_link_libraries(mgfx_epi_sculpt_render_bridge
        PUBLIC mgfx_epi_sculpt_program mGFX::core epi_sculpt_morph
               epiC::feedback_presentation mGFX::vk
    )
    target_compile_features(mgfx_epi_sculpt_render_bridge PUBLIC cxx_std_23)

    mgfx_add_epi_midi_capability("${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph"
        mgfx_epi_sculpt_program)
    include(cmake/MgfxExperimentRuntime.cmake)
    include(cmake/MgfxEpiApplication.cmake)

    if(OpenCL_FOUND)

        # Optical-only field demo: reuse the implicit producer/director, not
        # the legacy GLSL dielectric renderer or the world-instance launcher.
        find_package(nlohmann_json 3.2 CONFIG QUIET)
        if(TARGET nlohmann_json::nlohmann_json)
            add_executable(demo_dielectric_opencl ../3dEpiSculpTMorph/dielectric_demo.cpp)
            target_link_libraries(demo_dielectric_opencl PRIVATE nlohmann_json::nlohmann_json)
            target_link_libraries(demo_dielectric_opencl PRIVATE
                mgfx_epi_sculpt_render_bridge mgfx_epi_sculpt_program mGFX::vk epi_sculpt_morph)
            target_compile_definitions(demo_dielectric_opencl PRIVATE
                MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
                MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
                MGFX_DEMO_RUNTIME_DIR="${CMAKE_CURRENT_BINARY_DIR}"
                MGFX_DIELECTRIC_KERNEL_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/kernels/SculptureDielectric.cl"
                MGFX_DIELECTRIC_PRESET_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/presets/demos/dielectric.json")
            add_dependencies(demo_dielectric_opencl mgfx_shaders)
        else()
            message(WARNING "Skipping demo_dielectric_opencl: nlohmann_json >= 3.2 is required for replay")
        endif()

        # All bounded-world launchers share one implementation. The target's
        # only specialization is its default catalog alias; passing argv[1]
        # still selects any other registered world at runtime.
        function(add_epi_world_catalog_launcher target_name default_world)
            add_executable(${target_name}
                ../3dEpiSculpTMorph/procedural_world_demo.cpp)
            target_link_libraries(${target_name} PRIVATE
                mgfx_epi_sculpt_render_bridge
                mgfx_epi_sculpt_program
                mGFX::vk
                epi_sculpt_morph)
            target_compile_definitions(${target_name} PRIVATE
                MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
                MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
                MGFX_DEMO_RUNTIME_DIR="${CMAKE_CURRENT_BINARY_DIR}"
                MGFX_EPI_SCULPT_KERNEL_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/kernels/SculptureGenerate.cl"
                MGFX_EPI_SCULPT_WORLD_KERNEL_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/kernels/SculptureWorldGenerate.cl"
    MGFX_EPI_SCULPT_GRID_KERNEL_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/kernels/SculptureGridTransform.cl"
                MGFX_EPI_SCULPT_GRID_KERNEL_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/kernels/SculptureGridTransform.cl"
                MGFX_EPI_SCULPT_PRESET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/presets"
                MGFX_EPI_SCULPT_DEFAULT_WORLD="${default_world}"
            )
            add_dependencies(${target_name} mgfx_shaders)
        endfunction()

        add_epi_world_catalog_launcher(mgfx_demo_world_catalog
            exp_golden_phyllotaxis_cathedral)
        add_epi_world_catalog_launcher(procedural_world_demo
            exp_golden_phyllotaxis_cathedral)

        add_epi_world_catalog_launcher(demo_hopf
            hopf_fibration_drift)
        add_epi_world_catalog_launcher(demo_phyllotaxis
            exp_golden_phyllotaxis_cathedral)
        add_epi_world_catalog_launcher(demo_rossler_lorenz
            sinh_rossler_spiral_ribbon)
        add_epi_world_catalog_launcher(demo_120cell
            120_cell_quantum_hologram)
        add_epi_world_catalog_launcher(demo_neon_bubblesphere
            neon_bubblesphere)
        add_epi_world_catalog_launcher(demo_ammann_beenker
            ammann_beenker_quasicrystal)
        add_epi_world_catalog_launcher(demo_chladni
            faraday_chladni_resonance)
        add_epi_world_catalog_launcher(demo_lichtenberg
            lichtenberg_discharge)
        add_epi_world_catalog_launcher(demo_clifford_soliton
            clifford_hopf_soliton)
        add_epi_world_catalog_launcher(demo_penrose_twistor
            penrose_twistor_foliation)
        add_epi_world_catalog_launcher(demo_lie_e8_gosset
            lie_e8_gosset)
        add_epi_world_catalog_launcher(demo_conformal_relief_25d
            conformal_relief_25d)
        add_epi_world_catalog_launcher(demo_toroidal_foliation_35d
            toroidal_foliation_35d)
        add_epi_world_catalog_launcher(demo_dedekind_eta_quartic_4d
            dedekind_eta_quartic_soliton_lattice_4d)
        add_epi_world_catalog_launcher(demo_kuramoto_canopy_35d
            kuramoto_hyperbolic_synchronization_canopy_35d)
        add_epi_world_catalog_launcher(demo_120cell_coxeter
            120_cell_coxeter)
        add_epi_world_catalog_launcher(demo_hyperbolic_honeycomb_4d
            hyperbolic_honeycomb_4d)
        add_epi_world_catalog_launcher(demo_600cell
            hexacosichoron_600cell)

        add_executable(canonical_stereo_relief_demo
            ../3dEpiSculpTMorph/canonical_stereo_relief_demo.cpp)
        target_link_libraries(canonical_stereo_relief_demo PRIVATE
            mgfx_epi_sculpt_render_bridge epi_sculpt_morph mGFX::vk)
        target_compile_definitions(canonical_stereo_relief_demo PRIVATE
            MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
            MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
            MGFX_DEMO_RUNTIME_DIR="${CMAKE_CURRENT_BINARY_DIR}"
            MGFX_EPI2_KERNEL_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../epiC/kernels/main.cl")
        add_dependencies(canonical_stereo_relief_demo mgfx_shaders)

        # Isolated experiment-world route.  OpenCL owns the deterministic
        # sprinkler mechanism, particles, mist, and wetness fields; Vulkan
        # owns the procedural woodland and observer-dependent presentation.
        # Keep this target separate from the sculpture snapshot lifecycle.

        
        #add_executable(catalog_experiment_demo ../3dEpiSculpTMorph/catalog_experiment_demo.cpp)
        #target_link_libraries(catalog_experiment_demo PRIVATE mgfx_epi_sculpt_render_bridge mgfx_epi_sculpt_program mGFX::vk epi_sculpt_morph)
        #add_dependencies(catalog_experiment_demo mgfx_shaders)

        #add_executable(sprinkler_rainbow_experiment_demo ../3dEpiSculpTMorph/sprinkler_rainbow_experiment_demo.cpp)
        #target_link_libraries(sprinkler_rainbow_experiment_demo PRIVATE mgfx_epi_sculpt_render_bridge mgfx_epi_sculpt_program mGFX::vk epi_sculpt_morph)
        #add_dependencies(sprinkler_rainbow_experiment_demo mgfx_shaders)

        #add_executable(catalog_experiment_launcher ../3dEpiSculpTMorph/catalog_experiment_launcher.cpp)
        #target_link_libraries(catalog_experiment_launcher PRIVATE mgfx_epi_sculpt_render_bridge mgfx_epi_sculpt_program mGFX::vk epi_sculpt_morph)
        #add_dependencies(catalog_experiment_launcher mgfx_shaders)

        #add_executable(demo_reaction_diffusion_morphogenesis ../3dEpiSculpTMorph/reaction_diffusion_morphogenesis_demo.cpp)
        #target_link_libraries(demo_reaction_diffusion_morphogenesis PRIVATE mgfx_epi_sculpt_render_bridge mgfx_epi_sculpt_program mGFX::vk epi_sculpt_morph)
        #add_dependencies(demo_reaction_diffusion_morphogenesis mgfx_shaders)

        #add_executable(demo_phase_field_topology ../3dEpiSculpTMorph/phase_field_topology_demo.cpp)
        #target_link_libraries(demo_phase_field_topology PRIVATE mgfx_epi_sculpt_render_bridge mgfx_epi_sculpt_program mGFX::vk epi_sculpt_morph)
        #add_dependencies(demo_phase_field_topology mgfx_shaders)

    endif()

else()
    message(STATUS "mGFX: parent epiC integration disabled")
endif()

# Both feedback demos share this focused presentation shader pair.
if(MGFX_BUILD_EPI_FEEDBACK_DEMO OR (MGFX_ENABLE_EPI_NATIVE_FEEDBACK AND MGFX_BUILD_DEMO AND NOT ANDROID))
    set(_mgfx_epi_feedback_shader_dir "${CMAKE_CURRENT_BINARY_DIR}/epi_feedback_shaders")
    file(MAKE_DIRECTORY "${_mgfx_epi_feedback_shader_dir}")
    set(_mgfx_epi_feedback_shader_outputs)
    foreach(_shader IN ITEMS post.vert feedback_present.frag)
        set(_output "${_mgfx_epi_feedback_shader_dir}/${_shader}.spv")
        mgfx_compile_shader(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${_shader}"
            OUTPUT "${_output}" OUT_RECEIPT _receipt
            INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
                                "${CMAKE_CURRENT_SOURCE_DIR}/include"
            COMMENT "Compiling epiC feedback demo shader ${_shader}")
        list(APPEND _mgfx_epi_feedback_shader_outputs "${_output}" ${_receipt})
    endforeach()
    add_custom_target(mgfx_epi_feedback_demo_shaders DEPENDS ${_mgfx_epi_feedback_shader_outputs})
endif()

if(MGFX_ENABLE_EPI_NATIVE_FEEDBACK AND MGFX_BUILD_DEMO AND NOT ANDROID)
    add_executable(mgfx_demo_native_feedback_snapshot
        demo/native_feedback_snapshot/main.cpp)
    get_target_property(_mgfx_native_feedback_shader_dir mgfx_epi_native_feedback
        MGFX_EPI_NATIVE_SHADER_DIRECTORY)
    target_link_libraries(mgfx_demo_native_feedback_snapshot PRIVATE
        mGFX::vk epiC::native_feedback epiC::feedback_presentation)
    target_include_directories(mgfx_demo_native_feedback_snapshot PRIVATE
        "${EPI2_GENERATED_INCLUDE_DIR}")
    target_compile_features(mgfx_demo_native_feedback_snapshot PRIVATE cxx_std_23)
    target_compile_definitions(mgfx_demo_native_feedback_snapshot PRIVATE
        MGFX_EPI_NATIVE_SHADER_DIRECTORY="${_mgfx_native_feedback_shader_dir}"
        MGFX_DEMO_SHADER_BIN_DIR="${_mgfx_epi_feedback_shader_dir}")
    add_dependencies(mgfx_demo_native_feedback_snapshot mgfx_epi_feedback_demo_shaders ${EPI2_GENERATE_MATH_TARGET})
endif()

if(MGFX_BUILD_EPI_FEEDBACK_DEMO)
    get_filename_component(_mgfx_epi_feedback_kernel "${CMAKE_CURRENT_SOURCE_DIR}/../epiC/kernels/main.cl" REALPATH)
    add_executable(mgfx_demo_epi_feedback demo/epi_feedback/main.cpp)
    target_link_libraries(mgfx_demo_epi_feedback PRIVATE epiC::feedback_compute epiC::preset_player epiC::feedback_presentation)
    target_compile_features(mgfx_demo_epi_feedback PRIVATE cxx_std_23)
    target_compile_definitions(mgfx_demo_epi_feedback PRIVATE
        MGFX_EPI_FEEDBACK_SHADER_DIR="${_mgfx_epi_feedback_shader_dir}"
        MGFX_EPI_FEEDBACK_KERNEL_PATH="${_mgfx_epi_feedback_kernel}")
    add_dependencies(mgfx_demo_epi_feedback mgfx_epi_feedback_demo_shaders)
endif()

if(MGFX_BUILD_DEMO OR MGFX_BUILD_ENGINE_MINIMAL)
    add_executable(mgfx_demo_engine_minimal demo/engine_minimal/main.cpp)
    target_link_libraries(mgfx_demo_engine_minimal PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_engine_minimal PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_SHADER_BIN_DIR="${MGFX_SHADER_BIN_DIR}"
    )
    add_dependencies(mgfx_demo_engine_minimal mgfx_shaders)
endif()

if(MGFX_BUILD_QUEST3_ROOM)
    add_executable(mgfx_quest3_room
        examples/quest3_room/main.cpp
        examples/quest3_room/RoomScene.cpp
        examples/quest3_room/TestPattern.cpp
        examples/quest3_room/RoomProfile.cpp
        examples/quest3_room/RoomMeasurements.cpp)
    target_link_libraries(mgfx_quest3_room PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_quest3_room PRIVATE
        MGFX_ROOM_PROJECT_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/.."
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_SHADER_BIN_DIR="${MGFX_SHADER_BIN_DIR}")
    add_dependencies(mgfx_quest3_room mgfx_shaders)
endif()

if(MGFX_BUILD_POST_DUOTONE_DEMO)
    add_executable(mgfx_demo_post_duotone demo/post_duotone/main.cpp)
    target_link_libraries(mgfx_demo_post_duotone PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_post_duotone PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_SHADER_BIN_DIR="${MGFX_SHADER_BIN_DIR}"
        MGFX_DEMO_IMPLICIT_GBUFFER=$<BOOL:${MGFX_ENABLE_IMPLICIT_GBUFFER}>)
    add_dependencies(mgfx_demo_post_duotone mgfx_shaders)
endif()

if(MGFX_BUILD_POST_BLEACH_DEMO)
    add_executable(mgfx_demo_post_bleach demo/post_bleach/main.cpp)
    target_link_libraries(mgfx_demo_post_bleach PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_post_bleach PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_SHADER_BIN_DIR="${MGFX_SHADER_BIN_DIR}")
    add_dependencies(mgfx_demo_post_bleach mgfx_shaders)
endif()


if(MGFX_BUILD_POST_COLORVISION_DEMO)
    add_executable(mgfx_demo_post_colorvision demo/post_colorvision/main.cpp)
    target_link_libraries(mgfx_demo_post_colorvision PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_post_colorvision PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_SHADER_BIN_DIR="${MGFX_SHADER_BIN_DIR}")
    add_dependencies(mgfx_demo_post_colorvision mgfx_shaders)
endif()

if(MGFX_BUILD_POST_NEGATIVE_DEMO)
    add_executable(mgfx_demo_post_negative demo/post_negative/main.cpp)
    target_link_libraries(mgfx_demo_post_negative PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_post_negative PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_SHADER_BIN_DIR="${MGFX_SHADER_BIN_DIR}")
    add_dependencies(mgfx_demo_post_negative mgfx_shaders)
endif()

if(MGFX_BUILD_TEMPORAL_DEPTH_DEMO)
    add_executable(mgfx_demo_temporal_depth demo/temporal_depth/main.cpp)
    target_link_libraries(mgfx_demo_temporal_depth PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_temporal_depth PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_SHADER_BIN_DIR="${MGFX_SHADER_BIN_DIR}")
    add_dependencies(mgfx_demo_temporal_depth mgfx_shaders)
endif()

if(MGFX_BUILD_DEMO)
    add_executable(mgfx_demo_dielectric_manifold demo/dielectric_manifold/main.cpp)
    target_link_libraries(mgfx_demo_dielectric_manifold PRIVATE mGFX::vk)
    add_dependencies(mgfx_demo_dielectric_manifold mgfx_shaders)

    add_executable(mgfx_demo_procedural_dojo_room demo/procedural_dojo_room/main.cpp)
    target_link_libraries(mgfx_demo_procedural_dojo_room PRIVATE mGFX::vk mGFX::scene)
    add_dependencies(mgfx_demo_procedural_dojo_room mgfx_shaders)

    add_executable(mgfx_demo_window demo/window/main.cpp)
    target_link_libraries(mgfx_demo_window PRIVATE mGFX::vk)
    add_dependencies(mgfx_demo_window mgfx_shaders)

    add_executable(mgfx_demo_cube demo/cube/main.cpp)
    target_link_libraries(mgfx_demo_cube PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_cube PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
    )
    add_dependencies(mgfx_demo_cube mgfx_shaders)

    add_executable(mgfx_demo_spheres demo/spheres/main.cpp)
    target_link_libraries(mgfx_demo_spheres PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_spheres PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders/"
    )
    add_dependencies(mgfx_demo_spheres mgfx_shaders)

    add_executable(mgfx_demo_surface_water demo/surface_water/main.cpp)
    target_link_libraries(mgfx_demo_surface_water PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_surface_water PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_SHADER_BIN_DIR="${MGFX_SHADER_BIN_DIR}"
    )
    add_dependencies(mgfx_demo_surface_water mgfx_shaders)

    if(MGFX_BUILD_TERRAIN_LAYERS_DEMO)
        add_executable(mgfx_demo_terrain_layers demo/terrain_layers/main.cpp)
        target_link_libraries(mgfx_demo_terrain_layers PRIVATE mGFX::vk)
        target_compile_definitions(mgfx_demo_terrain_layers PRIVATE
            MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
            MGFX_DEMO_SHADER_BIN_DIR="${MGFX_SHADER_BIN_DIR}"
        )
        add_dependencies(mgfx_demo_terrain_layers mgfx_shaders)
    endif()

    if(MGFX_ENABLE_NATURE_MATERIAL)
        add_executable(mgfx_demo_nature_material demo/nature_material/main.cpp)
        target_link_libraries(mgfx_demo_nature_material PRIVATE mGFX::nature_material)
        target_compile_definitions(mgfx_demo_nature_material PRIVATE
            MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
            MGFX_DEMO_SHADER_BIN_DIR="${MGFX_SHADER_BIN_DIR}"
        )
        add_dependencies(mgfx_demo_nature_material mgfx_shaders)
    endif()

    add_executable(mgfx_demo_texture_loader demo/texture_loader_demo/main.cpp)
    target_link_libraries(mgfx_demo_texture_loader PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_texture_loader PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets/"
    )
    add_dependencies(mgfx_demo_texture_loader mgfx_shaders)

    # Phase 3.9+ — LightRigTimeline driver demo. Same minimal scene as
    # engine_minimal, but lights come from a 4-keyframe day-arc installed
    # via Engine::setLightRigTimeline + advanceLightRigTime.
    add_executable(mgfx_demo_light_rig_timeline demo/light_rig_timeline/main.cpp)
    target_link_libraries(mgfx_demo_light_rig_timeline PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_light_rig_timeline PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
    )
    add_dependencies(mgfx_demo_light_rig_timeline mgfx_shaders)

    # Phase 3.0 slice D — bloom + translucent glass eyeball test.
    # Static scene with 3 emissive spheres, 1 reference, 1 glass front;
    # exists to validate the bloom mip chain + translucent bucket together.
    add_executable(mgfx_demo_bloom_glass demo/bloom_glass/main.cpp)
    target_link_libraries(mgfx_demo_bloom_glass PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_bloom_glass PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
    )
    add_dependencies(mgfx_demo_bloom_glass mgfx_shaders)

    # Phase 3.3 — text_hud demo. Spinning cube + live FPS counter rendered
    # via the new Engine::drawText overlay. Uses the system DejaVuSansMono
    # font on Linux by default; override with MGFX_DEMO_FONT_PATH at
    # configure time if a different font is preferred.
    add_executable(mgfx_demo_text_hud demo/text_hud/main.cpp)
    target_link_libraries(mgfx_demo_text_hud PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_text_hud PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
    )
    add_dependencies(mgfx_demo_text_hud mgfx_shaders)

    # AAA-style render-quality toggle demo. Same scene at any tier
    # (--quality=basic|standard|high|ultra) or with per-feature overrides
    # (--no-bloom, --no-shadows, --no-translucent, --no-tonemap, --ao,
    # --ssr, --volumetric, --refraction, …). Demonstrates the canonical
    # "set tier, parse argv, hand to Engine" flow.
    add_executable(mgfx_demo_quality_tiers demo/quality_tiers/main.cpp)
    target_link_libraries(mgfx_demo_quality_tiers PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_quality_tiers PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
    )
    add_dependencies(mgfx_demo_quality_tiers mgfx_shaders)

    # 4×4 procedural-material grid. Engine-built meshes (sphere/cube/cylinder/
    # bottle), host-authored materials, no asset loading. Rows escalate in
    # render-feature dependency: opaque PBR → metals → translucent → IoR
    # refraction + emissive bloom — so `--quality=basic|standard|high|ultra`
    # produces a visibly different number of lit cells. The intended
    # observation surface for the AAA-toggle architecture in RenderQuality.h.
    add_executable(mgfx_demo_procedural_grid demo/procedural_grid/main.cpp)
    target_link_libraries(mgfx_demo_procedural_grid PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_procedural_grid PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
    )
    add_dependencies(mgfx_demo_procedural_grid mgfx_shaders)

    # Procedural Test Grid — streamlined, asset-free Engine render flow.
    # The 4x4 material corpus lives in pbr::procedural_grid so the demo is
    # mostly the canonical program sequence: create Engine, create built-in
    # meshes, register internal materials, draw opaque then translucent cells.
    # Includes a structured opaque backdrop so glass/ice/water refraction has
    # visible content to bend.
    add_executable(mgfx_demo_procedural_material_grid demo/procedural_material_grid/main.cpp)
    target_link_libraries(mgfx_demo_procedural_material_grid PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_procedural_material_grid PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
    )
    add_dependencies(mgfx_demo_procedural_material_grid mgfx_shaders)

    # 4×4 translucent / transmissive material grid — sibling to
    # procedural_grid, all sixteen cells dedicated to KHR_materials_transmission
    # phenomena. Row 0 alpha-blend baseline, row 1 pure IoR (cubes, varying ior),
    # row 2 IoR + Beer-Lambert volume tint (spheres, varying attenuationColor),
    # row 3 real-world named showcase (ice cube / water bottle / crystal
    # prism / frosted lantern). Plants a striped opaque backdrop + ground
    # plane so refraction has structured content to bend. Defaults to
    # `--quality=ultra` so the refraction gate is on out of the box.
    add_executable(mgfx_demo_translucent_grid demo/translucent_grid/main.cpp)
    target_link_libraries(mgfx_demo_translucent_grid PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_translucent_grid PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
    )
    # Effect-specific and motion-blur showcases remain as source; their
    # post effects are outside the admitted core rendering policy.
    add_dependencies(mgfx_demo_translucent_grid mgfx_shaders)

    # Phase 4 — asset-loader payoff: load a GLB and a USDZ side-by-side
    # through UniversalAssetLoader → Engine::adopt → SceneHandle. The
    # smallest end-to-end proof that scene::gltf::GLTFLoader and
    # scene::usd::USDLoader produce engine-renderable output. Links to
    # mGFX::scene for the loaders + mGFX::vk for the Engine façade.
    add_executable(mgfx_demo_asset_load demo/asset_load/main.cpp)
    target_link_libraries(mgfx_demo_asset_load PRIVATE mGFX::vk mGFX::scene)
    target_compile_definitions(mgfx_demo_asset_load PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
    )
    add_dependencies(mgfx_demo_asset_load mgfx_shaders)

    # 4×4 asset-loaded grid — sibling to procedural_grid / translucent_grid,
    # but every cell loads a real GLB / USDZ / USDC / glTF from
    # `mGFX/assets/gfx-assets/` via UniversalAssetLoader. Curated for a
    # variety-per-row layout: GLB sabers / USDZ sabers / drones+misc /
    # rooms+character. Failed loads fall back to a red procedural cube so
    # the failure mode is visible. MGFX_DEMO_ASSET_DIR resolves at compile
    # time so the demo runs from any working directory.
    add_executable(mgfx_demo_asset_grid demo/asset_grid/main.cpp)
    target_link_libraries(mgfx_demo_asset_grid PRIVATE mGFX::vk mGFX::scene)
    target_compile_definitions(mgfx_demo_asset_grid PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
        MGFX_DEMO_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets/gfx-assets/"
    )
    add_dependencies(mgfx_demo_asset_grid mgfx_shaders)

    # Phase 6 — Auto-Exposure showcase.
    add_executable(mgfx_demo_auto_exposure demo/auto_exposure/main.cpp)
    target_link_libraries(mgfx_demo_auto_exposure PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_auto_exposure PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
    )
    add_dependencies(mgfx_demo_auto_exposure mgfx_shaders)

    # Phase 6 — GPU-driven Culling showcase.
    add_executable(mgfx_demo_gpu_culling demo/gpu_culling/main.cpp)
    target_link_libraries(mgfx_demo_gpu_culling PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_gpu_culling PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
    )
    add_dependencies(mgfx_demo_gpu_culling mgfx_shaders)

    # Procedural City Generation showcase.
    add_executable(mgfx_demo_procedural_city demo/procedural_city/main.cpp)
    target_link_libraries(mgfx_demo_procedural_city PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_procedural_city PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
    )
    add_dependencies(mgfx_demo_procedural_city mgfx_shaders)

    # Procedural Tree Generation showcase.
    add_executable(mgfx_demo_procedural_tree demo/procedural_tree/main.cpp)
    target_link_libraries(mgfx_demo_procedural_tree PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_procedural_tree PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_SHADER_BIN_DIR="${MGFX_SHADER_BIN_DIR}"
        MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
    )
    add_dependencies(mgfx_demo_procedural_tree mgfx_shaders)

    # Generated mesh LOD chains (cold QEM) + screen-height selection.
    add_executable(mgfx_demo_mesh_lod demo/mesh_lod/main.cpp)
    target_link_libraries(mgfx_demo_mesh_lod PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_mesh_lod PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_SHADER_BIN_DIR="${MGFX_SHADER_BIN_DIR}"
        MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
    )
    add_dependencies(mgfx_demo_mesh_lod mgfx_shaders)

    add_executable(mgfx_demo_skinning_showcase demo/skinning_showcase/main.cpp)
    target_link_libraries(mgfx_demo_skinning_showcase PRIVATE mGFX::vk mGFX::scene)
    target_compile_definitions(mgfx_demo_skinning_showcase PRIVATE 
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
    )
    add_dependencies(mgfx_demo_skinning_showcase mgfx_shaders)

    # Torus Showcase Demo
    add_executable(mgfx_demo_torus_showcase demo/torus_showcase/main.cpp)
    target_link_libraries(mgfx_demo_torus_showcase PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_torus_showcase PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
    )
    add_dependencies(mgfx_demo_torus_showcase mgfx_shaders)

    # Torus Knot Showcase Demo
    add_executable(mgfx_demo_torus_knot_showcase demo/torus_knot_showcase/main.cpp)
    target_link_libraries(mgfx_demo_torus_knot_showcase PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_torus_knot_showcase PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
    )
    add_dependencies(mgfx_demo_torus_knot_showcase mgfx_shaders)

    # Application-owned OpenCL -> Vulkan path. mGFX consumes the immutable ABI
    # snapshot without owning epiC's procedural semantics.
    if(TARGET epi_sculpt_morph AND OpenCL_FOUND)


        add_executable(mgfx_demo_3d_epi_sculpt_morph
            ../3dEpiSculpTMorph/main.cpp)
        set_target_properties(mgfx_demo_3d_epi_sculpt_morph PROPERTIES
            OUTPUT_NAME "3dEpiSculpTMorph"
        )
        target_link_libraries(mgfx_demo_3d_epi_sculpt_morph PRIVATE epiC::application)
target_link_libraries(mgfx_demo_3d_epi_sculpt_morph
            PRIVATE mGFX::vk
                    epi_sculpt_morph
                    mgfx_epi_sculpt_render_bridge
        )
        target_compile_definitions(mgfx_demo_3d_epi_sculpt_morph PRIVATE
            MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
            MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
            MGFX_DEMO_RUNTIME_DIR="${CMAKE_CURRENT_BINARY_DIR}"
            MGFX_EPI_SCULPT_KERNEL_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/kernels/SculptureGenerate.cl"
            MGFX_EPI_SCULPT_WORLD_KERNEL_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/kernels/SculptureWorldGenerate.cl"
    MGFX_EPI_SCULPT_GRID_KERNEL_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/kernels/SculptureGridTransform.cl"
                MGFX_EPI_SCULPT_GRID_KERNEL_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/kernels/SculptureGridTransform.cl"
            MGFX_EPI_SCULPT_RAYMARCH_KERNEL_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/kernels/SculptureRaymarch.cl"
            MGFX_EPI2_KERNEL_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../epiC/kernels/main.cl"
            MGFX_EPI_SCULPT_PRESET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/presets"
        )
        add_dependencies(mgfx_demo_3d_epi_sculpt_morph mgfx_shaders)
    endif()
    # Weather Showcase Demo
    add_executable(mgfx_demo_weather_showcase demo/weather_showcase/main.cpp)
    target_link_libraries(mgfx_demo_weather_showcase PRIVATE mGFX::vk)
    target_compile_definitions(mgfx_demo_weather_showcase PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
    )
    add_dependencies(mgfx_demo_weather_showcase mgfx_shaders)

    # Streaming Showcase Demo (Phase 75/76 Async Load/Adopt)
    add_executable(mgfx_demo_streaming_showcase demo/streaming_showcase/main.cpp)
    target_link_libraries(mgfx_demo_streaming_showcase PRIVATE mGFX::vk mGFX::scene)
    target_compile_definitions(mgfx_demo_streaming_showcase PRIVATE
        MGFX_DEMO_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        MGFX_DEMO_FONT_PATH="${MGFX_DEMO_FONT_PATH}"
        MGFX_DEMO_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets/gfx-assets/"
    )
    add_dependencies(mgfx_demo_streaming_showcase mgfx_shaders)
endif()

# ─────────────────────────────────────────────────────────────────────────────
# Tests
# ─────────────────────────────────────────────────────────────────────────────
if(MGFX_BUILD_TESTS)
    # Header-only application policy: no renderer, Vulkan or shader dependency.
    add_executable(mgfx_test_scene_render_scale_advisor tests/test_scene_render_scale_advisor.cpp)
    target_include_directories(mgfx_test_scene_render_scale_advisor PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_compile_features(mgfx_test_scene_render_scale_advisor PRIVATE cxx_std_23)
    add_test(NAME SceneRenderScaleAdvisor COMMAND mgfx_test_scene_render_scale_advisor)

    if(TARGET mgfx_vk)
        # Real SceneHandle ownership with device-free native boundary doubles.
        # Vulkan headers are needed, but neither backend nor shaders are linked.
        add_executable(mgfx_test_scene_handle_ownership tests/test_scene_handle_ownership.cpp)
        target_include_directories(mgfx_test_scene_handle_ownership BEFORE PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/buffer_fixture"
            "${CMAKE_CURRENT_SOURCE_DIR}/include" ${Vulkan_INCLUDE_DIRS})
        target_compile_features(mgfx_test_scene_handle_ownership PRIVATE cxx_std_23)
        target_compile_definitions(mgfx_test_scene_handle_ownership PRIVATE
            GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS)
        target_link_libraries(mgfx_test_scene_handle_ownership PRIVATE mGFX::dep_glm)
        add_test(NAME SceneHandleOwnership COMMAND mgfx_test_scene_handle_ownership)
        set_tests_properties(SceneHandleOwnership PROPERTIES LABELS mgfx-scene TIMEOUT 10)

        # Cross-owner scale contract needs Vulkan value types, no native linking.
        add_executable(mgfx_test_scene_render_scale_contract tests/test_scene_render_scale_contract.cpp)
        target_include_directories(mgfx_test_scene_render_scale_contract PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include" ${Vulkan_INCLUDE_DIRS})
        target_compile_features(mgfx_test_scene_render_scale_contract PRIVATE cxx_std_23)
        add_test(NAME SceneRenderScaleContract COMMAND mgfx_test_scene_render_scale_contract)

        add_executable(mgfx_test_render_graph_contract tests/test_render_graph_contract.cpp)
        target_include_directories(mgfx_test_render_graph_contract PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(mgfx_test_render_graph_contract PRIVATE mGFX::vk)
        add_test(NAME RenderGraphContract COMMAND mgfx_test_render_graph_contract)
    endif()

    if(TARGET mgfx_epi_sculpt_render_bridge)
        add_executable(mgfx_test_stereo_presentation_contract tests/test_stereo_presentation_contract.cpp)
        target_link_libraries(mgfx_test_stereo_presentation_contract PRIVATE mgfx_epi_sculpt_render_bridge)
        add_test(NAME StereoPresentationContract COMMAND mgfx_test_stereo_presentation_contract)
    endif()
    
    if(TARGET epiC::feedback_compute)
        add_executable(mgfx_test_epic_feedback_compute tests/test_epic_feedback_compute.cpp)
        target_link_libraries(mgfx_test_epic_feedback_compute PRIVATE epiC::feedback_compute)
        add_test(NAME EpiFeedbackComputeProtocol COMMAND mgfx_test_epic_feedback_compute)
    endif()

    add_executable(mgfx_test_schema tests/test_schema.cpp)
    target_link_libraries(mgfx_test_schema PRIVATE mGFX::core)
    target_compile_definitions(mgfx_test_schema PRIVATE
        MGFX_TEST_ANDROID_POST_SHADERS=$<BOOL:${MGFX_BUILD_ANDROID_POST_SHADERS}>
        MGFX_TEST_IMPLICIT_GBUFFER=$<BOOL:${MGFX_ENABLE_IMPLICIT_GBUFFER}>)
    if(MGFX_BUILD_BACKEND)
        add_dependencies(mgfx_test_schema mgfx_shaders)
        add_test(NAME RenderSchemaValidator COMMAND mgfx_test_schema "${CMAKE_CURRENT_SOURCE_DIR}/shaders" "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    else()
        # Without the backend there are no compiled shader artifacts to check.
        add_test(NAME RenderSchemaValidator COMMAND mgfx_test_schema "${CMAKE_CURRENT_SOURCE_DIR}/shaders" "")
        set_tests_properties(RenderSchemaValidator PROPERTIES LABELS mgfx-core)
    endif()
    
    add_executable(mgfx_test_math tests/test_math.cpp)
    target_link_libraries(mgfx_test_math PRIVATE mGFX::core)
    add_test(NAME MaterialPackMath COMMAND mgfx_test_math)

    add_executable(mgfx_test_light_placement tests/test_light_placement.cpp)
    target_link_libraries(mgfx_test_light_placement PRIVATE mGFX::core)
    add_test(NAME LightPlacement COMMAND mgfx_test_light_placement)
    set_tests_properties(LightPlacement PROPERTIES LABELS mgfx-core)

    add_executable(mgfx_test_streaming_timeline tests/test_streaming_timeline.cpp)
    target_compile_features(mgfx_test_streaming_timeline PRIVATE cxx_std_23)
    add_test(NAME StreamingTimeline COMMAND mgfx_test_streaming_timeline)
    set_tests_properties(StreamingTimeline PROPERTIES LABELS mgfx-sample TIMEOUT 10)

    add_executable(mgfx_test_camera_framing tests/test_camera_framing.cpp)
    target_link_libraries(mgfx_test_camera_framing PRIVATE mGFX::core)
    add_test(NAME CameraFraming COMMAND mgfx_test_camera_framing)
    set_tests_properties(CameraFraming PROPERTIES LABELS mgfx-core)

    add_executable(mgfx_test_alpha_mask_mip_policy tests/test_alpha_mask_mip_policy.cpp)
    target_link_libraries(mgfx_test_alpha_mask_mip_policy PRIVATE mGFX::core)
    add_test(NAME AlphaMaskMipPolicy COMMAND mgfx_test_alpha_mask_mip_policy)

    if(TARGET mgfx_scene)
        add_executable(mgfx_test_scene_geometry_bounds tests/test_scene_geometry_bounds.cpp)
        target_link_libraries(mgfx_test_scene_geometry_bounds PRIVATE mGFX::scene)
        add_test(NAME SceneGeometryBounds COMMAND mgfx_test_scene_geometry_bounds)
        set_tests_properties(SceneGeometryBounds PROPERTIES LABELS mgfx-scene)

        add_executable(mgfx_test_asset_auto_fit tests/test_asset_auto_fit.cpp)
        target_link_libraries(mgfx_test_asset_auto_fit PRIVATE mGFX::scene)
        add_test(NAME AssetAutoFit COMMAND mgfx_test_asset_auto_fit)
        set_tests_properties(AssetAutoFit PROPERTIES LABELS mgfx-scene)

        add_executable(mgfx_test_streaming_preparation tests/test_streaming_preparation.cpp)
        target_link_libraries(mgfx_test_streaming_preparation PRIVATE mGFX::scene)
        add_test(NAME StreamingPreparation COMMAND mgfx_test_streaming_preparation
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_streaming_preparation.cpp")
        set_tests_properties(StreamingPreparation PROPERTIES LABELS mgfx-scene TIMEOUT 20)

        # CPU-only: QEM simplifier, compaction, screen-height LOD selection.
        add_executable(mgfx_test_mesh_simplify tests/test_mesh_simplify.cpp)
        target_link_libraries(mgfx_test_mesh_simplify PRIVATE mGFX::scene)
        add_test(NAME MeshSimplifyLod COMMAND mgfx_test_mesh_simplify)
    endif()

    if(TARGET mgfx_nature_recipe)
        add_executable(mgfx_test_nature_material tests/test_nature_material.cpp)
        target_link_libraries(mgfx_test_nature_material PRIVATE mGFX::nature_recipe)
        add_test(NAME NatureMaterialRecipe COMMAND mgfx_test_nature_material)

        add_executable(mgfx_test_material_distance_wear tests/test_material_distance_wear.cpp)
        target_link_libraries(mgfx_test_material_distance_wear PRIVATE mGFX::nature_recipe)
        add_test(NAME MaterialDistanceWear COMMAND mgfx_test_material_distance_wear)

        add_executable(mgfx_test_material_recipe_transition tests/test_material_recipe_transition.cpp)
        target_link_libraries(mgfx_test_material_recipe_transition PRIVATE mGFX::nature_recipe)
        add_test(NAME MaterialRecipeTransition COMMAND mgfx_test_material_recipe_transition)

        add_executable(mgfx_test_material_recipe_playback tests/test_material_recipe_playback.cpp)
        target_link_libraries(mgfx_test_material_recipe_playback PRIVATE mGFX::nature_recipe)
        add_test(NAME MaterialRecipePlayback COMMAND mgfx_test_material_recipe_playback)
    endif()

    if(TARGET mgfx_vk)
        # Semantic normal-mean mip cooking, all-use material classification, and cache keys.
        add_executable(mgfx_test_texture_normal_mean_adoption tests/test_texture_normal_mean_adoption.cpp)
        target_link_libraries(mgfx_test_texture_normal_mean_adoption PRIVATE mGFX::vk)
        add_test(NAME TextureNormalMeanAdoption COMMAND mgfx_test_texture_normal_mean_adoption)
    endif()

    if(TARGET mgfx_epi_sculpt_program)
        add_executable(mgfx_test_epi_sculpt_program tests/test_epi_sculpt_program.cpp)
        target_link_libraries(mgfx_test_epi_sculpt_program PRIVATE mgfx_epi_sculpt_program epi_sculpt_morph)
        add_test(NAME EpiSculptureProgram COMMAND mgfx_test_epi_sculpt_program)

        add_executable(mgfx_test_epi_sculpt_world_catalog
            tests/test_epi_sculpt_world_catalog.cpp)
        target_link_libraries(mgfx_test_epi_sculpt_world_catalog
            PRIVATE mgfx_epi_sculpt_render_bridge)
        target_compile_definitions(mgfx_test_epi_sculpt_world_catalog PRIVATE
            MGFX_EPI_SCULPT_PRESET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/presets")
        add_test(NAME EpiSculptWorldCatalog COMMAND mgfx_test_epi_sculpt_world_catalog)

        add_executable(mgfx_test_epi_sculpt_world_navigator
            tests/test_epi_sculpt_world_navigator.cpp)
        target_link_libraries(mgfx_test_epi_sculpt_world_navigator
            PRIVATE mgfx_epi_sculpt_render_bridge)
        target_compile_definitions(mgfx_test_epi_sculpt_world_navigator PRIVATE
            EPIC_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/..")
        add_test(NAME EpiSculptWorldNavigator COMMAND mgfx_test_epi_sculpt_world_navigator)

        add_executable(mgfx_test_experiment_woodland_layout
            tests/test_experiment_woodland_layout.cpp)
        add_test(NAME ExperimentWoodlandLayout COMMAND mgfx_test_experiment_woodland_layout)

        add_executable(mgfx_test_experiment_sprinkler_observer
            tests/test_experiment_sprinkler_observer.cpp)
        target_link_libraries(mgfx_test_experiment_sprinkler_observer
            PRIVATE mgfx_epi_sculpt_render_bridge)
        add_test(NAME ExperimentSprinklerObserver COMMAND mgfx_test_experiment_sprinkler_observer)

        add_executable(mgfx_test_experiment_sprinkler_diagnostics
            tests/test_experiment_sprinkler_diagnostics.cpp)
        target_link_libraries(mgfx_test_experiment_sprinkler_diagnostics
            PRIVATE mgfx_epi_sculpt_render_bridge)
        add_test(NAME ExperimentSprinklerDiagnostics COMMAND mgfx_test_experiment_sprinkler_diagnostics)

        add_executable(mgfx_test_experiment_sprinkler_scenario
            tests/test_experiment_sprinkler_scenario.cpp)
        target_link_libraries(mgfx_test_experiment_sprinkler_scenario
            PRIVATE mgfx_epi_sculpt_program)
        add_test(NAME ExperimentSprinklerScenario COMMAND mgfx_test_experiment_sprinkler_scenario)

        add_executable(mgfx_test_experiment_capture_provenance
            tests/test_experiment_capture_provenance.cpp)
        target_link_libraries(mgfx_test_experiment_capture_provenance
            PRIVATE mgfx_epi_sculpt_render_bridge)
        add_test(NAME ExperimentCaptureProvenance COMMAND mgfx_test_experiment_capture_provenance)

        find_package(Threads REQUIRED)
        add_executable(mgfx_test_experiment_capture_provenance_sidecar
            tests/test_experiment_capture_provenance_sidecar.cpp)
        target_link_libraries(mgfx_test_experiment_capture_provenance_sidecar
            PRIVATE mgfx_epi_sculpt_render_bridge Threads::Threads)
        add_test(NAME ExperimentCaptureProvenanceSidecar
            COMMAND mgfx_test_experiment_capture_provenance_sidecar)

        add_executable(mgfx_test_epi_sculpt_preset_library_and_cadence tests/test_epi_sculpt_preset_library_and_cadence.cpp)
        target_link_libraries(mgfx_test_epi_sculpt_preset_library_and_cadence PRIVATE mgfx_epi_sculpt_program epi_sculpt_morph)
        add_test(NAME EpiSculpturePresetLibraryAndCadence COMMAND mgfx_test_epi_sculpt_preset_library_and_cadence)

        add_executable(mgfx_test_epi_sculpt_instance_pruning
            tests/test_epi_sculpt_instance_pruning.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_instance_pruning PRIVATE
            mgfx_epi_sculpt_render_bridge
            mgfx_vk
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME EpiSculptureInstancePruning
            COMMAND mgfx_test_epi_sculpt_instance_pruning
        )

        add_executable(mgfx_test_epi_sculpt_lod
            tests/test_epi_sculpt_lod.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_lod PRIVATE
            mgfx_epi_sculpt_render_bridge
            mgfx_vk
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME EpiSculptLOD
            COMMAND mgfx_test_epi_sculpt_lod
        )

        add_executable(mgfx_test_epi_sculpt_velocity
            tests/test_epi_sculpt_velocity.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_velocity PRIVATE
            mgfx_epi_sculpt_render_bridge
            mgfx_vk
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME EpiSculptVelocity
            COMMAND mgfx_test_epi_sculpt_velocity
        )

        add_executable(mgfx_test_camera_taa_jitter
            tests/test_camera_taa_jitter.cpp
            ../3dEpiSculpTMorph/SculpturePresentationDirector.cpp
            ../3dEpiSculpTMorph/ImplicitSequenceExporter.cpp
            ../3dEpiSculpTMorph/ImplicitFrameProducer.cpp
            ../3dEpiSculpTMorph/ImplicitExternalImageTransport.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_camera_taa_jitter PRIVATE
            mgfx_epi_sculpt_render_bridge
            mgfx_vk
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME CameraTaaJitter
            COMMAND mgfx_test_camera_taa_jitter
        )

        add_executable(mgfx_test_epi_sculpt_octonion
            tests/test_epi_sculpt_octonion.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_octonion PRIVATE
            mgfx_epi_sculpt_render_bridge
            mgfx_vk
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME EpiSculptOctonion
            COMMAND mgfx_test_epi_sculpt_octonion
        )

        add_executable(mgfx_test_epi_sculpt_modulation_engine
            tests/test_epi_sculpt_modulation_engine.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_modulation_engine PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME EpiSculptModulationEngine
            COMMAND mgfx_test_epi_sculpt_modulation_engine
        )

        add_executable(mgfx_test_turing_reaction_diffusion
            tests/test_turing_reaction_diffusion.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_turing_reaction_diffusion PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME TuringReactionDiffusion
            COMMAND mgfx_test_turing_reaction_diffusion
        )

        add_executable(mgfx_test_thin_film_iridescence
            tests/test_thin_film_iridescence.cpp
            ../3dEpiSculpTMorph/SculpturePresentationDirector.cpp
            ../3dEpiSculpTMorph/ImplicitSequenceExporter.cpp
            ../3dEpiSculpTMorph/ImplicitFrameProducer.cpp
            ../3dEpiSculpTMorph/ImplicitExternalImageTransport.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_thin_film_iridescence PRIVATE
            mgfx_vk
            mgfx_epi_sculpt_render_bridge
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME ThinFilmIridescence
            COMMAND mgfx_test_thin_film_iridescence
        )

        add_executable(mgfx_test_spatial_lbvh
            tests/test_spatial_lbvh.cpp
        )
        target_link_libraries(mgfx_test_spatial_lbvh PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME SpatialLBVH
            COMMAND mgfx_test_spatial_lbvh
        )

        add_executable(mgfx_test_knot_homotopy
            tests/test_knot_homotopy.cpp
        )
        target_link_libraries(mgfx_test_knot_homotopy PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME KnotHomotopy
            COMMAND mgfx_test_knot_homotopy
        )

        add_executable(mgfx_test_chromatic_dispersion
            tests/test_chromatic_dispersion.cpp
        )
        target_link_libraries(mgfx_test_chromatic_dispersion PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME ChromaticDispersion
            COMMAND mgfx_test_chromatic_dispersion
        )

        add_executable(mgfx_test_sculpture_pipeline_invariants
            tests/test_sculpture_pipeline_invariants.cpp
        )
        target_link_libraries(mgfx_test_sculpture_pipeline_invariants PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME SculpturePipelineInvariants
            COMMAND mgfx_test_sculpture_pipeline_invariants
        )

        add_executable(mgfx_test_twistor_spacetime
            tests/test_twistor_spacetime.cpp
        )
        target_link_libraries(mgfx_test_twistor_spacetime PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME TwistorSpacetime
            COMMAND mgfx_test_twistor_spacetime
        )

        add_executable(mgfx_test_volumetric_atmosphere
            tests/test_volumetric_atmosphere.cpp
        )
        target_link_libraries(mgfx_test_volumetric_atmosphere PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME VolumetricAtmosphere
            COMMAND mgfx_test_volumetric_atmosphere
        )

        add_executable(mgfx_test_procedural_world_pass_payload
            tests/test_procedural_world_pass_payload.cpp
        )
        target_link_libraries(mgfx_test_procedural_world_pass_payload PRIVATE
            mgfx_vk
            mgfx_epi_sculpt_render_bridge
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME ProceduralWorldPassPayload
            COMMAND mgfx_test_procedural_world_pass_payload
        )

        add_executable(mgfx_test_camera_audio_sync_flow
            tests/test_camera_audio_sync_flow.cpp
            ../3dEpiSculpTMorph/SculpturePresentationDirector.cpp
            ../3dEpiSculpTMorph/ImplicitSequenceExporter.cpp
            ../3dEpiSculpTMorph/ImplicitFrameProducer.cpp
            ../3dEpiSculpTMorph/ImplicitExternalImageTransport.cpp
        )
        target_link_libraries(mgfx_test_camera_audio_sync_flow PRIVATE
            mgfx_vk
            mgfx_epi_sculpt_render_bridge
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME CameraAudioSyncFlow
            COMMAND mgfx_test_camera_audio_sync_flow
        )

        add_executable(mgfx_test_quaternion_hypercomplex
            tests/test_quaternion_hypercomplex.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_quaternion_hypercomplex PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME QuaternionHypercomplex
            COMMAND mgfx_test_quaternion_hypercomplex
        )

        add_executable(mgfx_test_hyperbolic_poincare
            tests/test_hyperbolic_poincare.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_hyperbolic_poincare PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME HyperbolicPoincare
            COMMAND mgfx_test_hyperbolic_poincare
        )

        add_executable(mgfx_test_volumetric_inscattering
            tests/test_volumetric_inscattering.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_volumetric_inscattering PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME VolumetricInscattering
            COMMAND mgfx_test_volumetric_inscattering
        )

        add_executable(mgfx_test_multirate_staging
            tests/test_multirate_staging.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_multirate_staging PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME MultirateStaging
            COMMAND mgfx_test_multirate_staging
        )

        add_executable(mgfx_test_calabi_yau_knot
            tests/test_calabi_yau_knot.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_calabi_yau_knot PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME CalabiYauKnot
            COMMAND mgfx_test_calabi_yau_knot
        )

        add_executable(mgfx_test_kinetic_flow_advection
            tests/test_kinetic_flow_advection.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_kinetic_flow_advection PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME KineticFlowAdvection
            COMMAND mgfx_test_kinetic_flow_advection
        )

        add_executable(mgfx_test_topological_homotopy
            tests/test_topological_homotopy.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_topological_homotopy PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME TopologicalHomotopy
            COMMAND mgfx_test_topological_homotopy
        )

        add_executable(mgfx_test_chladni_cymatics
            tests/test_chladni_cymatics.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_chladni_cymatics PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME ChladniCymatics
            COMMAND mgfx_test_chladni_cymatics
        )

        add_executable(mgfx_test_clifford_hopf_fibration
            tests/test_clifford_hopf_fibration.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_clifford_hopf_fibration PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME CliffordHopfFibration
            COMMAND mgfx_test_clifford_hopf_fibration
        )

        add_executable(mgfx_test_chaos_attractor
            tests/test_chaos_attractor.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_chaos_attractor PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME ChaosAttractor
            COMMAND mgfx_test_chaos_attractor
        )

        add_executable(mgfx_test_epi_sculpt_isosurface
            tests/test_epi_sculpt_isosurface.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_isosurface PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME EpiSculptIsosurface
            COMMAND mgfx_test_epi_sculpt_isosurface
        )

        add_executable(mgfx_test_epi_sculpt_geometry_export
            tests/test_epi_sculpt_geometry_export.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_geometry_export PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME EpiSculptGeometryExport
            COMMAND mgfx_test_epi_sculpt_geometry_export
        )

        add_executable(mgfx_test_epi_sculpt_pipeline
            tests/test_epi_sculpt_pipeline.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_pipeline PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME EpiSculptPipeline
            COMMAND mgfx_test_epi_sculpt_pipeline
        )

        add_executable(mgfx_test_epi_sculpt_4d_foliation
            tests/test_epi_sculpt_4d_foliation.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_4d_foliation PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME EpiSculpt4DFoliation
            COMMAND mgfx_test_epi_sculpt_4d_foliation
        )

        add_executable(mgfx_test_epi_sculpt_stereo_vr_foliation
            tests/test_epi_sculpt_stereo_vr_foliation.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_stereo_vr_foliation PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME EpiSculptStereoVrFoliation
            COMMAND mgfx_test_epi_sculpt_stereo_vr_foliation
        )

        add_executable(mgfx_test_epi_sculpt_spatial_gesture
            tests/test_epi_sculpt_spatial_gesture.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_spatial_gesture PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME EpiSculptSpatialGesture
            COMMAND mgfx_test_epi_sculpt_spatial_gesture
        )

        add_executable(mgfx_test_epi_sculpt_spatial_sonifier
            tests/test_epi_sculpt_spatial_sonifier.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_spatial_sonifier PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME EpiSculptSpatialSonifier
            COMMAND mgfx_test_epi_sculpt_spatial_sonifier
        )

        add_executable(mgfx_test_epi_sculpt_interop_capability
            tests/test_epi_sculpt_interop_capability.cpp
            ../3dEpiSculpTMorph/SculptureFrameProducer.cpp
        )
        target_include_directories(mgfx_test_epi_sculpt_interop_capability PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph"
        )
        target_link_libraries(mgfx_test_epi_sculpt_interop_capability
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME EpiSculptureInteropCapability
            COMMAND mgfx_test_epi_sculpt_interop_capability
        )

        add_executable(mgfx_test_sculpture_temporal_feedback
            tests/test_sculpture_temporal_feedback.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_sculpture_temporal_feedback PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME SculptureTemporalFeedback
            COMMAND mgfx_test_sculpture_temporal_feedback
        )

        add_executable(mgfx_test_sculpture_mode_bridge
            tests/test_sculpture_mode_bridge.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_sculpture_mode_bridge PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME SculptureModeBridge
            COMMAND mgfx_test_sculpture_mode_bridge
        )

        add_executable(mgfx_test_sculpture_auto_director
            tests/test_sculpture_auto_director.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_sculpture_auto_director PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME SculptureAutoDirector
            COMMAND mgfx_test_sculpture_auto_director
        )

        add_executable(mgfx_test_epi_sculpt_shader_synthesizer
            tests/test_epi_sculpt_shader_synthesizer.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_shader_synthesizer PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME SculptureShaderSynthesizer
            COMMAND mgfx_test_epi_sculpt_shader_synthesizer
        )

        add_executable(mgfx_test_sculpture_gpu_abi_layout
            tests/test_sculpture_gpu_abi_layout.cpp
        )
        target_link_libraries(mgfx_test_sculpture_gpu_abi_layout PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME SculptureGpuAbiLayout
            COMMAND mgfx_test_sculpture_gpu_abi_layout
        )

# disabled test

        add_executable(mgfx_test_implicit_delivery_ring
            tests/test_implicit_delivery_ring.cpp
        )
        target_include_directories(mgfx_test_implicit_delivery_ring PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph"
        )
        target_link_libraries(mgfx_test_implicit_delivery_ring PRIVATE
            mgfx_core
        )
        add_test(NAME ImplicitDeliveryRing
            COMMAND mgfx_test_implicit_delivery_ring
        )

        # Camera-independent canonical feedback is a single completed field
        # shared by all presentation views. This target stays host-only so the
        # contract is testable without OpenCL/Vulkan hardware.
        add_executable(mgfx_test_canonical_feedback_delivery_contract
            tests/test_canonical_feedback_delivery_contract.cpp
        )
        target_link_libraries(mgfx_test_canonical_feedback_delivery_contract PRIVATE glm)
        add_test(NAME CanonicalFeedbackDeliveryContract
            COMMAND mgfx_test_canonical_feedback_delivery_contract
        )

        # This pure state-machine test guards the OpenCL/Vulkan handoff order
        # and stale-ticket quarantine rules without requiring either device.
        add_executable(mgfx_test_canonical_external_slot_ownership
            tests/test_canonical_external_slot_ownership.cpp
        )
        add_test(NAME CanonicalExternalSlotOwnership
            COMMAND mgfx_test_canonical_external_slot_ownership
        )

        # Real Buffer implementation with a device-free Context/Vulkan fixture.
        # Discard unrelated uploadStaged sections; no renderer or driver link.
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
            add_executable(mgfx_test_buffer_ownership
                tests/test_buffer_ownership.cpp src/vk/Buffer.cpp)
            target_include_directories(mgfx_test_buffer_ownership BEFORE PRIVATE
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/buffer_fixture"
                "${CMAKE_CURRENT_SOURCE_DIR}/include" ${Vulkan_INCLUDE_DIRS})
            target_compile_features(mgfx_test_buffer_ownership PRIVATE cxx_std_20)
            target_compile_options(mgfx_test_buffer_ownership PRIVATE -ffunction-sections -fdata-sections)
            target_link_options(mgfx_test_buffer_ownership PRIVATE -Wl,--gc-sections)
            add_test(NAME BufferOwnership COMMAND mgfx_test_buffer_ownership)
            add_executable(mgfx_test_sculpture_application_capture_exit
                tests/test_sculpture_application_capture_exit.cpp)
            target_include_directories(mgfx_test_sculpture_application_capture_exit PRIVATE
                "${CMAKE_CURRENT_SOURCE_DIR}/include"
                "${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph" ${Vulkan_INCLUDE_DIRS})
            target_compile_features(mgfx_test_sculpture_application_capture_exit PRIVATE cxx_std_20)
            add_test(NAME SculptureApplicationCaptureExit COMMAND mgfx_test_sculpture_application_capture_exit)
        endif()

        # Production callback lifecycle only: no Vulkan device or renderer link.
        add_executable(mgfx_test_sculpture_kernel_source_watch tests/test_sculpture_kernel_source_watch.cpp)
        target_compile_features(mgfx_test_sculpture_kernel_source_watch PRIVATE cxx_std_20)
        add_test(NAME SculptureKernelSourceWatch COMMAND mgfx_test_sculpture_kernel_source_watch)

        add_executable(mgfx_test_sculpture_kernel_assembler
            tests/test_sculpture_kernel_assembler.cpp
            ../3dEpiSculpTMorph/SculptureKernelAssembler.cpp
            ../3dEpiSculpTMorph/SculptureKernelSpecializer.cpp
            ../3dEpiSculpTMorph/SculptureFractalCatalog.cpp)
        target_include_directories(mgfx_test_sculpture_kernel_assembler PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/../include")
        target_compile_features(mgfx_test_sculpture_kernel_assembler PRIVATE cxx_std_20)
        add_test(NAME SculptureKernelAssembler COMMAND mgfx_test_sculpture_kernel_assembler
            "${CMAKE_CURRENT_SOURCE_DIR}/../examples/sculpture-components"
            "${CMAKE_CURRENT_BINARY_DIR}/test-spiral-lens.cl")

        find_package(Threads REQUIRED)
        add_executable(mgfx_test_sculpture_sequence_destination tests/test_sculpture_sequence_destination.cpp
            ../3dEpiSculpTMorph/stb_image_write.cpp)
        target_include_directories(mgfx_test_sculpture_sequence_destination PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/../include" ${Vulkan_INCLUDE_DIRS})
        target_compile_features(mgfx_test_sculpture_sequence_destination PRIVATE cxx_std_20)
        target_link_libraries(mgfx_test_sculpture_sequence_destination PRIVATE Threads::Threads)
        add_test(NAME SculptureSequenceDestination COMMAND mgfx_test_sculpture_sequence_destination
            "${CMAKE_CURRENT_BINARY_DIR}/test-sequence-destination")

        add_executable(mgfx_test_sculpture_capture_pixels tests/test_sculpture_capture_pixels.cpp
            ../3dEpiSculpTMorph/stb_image_write.cpp)
        target_include_directories(mgfx_test_sculpture_capture_pixels PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/../include" ${Vulkan_INCLUDE_DIRS})
        target_compile_features(mgfx_test_sculpture_capture_pixels PRIVATE cxx_std_20)
        add_test(NAME SculptureCapturePixels COMMAND mgfx_test_sculpture_capture_pixels
            "${CMAKE_CURRENT_BINARY_DIR}/test-capture-pixels")

        add_executable(mgfx_test_sculpture_capture_camera tests/test_sculpture_capture_camera.cpp)
        target_include_directories(mgfx_test_sculpture_capture_camera PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/../include" ${Vulkan_INCLUDE_DIRS})
        target_link_libraries(mgfx_test_sculpture_capture_camera PRIVATE glm::glm)
        target_compile_features(mgfx_test_sculpture_capture_camera PRIVATE cxx_std_20)
        add_test(NAME SculptureCaptureCamera COMMAND mgfx_test_sculpture_capture_camera)

        add_executable(mgfx_test_sculpture_capture_admission tests/test_sculpture_capture_admission.cpp)
        target_include_directories(mgfx_test_sculpture_capture_admission PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/../include" ${Vulkan_INCLUDE_DIRS})
        target_compile_features(mgfx_test_sculpture_capture_admission PRIVATE cxx_std_20)
        add_test(NAME SculptureCaptureAdmission COMMAND mgfx_test_sculpture_capture_admission)

        add_executable(mgfx_test_capture_lifecycle tests/test_capture_lifecycle.cpp)
        target_include_directories(mgfx_test_capture_lifecycle PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include" ${Vulkan_INCLUDE_DIRS})
        add_test(NAME CaptureLifecycle COMMAND mgfx_test_capture_lifecycle)

        # Actual cache implementation + OpenCL call doubles; discard unrelated
        # prewarmer sections so this Linux-focused target needs no GPU/runtime.
        if(OpenCL_FOUND AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
            find_package(Threads REQUIRED)
            find_program(MGFX_COLOR_PROBE_CLANG clang)
            if(MGFX_COLOR_PROBE_CLANG)
                set(countercurrent_object "${CMAKE_CURRENT_BINARY_DIR}/sculpture_countercurrent.o")
                add_custom_command(OUTPUT "${countercurrent_object}"
                    COMMAND "${MGFX_COLOR_PROBE_CLANG}" -x cl -cl-std=CL1.2
                        -cl-fast-relaxed-math -O2 -c
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sculpture_countercurrent.cl"
                        -o "${countercurrent_object}"
                    DEPENDS tests/test_sculpture_countercurrent.cl
                        ../examples/sculpture-countercurrent/inner/identity.cl VERBATIM)
                set_source_files_properties("${countercurrent_object}" PROPERTIES GENERATED TRUE EXTERNAL_OBJECT TRUE)
                add_executable(mgfx_test_sculpture_countercurrent tests/test_sculpture_countercurrent.cpp "${countercurrent_object}")
                target_compile_features(mgfx_test_sculpture_countercurrent PRIVATE cxx_std_20)
                add_test(NAME SculptureCountercurrent COMMAND mgfx_test_sculpture_countercurrent)

                set(color_finite_object "${CMAKE_CURRENT_BINARY_DIR}/sculpture_color_finite.o")
                add_custom_command(OUTPUT "${color_finite_object}"
                    COMMAND "${MGFX_COLOR_PROBE_CLANG}" -x cl -cl-std=CL1.2 -O2
                        "-I${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/kernels"
                        -c "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sculpture_color_finite.cl"
                        -o "${color_finite_object}"
                    DEPENDS tests/test_sculpture_color_finite.cl
                        ../3dEpiSculpTMorph/kernels/EpiColorFinite.clh VERBATIM)
                set_source_files_properties("${color_finite_object}" PROPERTIES GENERATED TRUE EXTERNAL_OBJECT TRUE)
                add_executable(mgfx_test_sculpture_color_finite tests/test_sculpture_color_finite.cpp "${color_finite_object}")
                target_compile_features(mgfx_test_sculpture_color_finite PRIVATE cxx_std_20)
                add_test(NAME SculptureColorFinite COMMAND mgfx_test_sculpture_color_finite)
            endif()

            add_executable(mgfx_test_sculpture_opencl_hotswap tests/test_sculpture_opencl_hotswap.cpp)
            target_include_directories(mgfx_test_sculpture_opencl_hotswap PRIVATE ${OpenCL_INCLUDE_DIRS})
            target_compile_features(mgfx_test_sculpture_opencl_hotswap PRIVATE cxx_std_20)
            target_link_libraries(mgfx_test_sculpture_opencl_hotswap PRIVATE Threads::Threads)
            add_test(NAME SculptureOpenClHotSwap COMMAND mgfx_test_sculpture_opencl_hotswap)

            add_executable(mgfx_test_opencl_cache_transactions
                tests/test_opencl_cache_transactions.cpp
                ../3dEpiSculpTMorph/SculptureProgramBinaryCache.cpp
                ../3dEpiSculpTMorph/SculptureKernelAssembler.cpp
                ../3dEpiSculpTMorph/SculptureKernelSpecializer.cpp
                ../3dEpiSculpTMorph/SculptureFractalCatalog.cpp)
            target_include_directories(mgfx_test_opencl_cache_transactions PRIVATE
                "${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph"
                "${CMAKE_CURRENT_SOURCE_DIR}/../include" ${OpenCL_INCLUDE_DIRS})
            target_compile_definitions(mgfx_test_opencl_cache_transactions PRIVATE EPI_SCULPT_HAS_OPENCL=1)
            target_compile_features(mgfx_test_opencl_cache_transactions PRIVATE cxx_std_23)
            target_compile_options(mgfx_test_opencl_cache_transactions PRIVATE -ffunction-sections -fdata-sections)
            target_link_options(mgfx_test_opencl_cache_transactions PRIVATE -Wl,--gc-sections)
            target_link_libraries(mgfx_test_opencl_cache_transactions PRIVATE Threads::Threads)
            add_test(NAME OpenClCacheTransactions COMMAND mgfx_test_opencl_cache_transactions
                "${CMAKE_CURRENT_BINARY_DIR}/test-cache-transactions")
        endif()

        add_executable(mgfx_test_capture_eligibility tests/test_capture_eligibility.cpp)
        target_include_directories(mgfx_test_capture_eligibility PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include" ${Vulkan_INCLUDE_DIRS})
        add_test(NAME CaptureEligibility COMMAND mgfx_test_capture_eligibility)

        add_executable(mgfx_test_capture_shutdown tests/test_capture_shutdown.cpp
            ../3dEpiSculpTMorph/stb_image_write.cpp)
        target_include_directories(mgfx_test_capture_shutdown PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph" ${Vulkan_INCLUDE_DIRS})
        add_test(NAME CaptureShutdown COMMAND mgfx_test_capture_shutdown
            "${CMAKE_CURRENT_BINARY_DIR}/test-captures/shutdown")

        add_executable(mgfx_test_dielectric_capture_controller
            tests/test_dielectric_capture_controller.cpp ../3dEpiSculpTMorph/stb_image_write.cpp)
        target_include_directories(mgfx_test_dielectric_capture_controller PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph" ${Vulkan_INCLUDE_DIRS})
        add_test(NAME DielectricCaptureController COMMAND mgfx_test_dielectric_capture_controller
            "${CMAKE_CURRENT_BINARY_DIR}/test-captures/controller")

        add_executable(mgfx_test_dielectric_capture
            tests/test_dielectric_capture.cpp
            ../3dEpiSculpTMorph/SculptureGpuAbi.cpp
            ../3dEpiSculpTMorph/stb_image_write.cpp
        )
        target_include_directories(mgfx_test_dielectric_capture PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph"
        )
        add_test(NAME DielectricCapture
            COMMAND mgfx_test_dielectric_capture "${CMAKE_CURRENT_BINARY_DIR}/test-captures/dielectric"
        )

        add_executable(mgfx_test_implicit_frame_request
            tests/test_implicit_frame_request.cpp
            ../3dEpiSculpTMorph/SculptureGpuAbi.cpp
        )
        target_include_directories(mgfx_test_implicit_frame_request PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph")
        add_test(NAME ImplicitFrameRequest COMMAND mgfx_test_implicit_frame_request)

        if(TARGET nlohmann_json::nlohmann_json)
            add_executable(mgfx_test_dielectric_replay
                tests/test_dielectric_replay.cpp
                ../3dEpiSculpTMorph/SculptureGpuAbi.cpp)
            target_include_directories(mgfx_test_dielectric_replay PRIVATE
                "${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph")
            target_link_libraries(mgfx_test_dielectric_replay PRIVATE nlohmann_json::nlohmann_json)
            add_test(NAME DielectricReplay COMMAND mgfx_test_dielectric_replay
                "${CMAKE_CURRENT_BINARY_DIR}/dielectric-replay-test.json")
        endif()

        # Native-result injection and replacement gating; no GPU or renderer link.
        add_executable(mgfx_test_implicit_retirement_gate
            tests/test_implicit_retirement_gate.cpp
        )
        target_include_directories(mgfx_test_implicit_retirement_gate PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph"
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            ${Vulkan_INCLUDE_DIRS}
        )
        add_test(NAME ImplicitRetirementGate
            COMMAND mgfx_test_implicit_retirement_gate
        )

        # Device-free observation policy and real request packing only.
        add_executable(mgfx_test_implicit_observation_cadence
            tests/test_implicit_observation_cadence.cpp
            ../3dEpiSculpTMorph/SculptureGpuAbi.cpp
        )
        target_include_directories(mgfx_test_implicit_observation_cadence PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph"
        )
        add_test(NAME ImplicitObservationCadence
            COMMAND mgfx_test_implicit_observation_cadence
        )

        add_executable(mgfx_test_implicit_quality_policy
            tests/test_implicit_quality_policy.cpp
        )
        target_include_directories(mgfx_test_implicit_quality_policy PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph"
        )
        add_test(NAME ImplicitQualityPolicy
            COMMAND mgfx_test_implicit_quality_policy
        )

        if(OpenCL_FOUND)
            add_executable(mgfx_test_implicit_async_opencl
                tests/test_implicit_async_opencl.cpp
                ../3dEpiSculpTMorph/ImplicitFrameProducer.cpp
            )
            target_link_libraries(mgfx_test_implicit_async_opencl PRIVATE
                mgfx_epi_sculpt_program
                OpenCL::OpenCL
            )
            target_compile_definitions(mgfx_test_implicit_async_opencl PRIVATE
                MGFX_EPI_SCULPT_RAYMARCH_KERNEL_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/kernels/SculptureRaymarch.cl"
            )
            add_test(NAME ImplicitAsyncOpenCl
                COMMAND mgfx_test_implicit_async_opencl
            )
            set_tests_properties(ImplicitAsyncOpenCl PROPERTIES
                SKIP_RETURN_CODE 77
            )
        endif()

        add_executable(mgfx_test_sculpture_lod_governor
            tests/test_sculpture_lod_governor.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_sculpture_lod_governor PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME SculptureLodGovernor
            COMMAND mgfx_test_sculpture_lod_governor
        )

        add_executable(mgfx_test_sculpture_gesture_filter
            tests/test_sculpture_gesture_filter.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_sculpture_gesture_filter PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME SculptureGestureFilter
            COMMAND mgfx_test_sculpture_gesture_filter
        )

        add_executable(mgfx_test_sculpture_volumetric_atmosphere
            tests/test_sculpture_volumetric_atmosphere.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_sculpture_volumetric_atmosphere PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME SculptureVolumetricAtmosphere
            COMMAND mgfx_test_sculpture_volumetric_atmosphere
        )

        add_executable(mgfx_test_sculpture_telemetry
            tests/test_sculpture_telemetry.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_sculpture_telemetry PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME SculptureTelemetry
            COMMAND mgfx_test_sculpture_telemetry
        )

        add_executable(mgfx_test_hyperbolic_honeycomb
            tests/test_hyperbolic_honeycomb.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_hyperbolic_honeycomb PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME HyperbolicHoneycomb
            COMMAND mgfx_test_hyperbolic_honeycomb
        )

        add_executable(mgfx_test_multirate_engine
            tests/test_multirate_engine.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_multirate_engine PRIVATE
            mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME MultirateEngine
            COMMAND mgfx_test_multirate_engine
        )

        add_executable(mgfx_test_epi_sculpt_producer
            tests/test_epi_sculpt_producer.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_producer
            PRIVATE epi_sculpt_morph
        )
        target_compile_definitions(mgfx_test_epi_sculpt_producer PRIVATE
            MGFX_EPI_SCULPT_KERNEL_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/kernels/SculptureGenerate.cl"
        )
        add_test(NAME EpiSculptureProducer
            COMMAND mgfx_test_epi_sculpt_producer
        )

        add_executable(mgfx_test_audio_reactive
            tests/test_audio_reactive.cpp
        )
        target_link_libraries(mgfx_test_audio_reactive
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME AudioReactiveMultiBand
            COMMAND mgfx_test_audio_reactive
        )

        add_executable(mgfx_test_epi_sculpt_sequencer
            tests/test_epi_sculpt_sequencer.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_sequencer
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME EpiSculptureSequencer
            COMMAND mgfx_test_epi_sculpt_sequencer
        )

        add_executable(mgfx_test_epi_sculpt_4d
            tests/test_epi_sculpt_4d.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_4d
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME EpiSculpture4D
            COMMAND mgfx_test_epi_sculpt_4d
        )

        add_executable(mgfx_test_epi_sculpt_stage_mask
            tests/test_epi_sculpt_stage_mask.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_stage_mask
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME EpiSculptureStageMask
            COMMAND mgfx_test_epi_sculpt_stage_mask
        )

        add_executable(mgfx_test_epi_sculpt_mutation
            tests/test_epi_sculpt_mutation.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_mutation
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME EpiSculptureMutation
            COMMAND mgfx_test_epi_sculpt_mutation
        )

        add_executable(mgfx_test_sculpture_ribbon_braider
            tests/test_sculpture_ribbon_braider.cpp
        )
        target_link_libraries(mgfx_test_sculpture_ribbon_braider
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME SculptureRibbonBraider
            COMMAND mgfx_test_sculpture_ribbon_braider
        )

        add_executable(mgfx_test_sculpture_live_capture_controller
            tests/test_sculpture_live_capture_controller.cpp
        )
        target_link_libraries(mgfx_test_sculpture_live_capture_controller
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME SculptureLiveCaptureController
            COMMAND mgfx_test_sculpture_live_capture_controller
        )

        add_executable(mgfx_test_sculpture_live_controls
            tests/test_sculpture_live_controls.cpp
        )
        target_link_libraries(mgfx_test_sculpture_live_controls
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME SculptureLiveControls
            COMMAND mgfx_test_sculpture_live_controls
        )

        add_executable(mgfx_test_sculpture_staging_ring
            tests/test_sculpture_staging_ring.cpp
        )
        target_link_libraries(mgfx_test_sculpture_staging_ring
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME SculptureStagingRing
            COMMAND mgfx_test_sculpture_staging_ring
        )

        add_executable(mgfx_test_epi_sculpt_morph_easing
            tests/test_epi_sculpt_morph_easing.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_morph_easing
            PRIVATE mgfx_epi_sculpt_program epi_sculpt_morph
        )
        add_test(NAME EpiSculptureMorphEasing
            COMMAND mgfx_test_epi_sculpt_morph_easing
        )

        add_executable(mgfx_test_epi_sculpt_osc
            tests/test_epi_sculpt_osc.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_osc
            PRIVATE mgfx_epi_sculpt_program epiC::midi
        )
        add_test(NAME EpiSculptureOsc
            COMMAND mgfx_test_epi_sculpt_osc
        )

        add_executable(mgfx_test_epi_sculpt_snapshot_persistence tests/test_epi_sculpt_snapshot_persistence.cpp)
        target_link_libraries(mgfx_test_epi_sculpt_snapshot_persistence
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME EpiSculptureSnapshotPersistence
            COMMAND mgfx_test_epi_sculpt_snapshot_persistence
        )

        add_executable(mgfx_test_epi_sculpt_volumetric_field
            tests/test_epi_sculpt_volumetric_field.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_volumetric_field
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME EpiSculptureVolumetricField
            COMMAND mgfx_test_epi_sculpt_volumetric_field
        )

        add_executable(mgfx_test_experiment_mist_volume_texture_abi
            tests/test_experiment_mist_volume_texture_abi.cpp
        )
        target_link_libraries(mgfx_test_experiment_mist_volume_texture_abi
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME ExperimentMistVolumeTextureAbi
            COMMAND mgfx_test_experiment_mist_volume_texture_abi
        )

        add_executable(mgfx_test_epi_sculpt_raymarcher
            tests/test_epi_sculpt_raymarcher.cpp
        )
        target_link_libraries(mgfx_test_epi_sculpt_raymarcher
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME EpiSculptureRaymarcher
            COMMAND mgfx_test_epi_sculpt_raymarcher
        )

        add_executable(mgfx_test_sculpture_external_slot_ownership
        tests/test_sculpture_external_slot_ownership.cpp)
    target_link_libraries(mgfx_test_sculpture_external_slot_ownership
        PRIVATE
        mGFX::core)
    add_test(NAME SculptureExternalSlotOwnership
        COMMAND mgfx_test_sculpture_external_slot_ownership)

    add_executable(mgfx_test_hyperbolic_exponential_homotopy
            tests/test_hyperbolic_exponential_homotopy.cpp
        )
        target_link_libraries(mgfx_test_hyperbolic_exponential_homotopy
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME HyperbolicExponentialHomotopy
            COMMAND mgfx_test_hyperbolic_exponential_homotopy
        )

        add_executable(mgfx_test_learn_mode_stage_isolation
            tests/test_learn_mode_stage_isolation.cpp
        )
        target_link_libraries(mgfx_test_learn_mode_stage_isolation
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME LearnModeStageIsolation
            COMMAND mgfx_test_learn_mode_stage_isolation
        )

        add_executable(mgfx_test_sculpture_pipeline_coordinator
            tests/test_sculpture_pipeline_coordinator.cpp
        )
        target_link_libraries(mgfx_test_sculpture_pipeline_coordinator
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME SculpturePipelineCoordinator
            COMMAND mgfx_test_sculpture_pipeline_coordinator
        )

        add_executable(mgfx_test_sculpture_cadence_hotkeys
            tests/test_sculpture_cadence_hotkeys.cpp
        )
        target_link_libraries(mgfx_test_sculpture_cadence_hotkeys
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME SculptureCadenceHotkeys
            COMMAND mgfx_test_sculpture_cadence_hotkeys
        )

        add_executable(mgfx_test_higher_order_transforms
            tests/test_higher_order_transforms.cpp
        )
        target_link_libraries(mgfx_test_higher_order_transforms
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME HigherOrderTransforms
            COMMAND mgfx_test_higher_order_transforms
        )

        add_executable(mgfx_test_mathematical_invariants_and_4d_homotopy
            tests/test_mathematical_invariants_and_4d_homotopy.cpp
        )
        target_link_libraries(mgfx_test_mathematical_invariants_and_4d_homotopy
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME MathematicalInvariantsAnd4DHomotopy
            COMMAND mgfx_test_mathematical_invariants_and_4d_homotopy
        )

        add_executable(mgfx_test_sculpture_snapshot_and_live_dispatch
            tests/test_sculpture_snapshot_and_live_dispatch.cpp
        )
        target_link_libraries(mgfx_test_sculpture_snapshot_and_live_dispatch
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME SculptureSnapshotAndLiveDispatch
            COMMAND mgfx_test_sculpture_snapshot_and_live_dispatch
        )

        add_executable(mgfx_test_epimorphic_masterpieces_and_tours
            tests/test_epimorphic_masterpieces_and_tours.cpp
        )
        target_link_libraries(mgfx_test_epimorphic_masterpieces_and_tours
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME EpimorphicMasterpiecesAndTours
            COMMAND mgfx_test_epimorphic_masterpieces_and_tours
        )

        add_executable(mgfx_test_parametric_motion_orchestrator
            tests/test_parametric_motion_orchestrator.cpp
        )
        target_link_libraries(mgfx_test_parametric_motion_orchestrator
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME ParametricMotionOrchestrator
            COMMAND mgfx_test_parametric_motion_orchestrator
        )

        add_executable(mgfx_test_variable_rate_stage_engine
            tests/test_variable_rate_stage_engine.cpp
        )
        target_link_libraries(mgfx_test_variable_rate_stage_engine
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME VariableRateStageEngine
            COMMAND mgfx_test_variable_rate_stage_engine
        )

        add_executable(mgfx_test_mode_bridge_roundtrip
            tests/test_mode_bridge_roundtrip.cpp
        )
        target_link_libraries(mgfx_test_mode_bridge_roundtrip
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME ModeBridgeRoundtrip
            COMMAND mgfx_test_mode_bridge_roundtrip
        )

        add_executable(mgfx_test_audio_reactive_modulation
            tests/test_audio_reactive_modulation.cpp
        )
        target_link_libraries(mgfx_test_audio_reactive_modulation
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME AudioReactiveModulation
            COMMAND mgfx_test_audio_reactive_modulation
        )

        add_executable(mgfx_test_sculpture_god_rays_hdr
            tests/test_sculpture_god_rays_hdr.cpp
        )
        target_link_libraries(mgfx_test_sculpture_god_rays_hdr
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME SculptureGodRaysHDR
            COMMAND mgfx_test_sculpture_god_rays_hdr
        )

        add_executable(mgfx_test_pipeline_architecture
            tests/test_pipeline_architecture.cpp
        )
        target_link_libraries(mgfx_test_pipeline_architecture
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME PipelineArchitecture
            COMMAND mgfx_test_pipeline_architecture
        )

        add_executable(mgfx_test_sculpture_morph_choreographer
            tests/test_sculpture_morph_choreographer.cpp
        )
        target_link_libraries(mgfx_test_sculpture_morph_choreographer
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME SculptureMorphChoreographer
            COMMAND mgfx_test_sculpture_morph_choreographer
        )

        add_executable(mgfx_test_sculpture_morph_envelope
            tests/test_sculpture_morph_envelope.cpp
        )
        target_link_libraries(mgfx_test_sculpture_morph_envelope
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME SculptureMorphEnvelope
            COMMAND mgfx_test_sculpture_morph_envelope
        )

        add_executable(mgfx_test_sculpture_gesture_engine
            tests/test_sculpture_gesture_engine.cpp
        )
        target_link_libraries(mgfx_test_sculpture_gesture_engine
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME SculptureSpatialGestureEngine
            COMMAND mgfx_test_sculpture_gesture_engine
        )

        add_executable(mgfx_test_sculpture_lod
            tests/test_sculpture_lod.cpp
        )
        target_link_libraries(mgfx_test_sculpture_lod
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME SculptureLodEngine
            COMMAND mgfx_test_sculpture_lod
        )

        add_executable(mgfx_test_sculpture_hopf_and_modulation
            tests/test_sculpture_hopf_and_modulation.cpp
        )
        target_link_libraries(mgfx_test_sculpture_hopf_and_modulation
            PRIVATE mgfx_epi_sculpt_program
        )
        add_test(NAME SculptureHopfAndModulation
            COMMAND mgfx_test_sculpture_hopf_and_modulation
        )

        add_executable(mgfx_test_sculpture_raymarch_chamber
            tests/test_sculpture_raymarch_chamber.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_sculpture_raymarch_chamber
            PRIVATE mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME SculptureRaymarchChamber
            COMMAND mgfx_test_sculpture_raymarch_chamber
        )

        add_executable(mgfx_test_octonion_fibration
            tests/test_octonion_fibration.cpp
            ../3dEpiSculpTMorph/SculptureOctonionFibration.cpp
        ../3dEpiSculpTMorph/SculptureMacroAutomation.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_octonion_fibration
            PRIVATE mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME OctonionFibration
            COMMAND mgfx_test_octonion_fibration
        )

        add_executable(mgfx_test_audio_resonance
            tests/test_audio_resonance.cpp
            ../3dEpiSculpTMorph/SculptureAudioResonance.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_audio_resonance
            PRIVATE mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME AudioResonance
            COMMAND mgfx_test_audio_resonance
        )

        add_executable(mgfx_test_sculpture_4d_polychoron_homotopy
            tests/test_sculpture_4d_polychoron_homotopy.cpp
            ../3dEpiSculpTMorph/SculptureSerializer.cpp
        )
        target_link_libraries(mgfx_test_sculpture_4d_polychoron_homotopy
            PRIVATE mgfx_epi_sculpt_program
            mgfx_core
            glm
        )
        add_test(NAME Sculpture4DPolychoronHomotopy
            COMMAND mgfx_test_sculpture_4d_polychoron_homotopy
        )
    endif()
endif()

if(MGFX_ENABLE_PROC2B)
    # Camera/control-only contract: GLM headers, no renderer or world synthesis.
    add_executable(mgfx_test_proc2B_showcase_domain_inspection EXCLUDE_FROM_ALL
        demo/proc2B_showcase/tests/test_domain_inspection_control.cpp
    )
    # Capture values need Vulkan headers, but never a loader, device or renderer.
    # Keep backend-off CPU-only configurations independent of Vulkan discovery.
    if(TARGET Vulkan::Headers)
        add_executable(mgfx_test_proc2B_inspection_tour EXCLUDE_FROM_ALL
            demo/proc2B_showcase/tests/test_inspection_tour.cpp
        )
        target_include_directories(mgfx_test_proc2B_inspection_tour PRIVATE include)
        target_link_libraries(mgfx_test_proc2B_inspection_tour PRIVATE glm Vulkan::Headers)
    endif()
    add_executable(mgfx_test_proc2B_showcase_inspection_views EXCLUDE_FROM_ALL
        demo/proc2B_showcase/tests/test_inspection_view_control.cpp
    )
    target_include_directories(mgfx_test_proc2B_showcase_inspection_views PRIVATE include)
    target_link_libraries(mgfx_test_proc2B_showcase_inspection_views PRIVATE glm)
    add_executable(mgfx_test_proc2B_showcase_cli EXCLUDE_FROM_ALL
        demo/proc2B_showcase/tests/test_showcase_cli.cpp
    )
    target_include_directories(mgfx_test_proc2B_showcase_cli PRIVATE
        include procedural2B/include "${CMAKE_CURRENT_BINARY_DIR}/procedural2B/generated/include")
    target_link_libraries(mgfx_test_proc2B_showcase_cli PRIVATE glm)
    add_executable(mgfx_test_proc2B_showcase_frame_progress EXCLUDE_FROM_ALL
        demo/proc2B_showcase/tests/test_showcase_frame_progress.cpp
    )
    target_include_directories(mgfx_test_proc2B_showcase_frame_progress PRIVATE include)
    # Concrete cold-job policy and real futures, without renderer/world execution.
    find_package(Threads REQUIRED)
    add_executable(mgfx_test_proc2B_showcase_rebuilder EXCLUDE_FROM_ALL
        demo/proc2B_showcase/tests/test_modern_rebuilder.cpp)
    target_include_directories(mgfx_test_proc2B_showcase_rebuilder PRIVATE include procedural2B/include)
    target_link_libraries(mgfx_test_proc2B_showcase_rebuilder PRIVATE glm Threads::Threads)
    if(MGFX_BUILD_TESTS)
        set_target_properties(mgfx_test_proc2B_showcase_inspection_views mgfx_test_proc2B_showcase_cli
            mgfx_test_proc2B_showcase_domain_inspection
            mgfx_test_proc2B_showcase_frame_progress
            mgfx_test_proc2B_showcase_rebuilder
            PROPERTIES EXCLUDE_FROM_ALL FALSE)
        add_test(NAME Proc2BShowcaseInspectionViews
            COMMAND mgfx_test_proc2B_showcase_inspection_views)
        add_test(NAME Proc2BShowcaseCli COMMAND mgfx_test_proc2B_showcase_cli)
        add_test(NAME Proc2BShowcaseDomainInspection COMMAND mgfx_test_proc2B_showcase_domain_inspection)
        add_test(NAME Proc2BShowcaseFrameProgress COMMAND mgfx_test_proc2B_showcase_frame_progress)
        add_test(NAME Proc2BShowcaseRebuilder COMMAND mgfx_test_proc2B_showcase_rebuilder)
        set_tests_properties(Proc2BShowcaseInspectionViews Proc2BShowcaseCli
            Proc2BShowcaseDomainInspection
            Proc2BShowcaseFrameProgress Proc2BShowcaseRebuilder PROPERTIES TIMEOUT 30)
        if(TARGET mgfx_test_proc2B_inspection_tour)
            set_target_properties(mgfx_test_proc2B_inspection_tour PROPERTIES EXCLUDE_FROM_ALL FALSE)
            add_test(NAME Proc2BInspectionTour COMMAND mgfx_test_proc2B_inspection_tour)
            set_tests_properties(Proc2BInspectionTour PROPERTIES TIMEOUT 30)
        endif()
    endif()
endif()

if(TARGET mgfx_proc2B_surfaces)
    add_executable(mgfx_test_proc2B_showcase_pulse_control EXCLUDE_FROM_ALL
        demo/proc2B_showcase/tests/test_pulse_path_control.cpp
    )
    target_link_libraries(mgfx_test_proc2B_showcase_pulse_control PRIVATE mgfx_proc2B_surfaces)
endif()

if(NOT ANDROID AND MGFX_BUILD_BACKEND AND MGFX_ENABLE_PROC2B AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/demo/proc2B_showcase/main.cpp")
    if(MGFX_BUILD_DEMO)
        add_executable(mgfx_demo_proc2B_showcase
            demo/proc2B_showcase/main.cpp
        )
    else()
        add_executable(mgfx_demo_proc2B_showcase EXCLUDE_FROM_ALL
            demo/proc2B_showcase/main.cpp
        )
    endif()
    target_link_libraries(mgfx_demo_proc2B_showcase
        PRIVATE
            mGFX::vk
            mGFX::scene
            mGFX::procedural2B
    )
    add_dependencies(mgfx_demo_proc2B_showcase mgfx_shaders)
endif()

# Core package. Scene, backend, procedural modules and runtime shader binaries
# are not exported by this package yet, even when built in the same tree.
# ─────────────────────────────────────────────────────────────────────────────
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(TARGETS mgfx_core
    EXPORT mGFXTargets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
set(MGFX_INSTALL_CMAKEDIR "${CMAKE_INSTALL_LIBDIR}/cmake/mGFX")
configure_package_config_file(cmake/mGFXConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/mGFXConfig.cmake"
    INSTALL_DESTINATION "${MGFX_INSTALL_CMAKEDIR}")
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/mGFXConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}" COMPATIBILITY SameMajorVersion)
install(EXPORT mGFXTargets NAMESPACE mGFX::
    DESTINATION "${MGFX_INSTALL_CMAKEDIR}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/mGFXConfig.cmake"
              "${CMAKE_CURRENT_BINARY_DIR}/mGFXConfigVersion.cmake"
    DESTINATION "${MGFX_INSTALL_CMAKEDIR}")
# shaders/lib/ contains GLSL includes required at shader compile time
# (atmosphere.glsl etc.). The runtime validator throws if these are absent,
# so they must ship alongside the library. Callers point cfg.shaderSourceDir
# at the installed location.
install(DIRECTORY shaders/lib/
    DESTINATION ${CMAKE_INSTALL_DATADIR}/mgfx/shaders/lib
    FILES_MATCHING PATTERN "*.glsl"
)

# ─────────────────────────────────────────────────────────────────────────────
# Status banner
# ─────────────────────────────────────────────────────────────────────────────
message(STATUS "${MGFX_VERSION_LABEL}")
message(STATUS "  C++ standard: ${CMAKE_CXX_STANDARD}")
if(MGFX_BUILD_BACKEND)
    message(STATUS "  Vulkan:       ${Vulkan_VERSION} (${Vulkan_LIBRARY})")
    message(STATUS "  GLFW:         found")
else()
    message(STATUS "  Vulkan min:   1.3 (when backend enabled)")
endif()
message(STATUS "  Tests:        ${MGFX_BUILD_TESTS}")
message(STATUS "  Provider:     ${MGFX_DEPENDENCY_PROVIDER}")
message(STATUS "  Scene:        ${MGFX_BUILD_SCENE}")
message(STATUS "  Backend:      ${MGFX_BUILD_BACKEND}")
if(MGFX_BUILD_BACKEND)
    message(STATUS "  XR:           ${MGFX_ENABLE_XR}")
else()
    message(STATUS "  XR:           OFF (backend disabled; requested ${MGFX_ENABLE_XR})")
endif()
message(STATUS "  Procedural:   2A=${MGFX_ENABLE_PROC2A}, 2B=${MGFX_ENABLE_PROC2B}")
message(STATUS "  epiC:         ${MGFX_BUILD_EPI_INTEGRATION}")
message(STATUS "  epiC producers: OpenCL option=${MGFX_ENABLE_EPI_FEEDBACK_PRODUCER}, preset player=${MGFX_ENABLE_EPI_PRESET_PLAYER}, Vulkan=${MGFX_ENABLE_EPI_NATIVE_FEEDBACK}")
message(STATUS "  epiC presentation: option=${MGFX_ENABLE_EPI_FEEDBACK_PRESENTATION}, staged demo=${MGFX_BUILD_EPI_FEEDBACK_DEMO} (enables OpenCL producer, preset player and presentation)")
message(STATUS "  Demos:        broad=${MGFX_BUILD_DEMO}, minimal=${MGFX_BUILD_ENGINE_MINIMAL}")

if(MGFX_BUILD_TESTS)
    add_executable(mgfx_test_pixelsort_parity tests/test_postfx_pixelsort_parity.cpp)
    target_link_libraries(mgfx_test_pixelsort_parity PRIVATE mGFX::core)
    add_test(NAME PixelSortParity COMMAND mgfx_test_pixelsort_parity)
endif()

if(MGFX_BUILD_TESTS)
    add_executable(mgfx_test_ssgi_parity tests/test_postfx_ssgi_parity.cpp)
    target_link_libraries(mgfx_test_ssgi_parity PRIVATE mGFX::core)
    add_test(NAME SSGIParity COMMAND mgfx_test_ssgi_parity)

    add_executable(mgfx_test_scannervision_parity tests/test_postfx_scannervision_parity.cpp)
    target_link_libraries(mgfx_test_scannervision_parity PRIVATE mGFX::core)
    add_test(NAME ScannerVisionParity COMMAND mgfx_test_scannervision_parity)

    add_executable(mgfx_test_sscs_parity tests/test_postfx_sscs_parity.cpp)
    target_link_libraries(mgfx_test_sscs_parity PRIVATE mGFX::core)
    add_test(NAME SSCSSParity COMMAND mgfx_test_sscs_parity)

    add_executable(mgfx_test_volumetricfog_parity tests/test_postfx_volumetricfog_parity.cpp)
    target_link_libraries(mgfx_test_volumetricfog_parity PRIVATE mGFX::core)
    add_test(NAME VolumetricFogParity COMMAND mgfx_test_volumetricfog_parity)

    add_executable(mgfx_test_vrs_parity tests/test_postfx_vrs_parity.cpp)
    target_link_libraries(mgfx_test_vrs_parity PRIVATE mGFX::core)
    add_test(NAME VRSParity COMMAND mgfx_test_vrs_parity)

    add_executable(mgfx_test_sssr_parity tests/test_postfx_sssr_parity.cpp)
    target_link_libraries(mgfx_test_sssr_parity PRIVATE mGFX::core)
    add_test(NAME SSSRParity COMMAND mgfx_test_sssr_parity)

    add_executable(mgfx_test_volumetricfog_inject_parity tests/test_postfx_volumetricfog_inject_parity.cpp)
    target_link_libraries(mgfx_test_volumetricfog_inject_parity PRIVATE mGFX::core)
    add_test(NAME VolumetricFogInjectParity COMMAND mgfx_test_volumetricfog_inject_parity)

    add_executable(mgfx_test_autoexposure_parity tests/test_postfx_autoexposure_parity.cpp)
    target_link_libraries(mgfx_test_autoexposure_parity PRIVATE mGFX::core)
    add_test(NAME AutoExposureParity COMMAND mgfx_test_autoexposure_parity)

    add_executable(mgfx_test_lightcull_parity tests/test_postfx_lightcull_parity.cpp)
    target_link_libraries(mgfx_test_lightcull_parity PRIVATE mGFX::core)
    add_test(NAME LightCullParity COMMAND mgfx_test_lightcull_parity)

    # Headless regression fence for Basic/Medium/High material, shadow, IBL,
    # and cloud safety contracts. GPU capture-health is complementary and
    # lives in the consuming application's desktop tier smoke runner.
    if(MGFX_BUILD_BACKEND)
    add_executable(mgfx_test_render_visual_safety tests/test_render_visual_safety.cpp)
    target_link_libraries(mgfx_test_render_visual_safety PRIVATE mGFX::core)
    target_compile_definitions(mgfx_test_render_visual_safety PRIVATE
        MGFX_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME RenderVisualSafety COMMAND mgfx_test_render_visual_safety)

    # Exact CPU-record → Vulkan-fetch ABI checks for the canonical (112 B)
    # and compact (64 B) instance streams.  Keep this beside core mGFX so a
    # renderer consumer cannot silently inherit a stale stride contract.
    add_executable(mgfx_test_mesh_vertex_abi tests/test_mesh_vertex_abi.cpp)
    target_link_libraries(mgfx_test_mesh_vertex_abi PRIVATE mGFX::vk)
    add_test(NAME MeshVertexAbi COMMAND mgfx_test_mesh_vertex_abi)
    endif()

    add_executable(mgfx_test_taa_parity tests/test_postfx_taa_parity.cpp)
    target_link_libraries(mgfx_test_taa_parity PRIVATE mGFX::core)
    add_test(NAME TAAParity COMMAND mgfx_test_taa_parity)

    if(MGFX_BUILD_BACKEND)
    add_executable(mgfx_test_async tests/test_async.cpp)
    target_link_libraries(mgfx_test_async PRIVATE mGFX::core mgfx_vk)
    add_test(NAME AsyncSystems COMMAND mgfx_test_async)
    endif()
    set_tests_properties(MaterialPackMath PixelSortParity SSGIParity ScannerVisionParity
        SSCSSParity VolumetricFogParity VRSParity SSSRParity VolumetricFogInjectParity
        AutoExposureParity LightCullParity TAAParity PROPERTIES LABELS mgfx-core)
endif()

# Android application ownership deliberately stays outside mGFX.  The former
# renderer-owned NativeActivity shell used obsolete Engine APIs and duplicated
# lifecycle/session authority, so it is quarantined instead of being built by
# default.  A consuming application (mDojoXR/Quest) owns android_main and
# composes the renderer through its public Context/Engine seams.

# The test includes the sibling 3dEpiSculpTMorph sources by relative path; they
# are not part of every checkout (the project already degrades without them).
if(MGFX_BUILD_TESTS AND TARGET epi_sculpt_morph
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/3dEpiSculpTMorph/SculptureGridExternalTransport.h")
    add_executable(mgfx_test_epi_sculpt_grid_transport tests/test_grid_external_transport.cpp)
    target_link_libraries(mgfx_test_epi_sculpt_grid_transport PRIVATE mgfx_core mgfx_scene mgfx_vk mgfx_epi_sculpt_render_bridge mgfx_epi_sculpt_program epi_sculpt_morph)
    add_test(NAME EpiSculptGridTransport COMMAND mgfx_test_epi_sculpt_grid_transport)
endif()
