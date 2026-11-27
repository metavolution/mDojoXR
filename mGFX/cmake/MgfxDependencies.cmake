# mGFX dependency policy -------------------------------------------------------
#
# Keep dependency *selection* separate from the architectural target graph.
# Every consumer links a stable mGFX::dep_* target; this module decides whether
# that target comes from an installed package/header tree or pinned FetchContent.
#
# Modes:
#   AUTO   - prefer installed/system dependencies, fetch only when unavailable.
#   SYSTEM - never access the network; fail with an actionable diagnostic.
#   FETCH  - use the pinned upstream revisions declared below.
#
# CMake's standard FETCHCONTENT_SOURCE_DIR_<NAME> overrides remain supported,
# which lets CI/offline builders point FETCH mode at a pre-populated source
# mirror without changing project files.

include_guard(GLOBAL)
include(FetchContent)

set(MGFX_DEPENDENCY_PROVIDER "AUTO" CACHE STRING
    "mGFX dependency provider: AUTO, SYSTEM, or FETCH")
set_property(CACHE MGFX_DEPENDENCY_PROVIDER PROPERTY STRINGS AUTO SYSTEM FETCH)
string(TOUPPER "${MGFX_DEPENDENCY_PROVIDER}" _mgfx_dependency_provider)
set(_mgfx_dependency_providers AUTO SYSTEM FETCH)
if(NOT _mgfx_dependency_provider IN_LIST _mgfx_dependency_providers)
    message(FATAL_ERROR
        "MGFX_DEPENDENCY_PROVIDER='${MGFX_DEPENDENCY_PROVIDER}' is invalid. "
        "Expected one of: AUTO, SYSTEM, FETCH")
endif()
set(MGFX_DEPENDENCY_PROVIDER "${_mgfx_dependency_provider}" CACHE STRING
    "mGFX dependency provider: AUTO, SYSTEM, or FETCH" FORCE)

function(_mgfx_dep_make_interface target_name alias_name)
    if(NOT TARGET ${target_name})
        add_library(${target_name} INTERFACE)
    endif()
    if(NOT TARGET ${alias_name})
        add_library(${alias_name} ALIAS ${target_name})
    endif()
endfunction()

function(_mgfx_dep_system_failure dependency hint)
    message(FATAL_ERROR
        "mGFX dependency '${dependency}' was not found in SYSTEM mode.\n"
        "${hint}\n"
        "Install/provide the dependency through CMAKE_PREFIX_PATH or switch "
        "to -DMGFX_DEPENDENCY_PROVIDER=AUTO/FETCH.")
endfunction()

function(mgfx_resolve_glm)
    if(TARGET mGFX::dep_glm)
        return()
    endif()

    set(_source "")
    set(_candidate "")
    if(NOT MGFX_DEPENDENCY_PROVIDER STREQUAL "FETCH")
        find_package(glm CONFIG QUIET)
        if(TARGET glm::glm)
            set(_candidate glm::glm)
        elseif(TARGET glm)
            set(_candidate glm)
        else()
            find_path(MGFX_GLM_INCLUDE_DIR glm/glm.hpp)
        endif()

        if(_candidate OR MGFX_GLM_INCLUDE_DIR)
            set(_source SYSTEM)
        endif()
    endif()

    if(NOT _source)
        if(MGFX_DEPENDENCY_PROVIDER STREQUAL "SYSTEM")
            _mgfx_dep_system_failure("GLM"
                "Expected glmConfig.cmake or a header tree containing glm/glm.hpp.")
        endif()
        FetchContent_Declare(
            glm
            GIT_REPOSITORY https://github.com/g-truc/glm.git
            # GLM 1.0.1. Full commit identity avoids mutable tag/branch state.
            GIT_TAG        0af55ccecd98d4e5a8d1fad7de25ba429d60e863
            GIT_SHALLOW    FALSE
        )
        FetchContent_MakeAvailable(glm)
        if(TARGET glm::glm)
            set(_candidate glm::glm)
        elseif(TARGET glm)
            set(_candidate glm)
        else()
            message(FATAL_ERROR "Fetched GLM did not expose glm::glm or glm")
        endif()
        set(_source FETCH)
    endif()

    # An imported provider wrapper is build-local: exported mGFX targets can
    # resolve GLM independently without exporting a fetched producer target.
    if(NOT TARGET mgfx_dep_glm)
        add_library(mgfx_dep_glm INTERFACE IMPORTED GLOBAL)
    endif()
    if(NOT TARGET mGFX::dep_glm)
        add_library(mGFX::dep_glm ALIAS mgfx_dep_glm)
    endif()
    if(_candidate)
        target_link_libraries(mgfx_dep_glm INTERFACE ${_candidate})
    else()
        target_include_directories(mgfx_dep_glm SYSTEM INTERFACE
            "${MGFX_GLM_INCLUDE_DIR}")
    endif()

    # Compatibility aliases for the existing target graph while callers migrate
    # toward mGFX::dep_glm. Never shadow a package-provided target.
    if(NOT TARGET glm::glm)
        add_library(glm::glm ALIAS mgfx_dep_glm)
    endif()
    if(NOT TARGET glm)
        add_library(glm ALIAS mgfx_dep_glm)
    endif()

    set(MGFX_GLM_PROVIDER "${_source}" CACHE INTERNAL "Resolved GLM provider")
    message(STATUS "mGFX dependency: GLM -> ${_source}")
