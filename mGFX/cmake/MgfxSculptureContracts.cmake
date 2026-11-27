# Device-free sculpture contracts for hosts that do not need the renderer or
# the parent epiC runtime. These are build-tree targets.
include_guard(GLOBAL)

function(mgfx_add_sculpture_resources)
    if(NOT TARGET epiC::sculpt_resources)
        if(NOT TARGET mgfx_epi_sculpt_resources)
            get_filename_component(_sculpture_dir
                "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../3dEpiSculpTMorph" ABSOLUTE)
            add_library(mgfx_epi_sculpt_resources STATIC
                "${_sculpture_dir}/SculptureResourcePaths.cpp")
            target_include_directories(mgfx_epi_sculpt_resources PUBLIC "${_sculpture_dir}")
            target_compile_features(mgfx_epi_sculpt_resources PUBLIC cxx_std_23)
        endif()
        add_library(epiC::sculpt_resources ALIAS mgfx_epi_sculpt_resources)
    endif()
endfunction()

function(mgfx_add_sculpture_contracts)
    get_filename_component(_sculpture_dir
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../3dEpiSculpTMorph" ABSOLUTE)

    if(NOT TARGET epiC::recursive_hopf_math)
        if(NOT TARGET mgfx_epi_recursive_hopf_math)
            add_library(mgfx_epi_recursive_hopf_math STATIC
                "${_sculpture_dir}/RecursiveHopfTorusMath.cpp"
                "${_sculpture_dir}/RecursiveHopfTorusPersistence.cpp"
                "${_sculpture_dir}/RecursiveHopfTorusGpuAbi.cpp")
            target_include_directories(mgfx_epi_recursive_hopf_math PUBLIC "${_sculpture_dir}")
            target_compile_features(mgfx_epi_recursive_hopf_math PUBLIC cxx_std_23)
        endif()
        add_library(epiC::recursive_hopf_math ALIAS mgfx_epi_recursive_hopf_math)
    endif()

    if(NOT TARGET epiC::sculpt_gpu_abi)
        if(NOT TARGET mgfx_epi_sculpt_gpu_abi)
            add_library(mgfx_epi_sculpt_gpu_abi STATIC
                "${_sculpture_dir}/SculptureGpuAbi.cpp"
                "${_sculpture_dir}/SculptureWorldGpuAbi.cpp")
            target_include_directories(mgfx_epi_sculpt_gpu_abi PUBLIC "${_sculpture_dir}")
            target_compile_features(mgfx_epi_sculpt_gpu_abi PUBLIC cxx_std_23)
        endif()
        add_library(epiC::sculpt_gpu_abi ALIAS mgfx_epi_sculpt_gpu_abi)
    endif()

    mgfx_add_sculpture_resources()
endfunction()
