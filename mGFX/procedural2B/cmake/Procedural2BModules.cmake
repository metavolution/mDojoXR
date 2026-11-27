# mGFX/procedural2B/cmake/Procedural2BModules.cmake
#
# Compile-time Kconfig DAG for `mGFX/procedural2B`.
# Every module defaults to ON for zero-friction out-of-the-box builds, while
# individual domain synthesizers (e.g. `-DMGFX_PROC2B_BOTANY=OFF`) can be
# toggled off at CMake configure time to trim binary footprint and compile time.

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/MgfxModules.cmake")

mgfx_kconfig_option(MGFX_PROC2B_CORE        "Procedural 2B: Core SeedTree, QualityBudgetMatrix, Keepout & SceneCompiler" ON)
mgfx_kconfig_option(MGFX_PROC2B_MATH        "Procedural 2B: ScalarField2D, SdfPrimitives, Bishop Splines & PatternGraph" ON)
mgfx_kconfig_option(MGFX_PROC2B_PATTERNS    "Procedural 2B: 7 Unified Nature/Zen/Cyber Pattern Generators"               ON)
mgfx_kconfig_option(MGFX_PROC2B_SURFACES    "Procedural 2B: Toksvig Texture Baker, Sculptural GI & Living Materials"     ON)
mgfx_kconfig_option(MGFX_PROC2B_GEOMETRY    "Procedural 2B: Bishop TubeSweeper, 2.5D ReliefExtruder & InstancingPacker"  ON)
mgfx_kconfig_option(MGFX_PROC2B_BOTANY      "Procedural 2B: Bonsai, Bamboo, Lotus/Fern/Moss Botanical Synthesizers"      ON)
mgfx_kconfig_option(MGFX_PROC2B_ENVIRONMENT "Procedural 2B: Modular Architectural Grammar (Dojo, Temple, Hangar)"        ON)
mgfx_kconfig_option(MGFX_PROC2B_WORLDS      "Procedural 2B: World Recipes (Zen Dojo, Bio-Cyber, Hangar, Forest) & Scorer" ON)

# Individual world toggles under MGFX_PROC2B_WORLDS (Plan Section 3.2):
mgfx_kconfig_option(MGFX_PROC2B_WORLD_ZEN_DOJO "Procedural 2B World: Botanical Zen Meditation Dojo & Garden" ON)
mgfx_kconfig_option(MGFX_PROC2B_WORLD_BIOCYBER "Procedural 2B World: Jedi/Sith/Shaolin Bio-Cyber Temple"     ON)
mgfx_kconfig_option(MGFX_PROC2B_WORLD_HANGAR   "Procedural 2B World: Retro-Futuristic Hangar + Starfield"    ON)
mgfx_kconfig_option(MGFX_PROC2B_WORLD_FOREST   "Procedural 2B World: Ecological Forest Lichtung 2B"          ON)

# Enforce topological DAG dependencies (CORE -> MATH -> PATTERNS -> SURFACES/GEOMETRY -> BOTANY/ENVIRONMENT -> WORLDS).
# Note: WORLDS treats BOTANY as an optional enrichment capability (#if MGFX_HAS_PROC2B_BOTANY)
# so `-DMGFX_PROC2B_BOTANY=OFF` still compiles clean architectural/Kare-sansui worlds!
# Keep inconsistent explicit selections visible rather than silently changing
# the resolved capability set. Other mGFX subsystems retain their own policy.
function(mgfx_proc2B_require_deps MODULE_OPT)
    if(${MODULE_OPT})
        foreach(_dep IN LISTS ARGN)
            if(NOT ${_dep})
                message(FATAL_ERROR "Procedural 2B: ${MODULE_OPT}=ON requires ${_dep}=ON")
            endif()
        endforeach()
    endif()
endfunction()

mgfx_proc2B_require_deps(MGFX_PROC2B_MATH        MGFX_PROC2B_CORE)
mgfx_proc2B_require_deps(MGFX_PROC2B_PATTERNS    MGFX_PROC2B_CORE MGFX_PROC2B_MATH)
mgfx_proc2B_require_deps(MGFX_PROC2B_SURFACES    MGFX_PROC2B_CORE MGFX_PROC2B_MATH MGFX_PROC2B_PATTERNS)
mgfx_proc2B_require_deps(MGFX_PROC2B_GEOMETRY    MGFX_PROC2B_CORE MGFX_PROC2B_MATH MGFX_PROC2B_PATTERNS)
mgfx_proc2B_require_deps(MGFX_PROC2B_BOTANY      MGFX_PROC2B_CORE MGFX_PROC2B_MATH MGFX_PROC2B_PATTERNS MGFX_PROC2B_SURFACES MGFX_PROC2B_GEOMETRY)
mgfx_proc2B_require_deps(MGFX_PROC2B_ENVIRONMENT MGFX_PROC2B_CORE MGFX_PROC2B_MATH MGFX_PROC2B_PATTERNS MGFX_PROC2B_SURFACES MGFX_PROC2B_GEOMETRY)
mgfx_proc2B_require_deps(MGFX_PROC2B_WORLDS      MGFX_PROC2B_CORE MGFX_PROC2B_MATH MGFX_PROC2B_PATTERNS MGFX_PROC2B_SURFACES MGFX_PROC2B_GEOMETRY MGFX_PROC2B_ENVIRONMENT)

foreach(_mod CORE MATH PATTERNS SURFACES GEOMETRY BOTANY ENVIRONMENT WORLDS
             WORLD_ZEN_DOJO WORLD_BIOCYBER WORLD_HANGAR WORLD_FOREST)
    if(MGFX_PROC2B_${_mod} AND (NOT _mod MATCHES "^WORLD_" OR MGFX_PROC2B_WORLDS))
        set(MGFX_HAS_PROC2B_${_mod}_NUM 1)
    else()
        set(MGFX_HAS_PROC2B_${_mod}_NUM 0)
    endif()
endforeach()

message(STATUS "mGFX Procedural 2B Kconfig: "
    "CORE=${MGFX_HAS_PROC2B_CORE_NUM} "
    "MATH=${MGFX_HAS_PROC2B_MATH_NUM} "
    "PATTERNS=${MGFX_HAS_PROC2B_PATTERNS_NUM} "
    "SURFACES=${MGFX_HAS_PROC2B_SURFACES_NUM} "
    "GEOMETRY=${MGFX_HAS_PROC2B_GEOMETRY_NUM} "
    "BOTANY=${MGFX_HAS_PROC2B_BOTANY_NUM} "
    "ENV=${MGFX_HAS_PROC2B_ENVIRONMENT_NUM} "
    "WORLDS=${MGFX_HAS_PROC2B_WORLDS_NUM}")