endfunction()

function(mgfx_resolve_stb)
    if(TARGET mGFX::dep_stb)
        return()
    endif()

    set(_source "")
    if(NOT MGFX_DEPENDENCY_PROVIDER STREQUAL "FETCH")
        find_path(MGFX_STB_INCLUDE_DIR stb_truetype.h PATH_SUFFIXES stb)
        if(MGFX_STB_INCLUDE_DIR AND NOT EXISTS "${MGFX_STB_INCLUDE_DIR}/stb_image.h")
            message(FATAL_ERROR "mGFX requires stb_image.h alongside stb_truetype.h in ${MGFX_STB_INCLUDE_DIR}")
        endif()
        if(MGFX_STB_INCLUDE_DIR)
            set(_source SYSTEM)
        endif()
    endif()

    if(NOT _source)
        if(MGFX_DEPENDENCY_PROVIDER STREQUAL "SYSTEM")
            _mgfx_dep_system_failure("stb"
                "Expected a header tree containing stb_truetype.h (often /usr/include/stb).")
        endif()
        FetchContent_Declare(
            stb
            GIT_REPOSITORY https://github.com/nothings/stb.git
            # Pin a commit rather than 'master' so a clean build is repeatable.
            GIT_TAG        f0569113c93ad095470c54bf34a17b36646bbbb5
            GIT_SHALLOW    FALSE
        )
        FetchContent_MakeAvailable(stb)
        set(MGFX_STB_INCLUDE_DIR "${stb_SOURCE_DIR}")
        set(_source FETCH)
    endif()

    _mgfx_dep_make_interface(mgfx_dep_stb mGFX::dep_stb)
    target_include_directories(mgfx_dep_stb SYSTEM INTERFACE
        "${MGFX_STB_INCLUDE_DIR}")
    set(MGFX_STB_PROVIDER "${_source}" CACHE INTERNAL "Resolved stb provider")
    message(STATUS "mGFX dependency: stb -> ${_source}")
endfunction()

