cmake_minimum_required(VERSION 3.24)
project(MiniDojo LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(MGFX_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../mGFX" CACHE PATH "External mGFX source checkout")
if(NOT EXISTS "${MGFX_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Supply -DMGFX_SOURCE_DIR=/path/to/mGFX; renderer source is intentionally excluded")
endif()
foreach(flag BUILD_TESTS BUILD_DEMO BUILD_ENGINE_MINIMAL BUILD_ANDROID_POST_SHADERS
        ENABLE_XR USE_USD ENABLE_PROC2A ENABLE_PROC2B BUILD_EPI_INTEGRATION
        BUILD_SCULPTURE_DOMAIN ENABLE_NATURE_RECIPE ENABLE_NATURE_MATERIAL)
    set(MGFX_${flag} OFF CACHE BOOL "Minimal viewer" FORCE)
endforeach()
add_subdirectory("${MGFX_SOURCE_DIR}" renderer EXCLUDE_FROM_ALL)
add_executable(mini-dojo src/main.cpp)
target_link_libraries(mini-dojo PRIVATE mGFX::vk)
set_target_properties(mini-dojo PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
add_dependencies(mini-dojo mgfx_shaders)
add_custom_command(TARGET mini-dojo POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_BINARY_DIR}/renderer/shaders"
            "$<TARGET_FILE_DIR:mini-dojo>/shaders")
