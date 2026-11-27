# mGFX/procedural2B/CMakeLists.txt
#
# Modular Procedural 2B Synthesis Framework (`mGFX::procedural2B`).

include("${CMAKE_CURRENT_LIST_DIR}/cmake/Procedural2BModules.cmake")

# Package the resolved compile-time capability set, including disabled worlds.
# These are the same numbers used by the generated Proc2BConfig.h.
set(proc2b_manifest "{\"schema\":\"mgfx.proc2b.capabilities.v1\",\"modules\":[")
set(proc2b_separator "")
foreach(feature CORE MATH PATTERNS SURFACES GEOMETRY BOTANY ENVIRONMENT WORLDS
                WORLD_ZEN_DOJO WORLD_BIOCYBER WORLD_HANGAR WORLD_FOREST)
    string(TOLOWER "${feature}" feature_id)
    string(REPLACE "_" "-" feature_id "${feature_id}")
    set(available false)
    if(MGFX_HAS_PROC2B_${feature}_NUM)
        set(available true)
    endif()
    string(APPEND proc2b_manifest "${proc2b_separator}{\"id\":\"${feature_id}\",\"version\":1,\"available\":${available}}")
    set(proc2b_separator ",")
endforeach()
string(APPEND proc2b_manifest "]}\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/capabilities.json" "${proc2b_manifest}")
set(MGFX_PROC2B_MANIFEST "${CMAKE_CURRENT_BINARY_DIR}/capabilities.json" CACHE INTERNAL "2B compiled capabilities" FORCE)

set(PROC2B_GENERATED_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/include")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Proc2BConfig.h.in"
    "${PROC2B_GENERATED_INCLUDE_DIR}/mgfx/procedural2B/Proc2BConfig.h"
    @ONLY
)

set(PROC2B_PUBLIC_INCLUDES
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${PROC2B_GENERATED_INCLUDE_DIR}>
)

# Umbrella target collecting all compiled-in Kconfig modules:
add_library(mgfx_procedural2B INTERFACE)
add_library(mGFX::procedural2B ALIAS mgfx_procedural2B)
target_include_directories(mgfx_procedural2B INTERFACE ${PROC2B_PUBLIC_INCLUDES})
target_compile_features(mgfx_procedural2B INTERFACE cxx_std_23)

function(mgfx_proc2B_apply_warnings TARGET_NAME)
    if(MSVC)
        target_compile_options(${TARGET_NAME} PRIVATE /W4 /permissive-)
    else()
        target_compile_options(${TARGET_NAME} PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow
            -Wnon-virtual-dtor -Woverloaded-virtual -Wno-unused-parameter
        )
    endif()
endfunction()

# Enabled capabilities must describe targets that can actually be built.
function(mgfx_proc2B_require_target_sources TARGET_NAME)
    get_target_property(_sources ${TARGET_NAME} SOURCES)
    foreach(_source IN LISTS _sources)
        if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_source}")
            message(FATAL_ERROR "Procedural 2B target ${TARGET_NAME} is enabled but source is missing: ${_source}")
        endif()
    endforeach()
endfunction()

# ─── 1. CORE (`MGFX_PROC2B_CORE`) — Base (`mGFX::core` only) + Scene Lowering (`mGFX::scene`) ─
if(MGFX_PROC2B_CORE)
    # 1a. Scene-free base (`Proc2BTypes`, `SeedTree`, `SpatialKeepoutField`, `QualityBudgetMatrix`,
    #     `CompilerAdmissionPolicy`, `ModuleRegistry`) — links ONLY `mGFX::core` (MI-01 / UHL04.3):
    add_library(mgfx_proc2B_base STATIC
        src/Proc2BModuleTable.cpp
    )
    mgfx_proc2B_require_target_sources(mgfx_proc2B_base)
    add_library(mGFX::proc2B_base ALIAS mgfx_proc2B_base)
    target_include_directories(mgfx_proc2B_base PUBLIC ${PROC2B_PUBLIC_INCLUDES})
    target_link_libraries(mgfx_proc2B_base PUBLIC mGFX::core)
    target_compile_features(mgfx_proc2B_base PUBLIC cxx_std_23)
    mgfx_proc2B_apply_warnings(mgfx_proc2B_base)
    target_link_libraries(mgfx_procedural2B INTERFACE mgfx_proc2B_base)

    # 1b. Scene-lowering compiler bridge (`SceneCompiler`, `ReplayPartition`, `PlacementValidation`,
    #     `ContentIdentity`) — links `mgfx_proc2B_base` + `mGFX::scene`:
    if(TARGET mGFX::scene)
        add_library(mgfx_proc2B_core STATIC
            src/ContentIdentity.cpp
            src/ReplayPartition.cpp
            src/PlacementValidation.cpp
            src/SceneCompiler.cpp
        )
        mgfx_proc2B_require_target_sources(mgfx_proc2B_core)
        add_library(mGFX::proc2B_core ALIAS mgfx_proc2B_core)
        add_library(mGFX::proc2B_scene ALIAS mgfx_proc2B_core)
        target_include_directories(mgfx_proc2B_core PUBLIC ${PROC2B_PUBLIC_INCLUDES})
        target_link_libraries(mgfx_proc2B_core PUBLIC mgfx_proc2B_base mGFX::scene)
        target_compile_features(mgfx_proc2B_core PUBLIC cxx_std_23)
        mgfx_proc2B_apply_warnings(mgfx_proc2B_core)
        target_link_libraries(mgfx_procedural2B INTERFACE mgfx_proc2B_core)
    endif()
