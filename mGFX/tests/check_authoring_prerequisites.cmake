# Standalone host fixtures invoke g++ directly, independent of CMake's compiler.
find_program(AUTHORING_GXX NAMES g++)
if(NOT AUTHORING_GXX)
    message(FATAL_ERROR "g++ is required by the authoring host contract fixtures")
endif()
if(NOT EXISTS "${GENERATED_INCLUDE}/epi/transform/generated_inner_math.hpp")
    message(FATAL_ERROR "Generated math header missing; build the authoring test preset first: ${GENERATED_INCLUDE}")
endif()
