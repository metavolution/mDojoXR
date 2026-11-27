# demo/weather_showcase/CMakeLists.txt
cmake_minimum_required(VERSION 3.20)

add_executable(mgfx_demo_weather_showcase main.cpp)
target_compile_features(mgfx_demo_weather_showcase PRIVATE cxx_std_23)

target_link_libraries(mgfx_demo_weather_showcase PRIVATE mgfx_vk mgfx_scene glm::glm)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(mgfx_demo_weather_showcase PRIVATE -Wall -Wextra)
endif()

# Provide the shader and font dir for the demo to run anywhere
target_compile_definitions(mgfx_demo_weather_showcase PRIVATE
    MGFX_DEMO_SHADER_DIR="${CMAKE_SOURCE_DIR}/shaders"
    MGFX_DEMO_FONT_PATH="${CMAKE_SOURCE_DIR}/assets/fonts/Inter-Medium.ttf"
    MGFX_DEMO_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets"
)