endif()

# ─── 2. MATH (`MGFX_PROC2B_MATH`) — Pure `mGFX::core` only (zero `mGFX::scene`) ─
if(MGFX_PROC2B_MATH)
    add_library(mgfx_proc2B_math STATIC
        src/PatternGraph.cpp
    )
    mgfx_proc2B_require_target_sources(mgfx_proc2B_math)
    add_library(mGFX::proc2B_math ALIAS mgfx_proc2B_math)
    target_include_directories(mgfx_proc2B_math PUBLIC ${PROC2B_PUBLIC_INCLUDES})
    target_link_libraries(mgfx_proc2B_math PUBLIC mgfx_proc2B_base)
    target_compile_features(mgfx_proc2B_math PUBLIC cxx_std_23)
    mgfx_proc2B_apply_warnings(mgfx_proc2B_math)
    target_link_libraries(mgfx_procedural2B INTERFACE mgfx_proc2B_math)
endif()

# ─── 3. PATTERNS (`MGFX_PROC2B_PATTERNS`) — Pure `mGFX::core` only (zero `mGFX::scene`) ─
if(MGFX_PROC2B_PATTERNS)
    add_library(mgfx_proc2B_patterns STATIC
        src/patterns/SpaceColonization.cpp
        src/patterns/MyceliumNetwork.cpp
        src/patterns/HoneycombVoronoi.cpp
        src/patterns/CircuitRouter.cpp
        src/patterns/PhyllotaxisLSystem.cpp
        src/patterns/ZenSandField.cpp
        src/patterns/ReactionDiffusion.cpp
        src/patterns/EnsoStroke.cpp
        src/patterns/WaveInterference.cpp
        src/patterns/PolarRosette.cpp
        src/patterns/HarmonicCurves.cpp
        src/patterns/FlowLines.cpp
        src/patterns/StrataContours.cpp
        src/patterns/PathGraphBridge.cpp
    )
    mgfx_proc2B_require_target_sources(mgfx_proc2B_patterns)
    add_library(mGFX::proc2B_patterns ALIAS mgfx_proc2B_patterns)
    target_include_directories(mgfx_proc2B_patterns PUBLIC ${PROC2B_PUBLIC_INCLUDES})
    target_link_libraries(mgfx_proc2B_patterns PUBLIC mgfx_proc2B_math)
    target_compile_features(mgfx_proc2B_patterns PUBLIC cxx_std_23)
    mgfx_proc2B_apply_warnings(mgfx_proc2B_patterns)
    target_link_libraries(mgfx_procedural2B INTERFACE mgfx_proc2B_patterns)
endif()