function(mgfx_resolve_mikktspace)
    if(TARGET mGFX::dep_mikktspace)
        return()
    endif()
    set(_source "")
    if(NOT MGFX_DEPENDENCY_PROVIDER STREQUAL "FETCH")
        find_path(MGFX_MIKKTSPACE_INCLUDE_DIR mikktspace.h)
        find_library(MGFX_MIKKTSPACE_LIBRARY NAMES mikktspace MikkTSpace)
        if(MGFX_MIKKTSPACE_INCLUDE_DIR AND MGFX_MIKKTSPACE_LIBRARY)
            add_library(mgfx_mikktspace_system UNKNOWN IMPORTED)
            set_target_properties(mgfx_mikktspace_system PROPERTIES
                IMPORTED_LOCATION "${MGFX_MIKKTSPACE_LIBRARY}"
                INTERFACE_INCLUDE_DIRECTORIES "${MGFX_MIKKTSPACE_INCLUDE_DIR}")
            set(_source SYSTEM)
        endif()
    endif()
    if(NOT _source)
        if(MGFX_DEPENDENCY_PROVIDER STREQUAL "SYSTEM")
            _mgfx_dep_system_failure("MikkTSpace" "Expected mikktspace.h and a MikkTSpace library.")
        endif()
        FetchContent_Declare(mikktspace
            GIT_REPOSITORY https://github.com/mmikk/MikkTSpace.git
            GIT_TAG 3e895b49d05ea07e4c2133156cfa94369e19e409)
        FetchContent_MakeAvailable(mikktspace)
        add_library(mgfx_mikktspace STATIC "${mikktspace_SOURCE_DIR}/mikktspace.c")
        target_include_directories(mgfx_mikktspace PUBLIC "${mikktspace_SOURCE_DIR}")
        set(_source FETCH)
    endif()
    _mgfx_dep_make_interface(mgfx_dep_mikktspace mGFX::dep_mikktspace)
    if(_source STREQUAL "SYSTEM")
        target_link_libraries(mgfx_dep_mikktspace INTERFACE mgfx_mikktspace_system)
    else()
        target_link_libraries(mgfx_dep_mikktspace INTERFACE mgfx_mikktspace)
    endif()
    set(MGFX_MIKKTSPACE_PROVIDER "${_source}" CACHE INTERNAL "Resolved MikkTSpace provider" FORCE)
    message(STATUS "mGFX dependency: MikkTSpace -> ${_source}")
endfunction()

function(mgfx_resolve_tinygltf)
    if(TARGET mGFX::dep_tinygltf)
        return()
    endif()

    set(_source "")
    if(NOT MGFX_DEPENDENCY_PROVIDER STREQUAL "FETCH")
        # GLTFLoader owns TINYGLTF_IMPLEMENTATION, so link no package library
        # that might contain a second copy of those symbols.
        find_path(MGFX_TINYGLTF_INCLUDE_DIR tiny_gltf.h)
        find_path(MGFX_TINYGLTF_JSON_INCLUDE_DIR json.hpp
            HINTS "${MGFX_TINYGLTF_INCLUDE_DIR}" PATH_SUFFIXES nlohmann)
        if(MGFX_TINYGLTF_INCLUDE_DIR AND MGFX_TINYGLTF_JSON_INCLUDE_DIR)
            set(_source SYSTEM)
        endif()
    endif()

    if(NOT _source)
        if(MGFX_DEPENDENCY_PROVIDER STREQUAL "SYSTEM")
            _mgfx_dep_system_failure("tinygltf"
                "Expected tiny_gltf.h and json.hpp (bundled or nlohmann) header trees.")
        endif()
        # We consume the header directly and own the single implementation TU.
        set(TINYGLTF_HEADER_ONLY ON CACHE INTERNAL "")
        set(TINYGLTF_INSTALL OFF CACHE INTERNAL "")
        set(TINYGLTF_BUILD_LOADER_EXAMPLE OFF CACHE INTERNAL "")
        set(TINYGLTF_BUILD_GL_EXAMPLES OFF CACHE INTERNAL "")
        set(TINYGLTF_BUILD_VALIDATOR_EXAMPLE OFF CACHE INTERNAL "")
        set(TINYGLTF_BUILD_BUILDER_EXAMPLE OFF CACHE INTERNAL "")
        FetchContent_Declare(
            tinygltf
            GIT_REPOSITORY https://github.com/syoyo/tinygltf.git
            GIT_TAG        v2.9.3
            GIT_SHALLOW    TRUE
        )
        FetchContent_MakeAvailable(tinygltf)
        set(MGFX_TINYGLTF_INCLUDE_DIR "${tinygltf_SOURCE_DIR}")
        set(_source FETCH)
    endif()

    _mgfx_dep_make_interface(mgfx_dep_tinygltf mGFX::dep_tinygltf)
    target_include_directories(mgfx_dep_tinygltf SYSTEM INTERFACE
        "${MGFX_TINYGLTF_INCLUDE_DIR}")
    if(_source STREQUAL "SYSTEM")
        target_include_directories(mgfx_dep_tinygltf SYSTEM INTERFACE
            "${MGFX_TINYGLTF_JSON_INCLUDE_DIR}")
    endif()
    set(MGFX_TINYGLTF_PROVIDER "${_source}" CACHE INTERNAL
        "Resolved tinygltf provider")
    message(STATUS "mGFX dependency: tinygltf -> ${_source}")
