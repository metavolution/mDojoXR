# mDojoXR — standalone VR dojo runtime on the mGFX rendering library.
#
# mGFX owns generic Vulkan/OpenXR rendering resources. mDojoXR owns product
# lifecycle, tracking meaning, recording, gameplay, scene composition, and the
# platform composition root. Desktop and Quest deliberately build different
# roots over the same durable session core instead of carrying a runtime switch
# full of dead platform dependencies.

cmake_minimum_required(VERSION 3.24)
project(mDojoXR
    VERSION 0.1.0
    DESCRIPTION "VR dojo serious-game runtime on mGFX"
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ─── mGFX rendering foundation ───────────────────────────────────────────────
set(MGFX_BUILD_DEMO  OFF CACHE BOOL "" FORCE)
set(MGFX_BUILD_TESTS OFF CACHE BOOL "" FORCE)
# Standalone Android requires the graphics-backed OpenXR compositor path.
# Desktop keeps renderer XR disabled; optional desktop OpenXR remains a
# tracking-only app concern below.
if(ANDROID)
    set(MGFX_ENABLE_XR ON CACHE BOOL "" FORCE)
    # Quest standalone intentionally has no USD support (GLB/glTF only).
    set(MGFX_USE_USD OFF CACHE BOOL "" FORCE)
else()
    set(MGFX_ENABLE_XR OFF CACHE BOOL "" FORCE)
endif()
add_subdirectory(mGFX)

# Library capabilities and product room adapters are separate choices. A mobile
# 2A room can reuse 2B patterns without linking the full 2B world presentation.
option(MDOJO_ENABLE_PROC2B_ROOMS "Build the product Procedural 2B room adapters" ON)

# Independent project-owned botanical model and optional native laboratory.







find_package(Threads REQUIRED)

# Optional cross-platform audio backend. The same vendored miniaudio device
# sink is used on desktop and Quest; Android selects AAudio/OpenSL at runtime.
set(MDOJO_MINIAUDIO_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/lib/miniaudio.h")

# Scene-style authoring files are parsed during bounded CPU preparation. Use a
# pinned, header-only JSON dependency rather than hand-writing a parser or
# coupling product code to tinygltf's private bundled json.hpp.
find_package(nlohmann_json 3.11 CONFIG QUIET)
if(NOT TARGET nlohmann_json::nlohmann_json)
    include(FetchContent)
    set(JSON_BuildTests OFF CACHE INTERNAL "")
    FetchContent_Declare(
        nlohmann_json
        GIT_REPOSITORY https://github.com/nlohmann/json.git
        GIT_TAG        v3.11.3
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(nlohmann_json)
endif()



# Sources shared by both composition roots. None of these owns a native window
# or Android activity; they are the durable session/product substrate.
set(MDOJO_SESSION_SOURCES
    src/app/SessionExecution.cpp
    src/app/SessionFinalization.cpp
    src/app/GfxProfileReport.cpp
    src/assets/AssetContentDigest.cpp
    src/assets/DojoAssetCpuLoad.cpp
    src/assets/DojoAssetPreparation.cpp
    src/assets/DojoDecorationPreparation.cpp
    src/assets/ScenePreparation.cpp
    src/assets/DojoAssetLibrary.cpp
    src/assets/DojoSaberPresentationPrep.cpp
    src/assets/style/DojoRoomStyle.cpp
    src/assets/style/RoomSurfaceProbe.cpp
    src/assets/style/SceneStyle.cpp
    src/assets/style/SceneStyleAssets.cpp
    src/assets/style/SourceAnchor.cpp
    src/assets/style/SurfaceCatalog.cpp
    src/assets/style/SurfaceMapping.cpp
    src/assets/style/SurfacePartition.cpp
    src/render/DojoDecorationGeometry.cpp
    src/render/DojoDecorationLayout.cpp
    src/render/DojoEnvironmentPresentation.cpp
    src/render/DojoForestAstraRoom.cpp
    src/render/DojoForestRoom.cpp
    src/render/DojoGameplayPresentation.cpp
    src/render/DojoRoomShell.cpp
    src/render/forest/ForestBotanyGeometry.cpp
    src/render/procedural/ProceduralDojoRoom.cpp
    src/render/procedural/ProceduralDojoTextures.cpp
    src/render/procedural/ProceduralRoomDecorator.cpp
    src/persistence/BinarySessionReader.cpp
    src/persistence/BinarySessionWriter.cpp
    src/tracking/TrackingPipeline.cpp
    src/tracking/ReplayTrackingSource.cpp
    src/xr/OpenXRSession.cpp
    src/xr/MgfxXRTrackingSource.cpp
)

# Renderer+scene generation shared by desktop WSI and Quest/OpenXR hosts.
# Transport/lifecycle remains platform-specific; only product presentation
# ownership belongs here.
set(MDOJO_PRESENTATION_SOURCES
    src/render/DojoPresentationGeneration.cpp
    src/render/DojoStylePublicationIdentity.cpp
)

if(ANDROID)
    # ─── Quest / Android NativeActivity root ────────────────────────────────
    # The output is the one NativeActivity shared library. It owns android_main
    # and composes exactly one graphics-backed XrSession through mGFX.
    add_library(mdojoxr_quest SHARED
        ${MDOJO_SESSION_SOURCES}
        ${MDOJO_PRESENTATION_SOURCES}
        src/app/QuestApp.cpp
        src/app/QuestPresentationRecovery.cpp
        src/app/QuestPresentationRuntime.cpp
        src/app/QuestRunLoop.cpp
        src/audio/AudioEngineFactory.cpp
        src/audio/MiniaudioEngine.cpp
        src/audio/miniaudio_impl.cpp
        src/platform/android/QuestAndroidHost.cpp
        src/platform/android/QuestAndroidMain.cpp
        src/platform/android/QuestRuntimeAssets.cpp
    )
    target_include_directories(mdojoxr_quest PRIVATE src)
    target_link_libraries(mdojoxr_quest PRIVATE
        mGFX::vk
        mGFX::scene
        Threads::Threads
        nlohmann_json::nlohmann_json
        android
        log
    )

    # Audio is presentation-only. On Android miniaudio dynamically selects
    # AAudio/OpenSL; a missing header or device still degrades to NullAudioEngine.
    if(EXISTS "${MDOJO_MINIAUDIO_HEADER}")
        get_filename_component(MDOJO_MINIAUDIO_INCLUDE_DIR
            "${MDOJO_MINIAUDIO_HEADER}" DIRECTORY)
        target_include_directories(mdojoxr_quest PRIVATE "${MDOJO_MINIAUDIO_INCLUDE_DIR}")
        target_compile_definitions(mdojoxr_quest PRIVATE MDOJO_HAS_MINIAUDIO=1)
        target_link_libraries(mdojoxr_quest PRIVATE ${CMAKE_DL_LIBS} m)
        message(STATUS "mDojoXR: miniaudio vendored — Quest spatial gameplay audio enabled")
    else()
        message(STATUS "mDojoXR: lib/miniaudio.h absent — silent Quest build")
    endif()

    # mGFX currently loads SPIR-V and glTF through ordinary filesystem paths.
    # Package the cooked shaders, product glTF assets, and bounded style/cooked
    # data into the APK; QuestRuntimeAssets materializes them atomically into app-private storage
    # and chdirs there before constructing mGFX. Gradle passes a stable generated
    # asset directory so no .cxx hash path leaks into packaging policy.
    set(MDOJO_ANDROID_ASSET_STAGE_DIR
        "${CMAKE_BINARY_DIR}/quest-apk-assets"
        CACHE PATH "Generated APK asset directory for mDojoXR Quest")
    set(MDOJO_QUEST_RUNTIME_STAGE
        "${MDOJO_ANDROID_ASSET_STAGE_DIR}/runtime")



    set(MDOJO_PROC2A_MANIFEST "")
    if(MGFX_ENABLE_PROC2A)
        set(MDOJO_PROC2A_MANIFEST "${MGFX_PROC2A_MANIFEST}")
    endif()
    set(MDOJO_PROC2A_CONTEMPLATIVE_MANIFEST "")
    if(TARGET mgfx_proc2a_contemplative)
        set(MDOJO_PROC2A_CONTEMPLATIVE_MANIFEST
            "${CMAKE_CURRENT_BINARY_DIR}/proc2a-contemplative-capability.json")
        file(WRITE "${MDOJO_PROC2A_CONTEMPLATIVE_MANIFEST}"
            "{\"schema\":\"mgfx.proc2a.contemplative.capability.v1\",\"available\":true}\n")
    endif()



    set(MDOJO_PROC2B_MANIFEST "")
    if(MGFX_ENABLE_PROC2B)
        set(MDOJO_PROC2B_MANIFEST "${MGFX_PROC2B_MANIFEST}")
    endif()
    add_custom_target(mdojoxr_quest_runtime_assets
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${MDOJO_QUEST_RUNTIME_STAGE}"
        COMMAND ${CMAKE_COMMAND} -E make_directory
                "${MDOJO_QUEST_RUNTIME_STAGE}/shaders"
                "${MDOJO_QUEST_RUNTIME_STAGE}/assets/gltf"
                "${MDOJO_QUEST_RUNTIME_STAGE}/assets/fonts"
                "${MDOJO_QUEST_RUNTIME_STAGE}/assets/styles"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_BINARY_DIR}/mGFX/shaders"
                "${MDOJO_QUEST_RUNTIME_STAGE}/shaders"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/assets/gltf/room01-complete.glb"
                "${MDOJO_QUEST_RUNTIME_STAGE}/assets/gltf/room01-complete.glb"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/assets/gltf/room01s-complete.glb"
                "${MDOJO_QUEST_RUNTIME_STAGE}/assets/gltf/room01s-complete.glb"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/assets/gltf/room01s-shell-v1.glb"
                "${MDOJO_QUEST_RUNTIME_STAGE}/assets/gltf/room01s-shell-v1.glb"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/assets/gltf/obi_wans_light_saber.glb"
                "${MDOJO_QUEST_RUNTIME_STAGE}/assets/gltf/obi_wans_light_saber.glb"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/mGFX/assets/fonts/default.ttf"
                "${MDOJO_QUEST_RUNTIME_STAGE}/assets/fonts/default.ttf"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/assets/styles"
                "${MDOJO_QUEST_RUNTIME_STAGE}/assets/styles"
        COMMAND ${CMAKE_COMMAND}
                -DROOT=${MDOJO_QUEST_RUNTIME_STAGE}
                -DOUTPUT=${MDOJO_QUEST_RUNTIME_STAGE}/manifest.txt
                -DPROC2A_MANIFEST=${MDOJO_PROC2A_MANIFEST}
                -DPROC2A_CONTEMPLATIVE_MANIFEST=${MDOJO_PROC2A_CONTEMPLATIVE_MANIFEST}
                -DPROC2B_MANIFEST=${MDOJO_PROC2B_MANIFEST}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/WriteQuestRuntimeManifest.cmake"
        DEPENDS
            mgfx_shaders
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/gltf/room01-complete.glb"
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/gltf/room01s-complete.glb"
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/gltf/room01s-shell-v1.glb"
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/gltf/obi_wans_light_saber.glb"
            "${CMAKE_CURRENT_SOURCE_DIR}/mGFX/assets/fonts/default.ttf"
        VERBATIM
    )
    add_dependencies(mdojoxr_quest mdojoxr_quest_runtime_assets)
else()
    # ─── Desktop preview root ───────────────────────────────────────────────
    # Explicit authoring target: no window/device startup and no Android payload.
    add_executable(mdojo_room_probe EXCLUDE_FROM_ALL
        tools/room_surface_probe.cpp
        src/assets/style/RoomSurfaceProbe.cpp
        src/assets/style/SourceAnchor.cpp
        src/render/DojoCrystalMountFit.cpp
        src/render/DojoDecorationLayout.cpp
        src/render/DojoDecorationGeometry.cpp
        src/assets/AssetContentDigest.cpp
        src/assets/DojoAssetCpuLoad.cpp
        src/assets/ScenePreparation.cpp)
    target_include_directories(mdojo_room_probe PRIVATE src)
    target_link_libraries(mdojo_room_probe PRIVATE mGFX::scene nlohmann_json::nlohmann_json)

    # Optional app-side OpenXR remains tracking-only here. Its absence degrades
    # to desktop/mock capture instead of making the renderer a hard XR client.
    find_package(OpenXR QUIET)
    if(NOT OpenXR_FOUND)
        # Debian commonly ships headers + loader without a CMake package.
        find_path(MDOJO_OPENXR_INCLUDE openxr/openxr.h)
        find_library(MDOJO_OPENXR_LOADER openxr_loader)
        if(MDOJO_OPENXR_INCLUDE AND MDOJO_OPENXR_LOADER)
            set(OpenXR_FOUND ON)
            add_library(mdojo_openxr INTERFACE)
            target_include_directories(mdojo_openxr INTERFACE ${MDOJO_OPENXR_INCLUDE})
            target_link_libraries(mdojo_openxr INTERFACE ${MDOJO_OPENXR_LOADER})
            add_library(OpenXR::openxr_loader ALIAS mdojo_openxr)
        endif()
    endif()

    add_executable(mdojoxr
        ${MDOJO_SESSION_SOURCES}
        ${MDOJO_PRESENTATION_SOURCES}
        src/main.cpp
        src/app/AppOptions.cpp
        src/app/AssetPreflightCommand.cpp
        src/app/DesktopPresentationRecipeResolver.cpp
        src/app/DesktopPresentationRuntime.cpp
        src/app/DesktopPresentationRecovery.cpp
        src/app/DesktopHostStep.cpp
        src/app/DesktopRunLoop.cpp
        src/app/DojoApp.cpp
        # Kept in the desktop build as a compile-time architecture surface even
        # though renderer XR is disabled there; no Android root is pulled in.
        src/app/QuestPresentationRuntime.cpp
        src/assets/DojoAssetPreflight.cpp
        src/assets/DojoEnvironmentIbl.cpp
        src/audio/AudioEngineFactory.cpp
        src/audio/MiniaudioEngine.cpp
        src/audio/miniaudio_impl.cpp
    )
    target_include_directories(mdojoxr PRIVATE src)
    target_link_libraries(mdojoxr PRIVATE mGFX::vk mGFX::scene Threads::Threads nlohmann_json::nlohmann_json)
    add_dependencies(mdojoxr mgfx_shaders)

    # Miniaudio is presentation-only and optional. Without the vendored header
    # the desktop host uses its existing silent/null path.
    if(EXISTS "${MDOJO_MINIAUDIO_HEADER}")
        get_filename_component(MDOJO_MINIAUDIO_INCLUDE_DIR
            "${MDOJO_MINIAUDIO_HEADER}" DIRECTORY)
        target_include_directories(mdojoxr PRIVATE "${MDOJO_MINIAUDIO_INCLUDE_DIR}")
        target_compile_definitions(mdojoxr PRIVATE MDOJO_HAS_MINIAUDIO=1)
        target_link_libraries(mdojoxr PRIVATE ${CMAKE_DL_LIBS} m)
        message(STATUS "mDojoXR: miniaudio vendored — desktop combat audio enabled")
    else()
        message(STATUS "mDojoXR: lib/miniaudio.h absent — silent desktop build")
    endif()

    # OpenXRSession.cpp compiles as a stub without this definition. Desktop can
    # therefore remain usable on machines with no OpenXR loader installed.
    if(OpenXR_FOUND)
        target_link_libraries(mdojoxr PRIVATE OpenXR::openxr_loader)
        target_compile_definitions(mdojoxr PRIVATE MDOJO_HAS_OPENXR=1)
        message(STATUS "mDojoXR: OpenXR found — optional desktop XR tracking enabled")
    else()
        message(STATUS "mDojoXR: OpenXR NOT found — desktop/mock tracking build")
    endif()

    # Desktop runtime layout: mGFX passes load cwd-relative shaders/*.spv; keep
    # the established build-root symlink workflow for fast local iteration.
    # Symlink targets are RELATIVE to the build directory, so moving or
    # renaming the whole project keeps shaders/ and assets/ resolvable. (An
    # absolute target silently dangles after a move and the app then fails
    # late with "failed to open shader file".)
    file(RELATIVE_PATH MDOJO_REL_SHADERS "${CMAKE_BINARY_DIR}" "${CMAKE_BINARY_DIR}/mGFX/shaders")
    file(RELATIVE_PATH MDOJO_REL_ASSETS  "${CMAKE_BINARY_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/assets")
    add_custom_command(TARGET mdojoxr POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E rm -f "${CMAKE_BINARY_DIR}/shaders" "${CMAKE_BINARY_DIR}/assets"
        COMMAND ${CMAKE_COMMAND} -E create_symlink "${MDOJO_REL_SHADERS}" "${CMAKE_BINARY_DIR}/shaders"
        COMMAND ${CMAKE_COMMAND} -E create_symlink "${MDOJO_REL_ASSETS}"  "${CMAKE_BINARY_DIR}/assets"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/sessions"
    )
endif()

# No mutable lab state or older procedural producer enters this family adapter.


# Procedural 2A is an explicit build opt-in; both hosts share one adapter.
if(MGFX_ENABLE_PROC2A)
    if(ANDROID)
        set(MDOJO_PROC2A_APP mdojoxr_quest)
    else()
        set(MDOJO_PROC2A_APP mdojoxr)
    endif()
    target_sources(${MDOJO_PROC2A_APP} PRIVATE
        src/render/procedural2A/Room03aPresentation.cpp
        src/render/procedural2A/Room03s2Composition.cpp
        src/render/procedural2A/Room03s2Presentation.cpp
        src/render/procedural2A/Room03mPresentation.cpp
        src/render/procedural2A/Room03mSharedFrames.cpp
        src/render/procedural2A/Room03xPresentation.cpp
        src/render/procedural2A/Room03x2Presentation.cpp
        src/render/procedural2A/Room04x1Presentation.cpp)
    target_link_libraries(${MDOJO_PROC2A_APP} PRIVATE mGFX::proc2a_scene)
    target_compile_definitions(${MDOJO_PROC2A_APP} PRIVATE MDOJO_HAS_PROC2A=1)
    if(TARGET mgfx_proc2a_contemplative)
        target_sources(${MDOJO_PROC2A_APP} PRIVATE src/render/procedural2A/Room04a1Presentation.cpp)
        target_link_libraries(${MDOJO_PROC2A_APP} PRIVATE mGFX::proc2a_contemplative)
        target_compile_definitions(${MDOJO_PROC2A_APP} PRIVATE MDOJO_HAS_PROC2A_CONTEMPLATIVE=1)
    endif()
    if(MGFX_PROC2A_TESTS AND NOT ANDROID)
        enable_testing()
        add_executable(room03a_selection_contract tests/room03a_selection_contract.cpp src/app/AppOptions.cpp)
        target_include_directories(room03a_selection_contract PRIVATE src)
        target_link_libraries(room03a_selection_contract PRIVATE mGFX::proc2a_scene)
        add_test(NAME room03a_selection_contract COMMAND room03a_selection_contract)
        set_tests_properties(room03a_selection_contract PROPERTIES TIMEOUT 120)
    endif()
endif()

# Procedural 2B modular synthesis framework (`Room03B` / `procedural2B://...`).
if(MGFX_ENABLE_PROC2B AND MDOJO_ENABLE_PROC2B_ROOMS)
    if(NOT TARGET mgfx_proc2B_worlds)
        message(FATAL_ERROR "mDojoXR procedural rooms require MGFX_PROC2B_WORLDS=ON; set MDOJO_ENABLE_PROC2B_ROOMS=OFF to use only the library modules")
    endif()
    if(ANDROID)
        set(MDOJO_PROC2B_APP mdojoxr_quest)
    else()
        set(MDOJO_PROC2B_APP mdojoxr)
    endif()
    target_sources(${MDOJO_PROC2B_APP} PRIVATE
        src/render/procedural2B/Room03BComposition.cpp
        src/render/procedural2B/Room03BArchitectureDomain.cpp
        src/render/procedural2B/Room03BGardenDomain.cpp
        src/render/procedural2B/Room03BFloorDomain.cpp
        src/render/procedural2B/Room03BLighting.cpp
        src/render/procedural2B/Room03BCompositionFacts.cpp
        src/render/procedural2B/Proc2BEnvironmentPresenter.cpp
        src/render/procedural2B/Room03B2EnvironmentPresenter.cpp
        src/render/procedural2B/Room03B2Composition.cpp)
    target_link_libraries(${MDOJO_PROC2B_APP} PRIVATE mGFX::procedural2B)
    target_compile_definitions(${MDOJO_PROC2B_APP} PRIVATE MDOJO_HAS_PROC2B=1)
endif()