# ─── 4. SURFACES (`MGFX_PROC2B_SURFACES`) — Lowers patterns into `mGFX::scene` textures/materials ─
if(MGFX_PROC2B_SURFACES AND TARGET mgfx_proc2B_core)
    add_library(mgfx_proc2B_surfaces STATIC
        src/surfaces/PatternTextureBaker.cpp
        src/surfaces/PatternSurfaceAdapter.cpp
        src/surfaces/SurfaceBakeCache.cpp
        src/surfaces/SculpturalLightBaker.cpp
        src/surfaces/LivingMaterialCompiler.cpp
    )
    mgfx_proc2B_require_target_sources(mgfx_proc2B_surfaces)
    add_library(mGFX::proc2B_surfaces ALIAS mgfx_proc2B_surfaces)
    target_include_directories(mgfx_proc2B_surfaces PUBLIC ${PROC2B_PUBLIC_INCLUDES})
    target_link_libraries(mgfx_proc2B_surfaces PUBLIC mgfx_proc2B_core mgfx_proc2B_patterns)
    target_compile_features(mgfx_proc2B_surfaces PUBLIC cxx_std_23)
    mgfx_proc2B_apply_warnings(mgfx_proc2B_surfaces)
    target_link_libraries(mgfx_procedural2B INTERFACE mgfx_proc2B_surfaces)
endif()

# ─── 5. GEOMETRY (`MGFX_PROC2B_GEOMETRY`) — Lowers splines/graphs into `mGFX::scene` meshes/instances ─
if(MGFX_PROC2B_GEOMETRY AND TARGET mgfx_proc2B_core)
    add_library(mgfx_proc2B_geometry STATIC
        src/geometry/TubeSweeper.cpp
        src/geometry/ReliefExtruder.cpp
        src/geometry/InstancingPacker.cpp
    )
    mgfx_proc2B_require_target_sources(mgfx_proc2B_geometry)
    add_library(mGFX::proc2B_geometry ALIAS mgfx_proc2B_geometry)
    target_include_directories(mgfx_proc2B_geometry PUBLIC ${PROC2B_PUBLIC_INCLUDES})
    target_link_libraries(mgfx_proc2B_geometry PUBLIC mgfx_proc2B_core mgfx_proc2B_patterns)
    target_compile_features(mgfx_proc2B_geometry PUBLIC cxx_std_23)
    mgfx_proc2B_apply_warnings(mgfx_proc2B_geometry)
    target_link_libraries(mgfx_procedural2B INTERFACE mgfx_proc2B_geometry)
endif()

# ─── 6. BOTANY (`MGFX_PROC2B_BOTANY`) ───────────────────────────────────────
if(MGFX_PROC2B_BOTANY)
    add_library(mgfx_proc2B_botany STATIC
        src/botany/BonsaiSynthesizer.cpp
        src/botany/BambooSynthesizer.cpp
        src/botany/FloralMossSynthesizer.cpp
    )
    mgfx_proc2B_require_target_sources(mgfx_proc2B_botany)
    add_library(mGFX::proc2B_botany ALIAS mgfx_proc2B_botany)
    target_include_directories(mgfx_proc2B_botany PUBLIC ${PROC2B_PUBLIC_INCLUDES})
    target_link_libraries(mgfx_proc2B_botany PUBLIC mgfx_proc2B_surfaces mgfx_proc2B_geometry)
    target_compile_features(mgfx_proc2B_botany PUBLIC cxx_std_23)
    mgfx_proc2B_apply_warnings(mgfx_proc2B_botany)
    target_link_libraries(mgfx_procedural2B INTERFACE mgfx_proc2B_botany)
endif()

# ─── 7. ENVIRONMENT (`MGFX_PROC2B_ENVIRONMENT`) ─────────────────────────────
if(MGFX_PROC2B_ENVIRONMENT)
    add_library(mgfx_proc2B_environment STATIC
        src/environment/ArchitecturalGrammar.cpp
        src/environment/DojoCourtFloorSynthesizer.cpp
        src/environment/StarfieldNebula2B.cpp
        src/environment/EcologicalFieldSet.cpp
    )
    mgfx_proc2B_require_target_sources(mgfx_proc2B_environment)
    add_library(mGFX::proc2B_environment ALIAS mgfx_proc2B_environment)
    target_include_directories(mgfx_proc2B_environment PUBLIC ${PROC2B_PUBLIC_INCLUDES})
    target_link_libraries(mgfx_proc2B_environment PUBLIC mgfx_proc2B_surfaces mgfx_proc2B_geometry)
    target_compile_features(mgfx_proc2B_environment PUBLIC cxx_std_23)
    mgfx_proc2B_apply_warnings(mgfx_proc2B_environment)
    target_link_libraries(mgfx_procedural2B INTERFACE mgfx_proc2B_environment)
endif()

