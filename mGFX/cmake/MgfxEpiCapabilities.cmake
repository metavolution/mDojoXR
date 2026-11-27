# Optional epiC integration capability islands --------------------------------
#
# Keep device/service dependencies out of the semantic sculpture program and
# flagship application targets. The audio target always preserves offline DSP;
# hardware I/O can be compiled out independently. MIDI preserves the semantic
# control-surface mapper even when no ALSA device backend is available.
include_guard(GLOBAL)

function(mgfx_add_epi_audio_capability app_dir)
    if(TARGET mgfx_epi_sculpt_audio)
        return()
    endif()

    add_library(mgfx_epi_sculpt_audio STATIC
        "${app_dir}/SculptureAudio.cpp"
    )
    add_library(epiC::audio ALIAS mgfx_epi_sculpt_audio)
    target_include_directories(mgfx_epi_sculpt_audio PUBLIC "${app_dir}")
    target_compile_features(mgfx_epi_sculpt_audio PUBLIC cxx_std_23)

    if(MGFX_EPI_ENABLE_AUDIO_IO)
        target_compile_definitions(mgfx_epi_sculpt_audio PRIVATE
            EPI_SCULPT_AUDIO_IO_ENABLED=1)
        find_package(Threads REQUIRED)
        target_link_libraries(mgfx_epi_sculpt_audio PRIVATE Threads::Threads)
        if(CMAKE_DL_LIBS)
            target_link_libraries(mgfx_epi_sculpt_audio PRIVATE ${CMAKE_DL_LIBS})
        endif()
        message(STATUS
            "mGFX: epiC audio DSP enabled with optional runtime-loaded hardware I/O")
    else()
        target_compile_definitions(mgfx_epi_sculpt_audio PRIVATE
            EPI_SCULPT_AUDIO_IO_ENABLED=0)
        message(STATUS
            "mGFX: epiC audio hardware I/O disabled; offline DSP/sonification remains available")
    endif()
endfunction()

function(mgfx_add_epi_midi_capability app_dir program_target)
    if(TARGET mgfx_epi_sculpt_midi)
        return()
    endif()

    set(_midi_source "${app_dir}/SculptureMidiServerStub.cpp")
    set(_midi_backend "semantic stub (no device backend)")
    set(_midi_has_alsa OFF)

    if(MGFX_EPI_ENABLE_MIDI AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_package(ALSA QUIET)
        if(ALSA_FOUND)
            set(_midi_source "${app_dir}/SculptureMidiServer.cpp")
            set(_midi_backend "ALSA sequencer")
            set(_midi_has_alsa ON)
        else()
            message(STATUS
                "mGFX: ALSA not found; epiC MIDI device input disabled while semantic MIDI mapping remains available")
        endif()
    elseif(MGFX_EPI_ENABLE_MIDI)
        message(STATUS
            "mGFX: epiC MIDI device input currently has no backend for ${CMAKE_SYSTEM_NAME}; semantic mapping remains available")
    endif()

    add_library(mgfx_epi_sculpt_midi STATIC "${_midi_source}")
    add_library(epiC::midi ALIAS mgfx_epi_sculpt_midi)
    target_include_directories(mgfx_epi_sculpt_midi PUBLIC "${app_dir}")
    target_compile_features(mgfx_epi_sculpt_midi PUBLIC cxx_std_23)
    target_link_libraries(mgfx_epi_sculpt_midi PUBLIC "${program_target}")

    if(_midi_has_alsa)
        find_package(Threads REQUIRED)
        target_link_libraries(mgfx_epi_sculpt_midi PRIVATE ALSA::ALSA Threads::Threads)
    endif()

    message(STATUS "mGFX: epiC MIDI backend: ${_midi_backend}")
endfunction()
