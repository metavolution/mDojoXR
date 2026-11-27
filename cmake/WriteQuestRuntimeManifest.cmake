# Generate the immutable APK runtime manifest consumed by QuestRuntimeAssets.
cmake_minimum_required(VERSION 3.20)
#
# Inputs:
#   ROOT   - staged runtime tree containing shaders/ and assets/
#   OUTPUT - manifest.txt path (normally ROOT/manifest.txt)
#
# Each listed file contributes its content SHA-256 to one aggregate content id.
# Runtime uses this id as an extraction-generation marker and recomputes the
# same aggregate over cached bytes before reuse and after extraction.

if(NOT DEFINED ROOT OR NOT IS_DIRECTORY "${ROOT}")
    message(FATAL_ERROR "WriteQuestRuntimeManifest: ROOT is missing or not a directory")
endif()
if(NOT DEFINED OUTPUT OR OUTPUT STREQUAL "")
    message(FATAL_ERROR "WriteQuestRuntimeManifest: OUTPUT is required")
endif()

if(DEFINED PROC2A_MANIFEST AND NOT PROC2A_MANIFEST STREQUAL "")
    if(NOT EXISTS "${PROC2A_MANIFEST}")
        message(FATAL_ERROR "Procedural 2A capability manifest is missing")
    endif()
    file(MAKE_DIRECTORY "${ROOT}/assets/procedural2A")
    configure_file("${PROC2A_MANIFEST}" "${ROOT}/assets/procedural2A/capabilities.json" COPYONLY)
endif()
if(DEFINED PROC2B_MANIFEST AND NOT PROC2B_MANIFEST STREQUAL "")
    if(NOT EXISTS "${PROC2B_MANIFEST}")
        message(FATAL_ERROR "Procedural 2B capability manifest is missing")
    endif()
    file(MAKE_DIRECTORY "${ROOT}/assets/procedural2B")
    configure_file("${PROC2B_MANIFEST}" "${ROOT}/assets/procedural2B/capabilities.json" COPYONLY)
endif()
if(DEFINED PROC2A_CONTEMPLATIVE_MANIFEST AND NOT PROC2A_CONTEMPLATIVE_MANIFEST STREQUAL "")
    if(NOT EXISTS "${PROC2A_CONTEMPLATIVE_MANIFEST}" OR
       NOT DEFINED PROC2A_MANIFEST OR PROC2A_MANIFEST STREQUAL "")
        message(FATAL_ERROR "Contemplative adapter requires its declaration and Procedural 2A manifest")
    endif()
    file(MAKE_DIRECTORY "${ROOT}/assets/procedural2A")
    configure_file("${PROC2A_CONTEMPLATIVE_MANIFEST}"
        "${ROOT}/assets/procedural2A/contemplative.json" COPYONLY)
else()
    # The writer can also be invoked on a reused stage outside the clean APK
    # target. An omitted adapter must never retain an older availability claim.
    file(REMOVE "${ROOT}/assets/procedural2A/contemplative.json")
endif()
# The opt-in static artifact enters the manifest before its aggregate hash.
# A reused stage must not retain an asset when the option is later disabled.







file(GLOB_RECURSE _files LIST_DIRECTORIES FALSE RELATIVE "${ROOT}" "${ROOT}/*")
list(REMOVE_ITEM _files "manifest.txt")
list(SORT _files)
if(NOT _files)
    message(FATAL_ERROR "WriteQuestRuntimeManifest: runtime tree contains no files")
endif()

set(_digest_input "")
set(_path_lines "")
foreach(_relative IN LISTS _files)
    file(SHA256 "${ROOT}/${_relative}" _sha)
    string(APPEND _digest_input "${_relative}\n${_sha}\n")
    string(APPEND _path_lines "${_relative}\n")
endforeach()
string(SHA256 _content_id "${_digest_input}")

file(WRITE "${OUTPUT}"
    "mdojoxr-runtime-v1\n"
    "id ${_content_id}\n"
    "${_path_lines}")