# ─── 8. WORLDS (`MGFX_PROC2B_WORLDS`) ───────────────────────────────────────
if(MGFX_PROC2B_WORLDS)
    set(PROC2B_WORLD_SOURCES
        src/worlds/CompositionPipeline.cpp
        src/worlds/ArchiveStylesDomains.cpp
        src/worlds/ArchiveWoodSurfaces.cpp
        src/worlds/ArchiveStarfieldWall.cpp
        src/worlds/BioCyberConduitBranches.cpp
        src/worlds/SanctuaryDomains.cpp)
    if(MGFX_PROC2B_PATTERNS AND MGFX_PROC2B_SURFACES AND MGFX_PROC2B_GEOMETRY)
        list(APPEND PROC2B_WORLD_SOURCES src/worlds/PatternStudy.cpp)
    endif()
    if(MGFX_PROC2B_WORLD_ZEN_DOJO)
        list(APPEND PROC2B_WORLD_SOURCES src/worlds/ZenBotanicalDojoWorld.cpp)
    endif()
    if(MGFX_PROC2B_WORLD_BIOCYBER)
        list(APPEND PROC2B_WORLD_SOURCES src/worlds/BioCyberTempleWorld.cpp)
    endif()
    if(MGFX_PROC2B_WORLD_HANGAR)
        list(APPEND PROC2B_WORLD_SOURCES src/worlds/RetroHangarTempleWorld.cpp)
    endif()
    if(MGFX_PROC2B_WORLD_FOREST)
        list(APPEND PROC2B_WORLD_SOURCES src/worlds/ForestLichtungWorld.cpp)
    endif()
    list(APPEND PROC2B_WORLD_SOURCES src/worlds/WorldAestheticScorer.cpp)

    add_library(mgfx_proc2B_worlds STATIC ${PROC2B_WORLD_SOURCES})
    mgfx_proc2B_require_target_sources(mgfx_proc2B_worlds)
    add_library(mGFX::proc2B_worlds ALIAS mgfx_proc2B_worlds)
    target_include_directories(mgfx_proc2B_worlds PUBLIC ${PROC2B_PUBLIC_INCLUDES})
    target_link_libraries(mgfx_proc2B_worlds PUBLIC mgfx_proc2B_environment)
    if(TARGET mgfx_proc2B_botany)
        target_link_libraries(mgfx_proc2B_worlds PUBLIC mgfx_proc2B_botany)
    endif()
    target_compile_features(mgfx_proc2B_worlds PUBLIC cxx_std_23)
    mgfx_proc2B_apply_warnings(mgfx_proc2B_worlds)
    target_link_libraries(mgfx_procedural2B INTERFACE mgfx_proc2B_worlds)
endif()

# ─── Headless Fast Invariant Tests (EXCLUDE_FROM_ALL so --target builds fast) ─
if(TARGET mgfx_proc2B_core)
    add_executable(mgfx_test_proc2B_hash_allocation EXCLUDE_FROM_ALL
        tests/test_proc2B_hash_allocation.cpp
    )
    target_link_libraries(mgfx_test_proc2B_hash_allocation PRIVATE mgfx_proc2B_core)
    mgfx_proc2B_apply_warnings(mgfx_test_proc2B_hash_allocation)

    add_executable(mgfx_test_proc2B_replay_admission EXCLUDE_FROM_ALL
        tests/test_proc2B_replay_admission.cpp
    )
    target_link_libraries(mgfx_test_proc2B_replay_admission PRIVATE mgfx_proc2B_core)
    mgfx_proc2B_apply_warnings(mgfx_test_proc2B_replay_admission)

    add_executable(mgfx_test_proc2B_placement_instances EXCLUDE_FROM_ALL
        tests/test_proc2B_placement_instances.cpp
    )
    target_link_libraries(mgfx_test_proc2B_placement_instances PRIVATE mgfx_proc2B_core)
    mgfx_proc2B_apply_warnings(mgfx_test_proc2B_placement_instances)
endif()

if(TARGET mgfx_proc2B_surfaces)
    add_executable(mgfx_test_proc2B_surface_cache EXCLUDE_FROM_ALL
        tests/test_proc2B_surface_cache.cpp
    )
    target_link_libraries(mgfx_test_proc2B_surface_cache PRIVATE mgfx_proc2B_surfaces)
    mgfx_proc2B_apply_warnings(mgfx_test_proc2B_surface_cache)

    add_executable(mgfx_test_proc2B_living_presentation EXCLUDE_FROM_ALL
        tests/test_proc2B_living_presentation.cpp
    )
    target_link_libraries(mgfx_test_proc2B_living_presentation PRIVATE mgfx_proc2B_surfaces)
    mgfx_proc2B_apply_warnings(mgfx_test_proc2B_living_presentation)
