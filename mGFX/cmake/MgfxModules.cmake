# mGFX/cmake/MgfxModules.cmake
#
# Linux-kernel-inspired compile-time Kconfig module helper for mGFX subsystems.
# Supports declarative `option(...)` registration, DAG dependency propagation
# (disabling an upstream module automatically disables downstream dependents
# that require it while leaving optional soft-dependencies decoupled), and
# compact build-time Kconfig status reporting.

include_guard(GLOBAL)

function(mgfx_kconfig_option OPT_NAME DESCRIPTION DEFAULT_VAL)
    option(${OPT_NAME} "${DESCRIPTION}" ${DEFAULT_VAL})
endfunction()

macro(mgfx_kconfig_require_deps MODULE_OPT)
    if(${MODULE_OPT})
        foreach(_dep IN ITEMS ${ARGN})
            if(NOT ${_dep})
                message(STATUS "mGFX Kconfig: disabling ${MODULE_OPT} because required dependency ${_dep}=OFF")
                set(${MODULE_OPT} OFF)
            endif()
        endforeach()
    endif()
endmacro()