endfunction()

function(mgfx_resolve_spirv_reflect)
    if(TARGET mGFX::dep_spirv_reflect)
        return()
    endif()

    set(_source "")
    set(_candidate "")
    if(NOT MGFX_DEPENDENCY_PROVIDER STREQUAL "FETCH")
        find_package(spirv-reflect CONFIG QUIET)
        foreach(_target spirv-reflect-static spirv-reflect-shared spirv-reflect)
            if(TARGET ${_target})
                set(_candidate ${_target})
                break()
            endif()
        endforeach()
        if(NOT _candidate)
            find_path(MGFX_SPIRV_REFLECT_INCLUDE_DIR spirv_reflect.h)
            find_library(MGFX_SPIRV_REFLECT_LIBRARY
                NAMES spirv-reflect-static spirv-reflect)
            if(MGFX_SPIRV_REFLECT_INCLUDE_DIR AND MGFX_SPIRV_REFLECT_LIBRARY)
                add_library(mgfx_dep_spirv_reflect_system UNKNOWN IMPORTED)
                set_target_properties(mgfx_dep_spirv_reflect_system PROPERTIES
                    IMPORTED_LOCATION "${MGFX_SPIRV_REFLECT_LIBRARY}"
                    INTERFACE_INCLUDE_DIRECTORIES "${MGFX_SPIRV_REFLECT_INCLUDE_DIR}")
                set(_candidate mgfx_dep_spirv_reflect_system)
            endif()
        endif()
        if(_candidate)
            set(_source SYSTEM)
        endif()
    endif()

    if(NOT _source)
        if(MGFX_DEPENDENCY_PROVIDER STREQUAL "SYSTEM")
            _mgfx_dep_system_failure("SPIRV-Reflect"
                "Expected a CMake target/package or spirv_reflect.h plus a spirv-reflect library.")
        endif()
        set(SPIRV_REFLECT_EXECUTABLE OFF CACHE INTERNAL "")
        set(SPIRV_REFLECT_STATIC_LIB ON CACHE INTERNAL "")
        set(SPIRV_REFLECT_BUILD_TESTS OFF CACHE INTERNAL "")
        set(SPIRV_REFLECT_EXAMPLES OFF CACHE INTERNAL "")
        FetchContent_Declare(
            spirv_reflect
            GIT_REPOSITORY https://github.com/KhronosGroup/SPIRV-Reflect.git
            GIT_TAG        9137a7e529e4e911a4dbd63f1ce71e4b3e8f4cfc
        )
        FetchContent_MakeAvailable(spirv_reflect)
        if(NOT TARGET spirv-reflect-static)
            message(FATAL_ERROR "Fetched SPIRV-Reflect did not expose spirv-reflect-static")
        endif()
        set(_candidate spirv-reflect-static)
        set(_source FETCH)
    endif()

    _mgfx_dep_make_interface(mgfx_dep_spirv_reflect mGFX::dep_spirv_reflect)
    target_link_libraries(mgfx_dep_spirv_reflect INTERFACE ${_candidate})
    set(MGFX_SPIRV_REFLECT_PROVIDER "${_source}" CACHE INTERNAL
        "Resolved SPIRV-Reflect provider")
    message(STATUS "mGFX dependency: SPIRV-Reflect -> ${_source}")
endfunction()