endif()

if(MGFX_PROC2B_CORE AND MGFX_PROC2B_MATH AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_proc2B_core_math.cpp")
    add_executable(mgfx_test_proc2B_core_math EXCLUDE_FROM_ALL
        tests/test_proc2B_core_math.cpp
    )
    target_link_libraries(mgfx_test_proc2B_core_math PRIVATE mGFX::procedural2B)
    mgfx_proc2B_apply_warnings(mgfx_test_proc2B_core_math)
endif()

if(TARGET mgfx_proc2B_patterns AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_proc2B_patterns.cpp")
    add_executable(mgfx_test_proc2B_patterns EXCLUDE_FROM_ALL
        tests/test_proc2B_patterns.cpp
    )
    # Link ONLY mgfx_proc2B_patterns (which links mgfx_proc2B_math -> mgfx_proc2B_base -> mGFX::core)
    # to enforce the MI-01 invariant that pure 2B pattern/math synthesis is 100% mGFX::scene-free:
    target_link_libraries(mgfx_test_proc2B_patterns PRIVATE mgfx_proc2B_patterns)
    mgfx_proc2B_apply_warnings(mgfx_test_proc2B_patterns)
endif()

if(TARGET mgfx_proc2B_surfaces AND TARGET mgfx_proc2B_geometry AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_proc2B_surfaces_geometry.cpp")
    add_executable(mgfx_test_proc2B_surfaces_geometry EXCLUDE_FROM_ALL
        tests/test_proc2B_surfaces_geometry.cpp
    )
    target_link_libraries(mgfx_test_proc2B_surfaces_geometry PRIVATE mGFX::procedural2B)
    mgfx_proc2B_apply_warnings(mgfx_test_proc2B_surfaces_geometry)
endif()

# The flow comparison needs its actual producer and geometry capabilities.
if(TARGET mgfx_proc2B_worlds AND MGFX_PROC2B_PATTERNS AND
   MGFX_PROC2B_SURFACES AND MGFX_PROC2B_GEOMETRY)
    if(MGFX_PROC2B_WORLD_ZEN_DOJO)
        add_executable(mgfx_test_proc2B_flow_sanctuary EXCLUDE_FROM_ALL
            tests/test_proc2B_flow_sanctuary.cpp)
        target_link_libraries(mgfx_test_proc2B_flow_sanctuary PRIVATE mgfx_proc2B_worlds)
        mgfx_proc2B_apply_warnings(mgfx_test_proc2B_flow_sanctuary)
        add_executable(mgfx_test_proc2B_flow_bridge EXCLUDE_FROM_ALL
            tests/test_proc2B_flow_bridge.cpp)
        target_link_libraries(mgfx_test_proc2B_flow_bridge PRIVATE mgfx_proc2B_worlds)
        mgfx_proc2B_apply_warnings(mgfx_test_proc2B_flow_bridge)
    endif()
    add_executable(mgfx_test_proc2B_flow_study_diagnostics EXCLUDE_FROM_ALL
        tests/test_proc2B_flow_study_diagnostics.cpp
    )
    target_link_libraries(mgfx_test_proc2B_flow_study_diagnostics PRIVATE mgfx_proc2B_worlds)
    mgfx_proc2B_apply_warnings(mgfx_test_proc2B_flow_study_diagnostics)
endif()

# Scorer contracts need no particular built-in world recipe.
if(TARGET mgfx_proc2B_worlds)
    add_executable(mgfx_test_proc2B_spatial_scoring EXCLUDE_FROM_ALL
        tests/test_proc2B_spatial_scoring.cpp
    )
    target_link_libraries(mgfx_test_proc2B_spatial_scoring PRIVATE mgfx_proc2B_worlds)
    mgfx_proc2B_apply_warnings(mgfx_test_proc2B_spatial_scoring)
endif()

# Prepared-plan admission uses one minimal Zen control, without botany or sky.
if(TARGET mgfx_proc2B_worlds AND MGFX_PROC2B_WORLD_ZEN_DOJO)
    add_executable(mgfx_test_proc2B_prepared_plan_admission EXCLUDE_FROM_ALL
        tests/test_proc2B_prepared_plan_admission.cpp
    )
    target_link_libraries(mgfx_test_proc2B_prepared_plan_admission PRIVATE mgfx_proc2B_worlds)
    mgfx_proc2B_apply_warnings(mgfx_test_proc2B_prepared_plan_admission)
endif()

# This legacy executable references all four recipe entry points directly.
# A single-world build deliberately omits the other object files, so do not
# publish an executable that is guaranteed to fail at link time in that build.
if(TARGET mgfx_proc2B_worlds AND MGFX_PROC2B_WORLD_ZEN_DOJO AND
   MGFX_PROC2B_WORLD_BIOCYBER AND MGFX_PROC2B_WORLD_HANGAR AND MGFX_PROC2B_WORLD_FOREST AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_proc2B_worlds.cpp")
    add_executable(mgfx_test_proc2B_worlds EXCLUDE_FROM_ALL
        tests/test_proc2B_worlds.cpp
    )
    target_link_libraries(mgfx_test_proc2B_worlds PRIVATE mGFX::procedural2B)
    mgfx_proc2B_apply_warnings(mgfx_test_proc2B_worlds)
endif()

if(TARGET mgfx_proc2B_environment AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_proc2B_kconfig_nobotany.cpp")
    add_executable(mgfx_test_proc2B_kconfig_nobotany EXCLUDE_FROM_ALL
        tests/test_proc2B_kconfig_nobotany.cpp
        src/worlds/ZenBotanicalDojoWorld.cpp
        src/worlds/ForestLichtungWorld.cpp
    )
    target_compile_definitions(mgfx_test_proc2B_kconfig_nobotany PRIVATE MGFX_HAS_PROC2B_BOTANY=0)
    target_include_directories(mgfx_test_proc2B_kconfig_nobotany PRIVATE ${PROC2B_PUBLIC_INCLUDES})
    # Deliberately link ONLY mgfx_proc2B_environment (WITHOUT mgfx_proc2B_botany)
    # to prove compile-time and link-time Kconfig independence!
    target_link_libraries(mgfx_test_proc2B_kconfig_nobotany PRIVATE mgfx_proc2B_environment)
    mgfx_proc2B_apply_warnings(mgfx_test_proc2B_kconfig_nobotany)
endif()

if(MGFX_BUILD_TESTS)
    foreach(_proc2b_test_pair
        "Proc2BHashAllocation:mgfx_test_proc2B_hash_allocation"
        "Proc2BReplayAdmission:mgfx_test_proc2B_replay_admission"
        "Proc2BPlacementInstances:mgfx_test_proc2B_placement_instances"
        "Proc2BSurfaceCache:mgfx_test_proc2B_surface_cache"
        "Proc2BLivingPresentation:mgfx_test_proc2B_living_presentation"
        "Proc2BCoreMath:mgfx_test_proc2B_core_math"
        "Proc2BPatterns:mgfx_test_proc2B_patterns"
        "Proc2BSurfacesGeometry:mgfx_test_proc2B_surfaces_geometry"
        "Proc2BWorlds:mgfx_test_proc2B_worlds"
        "Proc2BSpatialScoring:mgfx_test_proc2B_spatial_scoring"
        "Proc2BFlowStudyDiagnostics:mgfx_test_proc2B_flow_study_diagnostics"
        "Proc2BFlowSanctuary:mgfx_test_proc2B_flow_sanctuary"
        "Proc2BFlowBridge:mgfx_test_proc2B_flow_bridge"
        "Proc2BPreparedPlanAdmission:mgfx_test_proc2B_prepared_plan_admission"
        "Proc2BKconfigNoBotany:mgfx_test_proc2B_kconfig_nobotany"
    )
        string(REPLACE ":" ";" _pair "${_proc2b_test_pair}")
        list(GET _pair 0 _test_name)
        list(GET _pair 1 _test_target)
        if(TARGET ${_test_target})
            set_target_properties(${_test_target} PROPERTIES EXCLUDE_FROM_ALL FALSE)
            add_test(NAME ${_test_name} COMMAND ${_test_target})
            set_tests_properties(${_test_name} PROPERTIES TIMEOUT 30)
        endif()
    endforeach()
endif()
