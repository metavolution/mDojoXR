include_guard(GLOBAL)

if(MGFX_ENABLE_SHADER_BUILD_RECEIPTS)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
endif()

# Quote individual argv elements without shell parsing or generator expression
# expansion. The request is the exact invocation, not a reconstructed command.
function(_mgfx_shader_json_string output value)
    string(REPLACE "\\" "\\\\" value "${value}")
    string(REPLACE "\"" "\\\"" value "${value}")
    string(REPLACE "\n" "\\n" value "${value}")
    string(REPLACE "\r" "\\r" value "${value}")
    string(REPLACE "\t" "\\t" value "${value}")
    set(${output} "\"${value}\"" PARENT_SCOPE)
endfunction()

# Each shader output owns its compiler-discovered transitive dependencies.
function(mgfx_compile_shader)
    cmake_parse_arguments(PARSE_ARGV 0 shader "" "SOURCE;OUTPUT;COMMENT;OUT_RECEIPT"
                          "DEFINITIONS;INCLUDE_DIRECTORIES")
    if(shader_UNPARSED_ARGUMENTS OR NOT shader_SOURCE OR NOT shader_OUTPUT OR
       NOT shader_COMMENT)
        message(FATAL_ERROR "mgfx_compile_shader requires SOURCE, OUTPUT and COMMENT")
    endif()

    # Emit relative prerequisite paths from the binary directory, the base
    # CMake uses when interpreting DEPFILE. This also avoids embedding spaces
    # from a shared source/build ancestor in compiler-produced prerequisites.
    file(RELATIVE_PATH shader_source "${CMAKE_CURRENT_BINARY_DIR}" "${shader_SOURCE}")
    # glslc does not Make-escape prerequisite paths in its depfile. Input
    # roots and included filenames therefore cannot contain these characters.
    if(shader_source MATCHES "[ \t#$]")
        message(FATAL_ERROR "glslc depfiles cannot represent shader source path: ${shader_source}")
    endif()
    set(shader_args "")
    foreach(definition IN LISTS shader_DEFINITIONS)
        list(APPEND shader_args "-D${definition}")
    endforeach()
    foreach(include_dir IN LISTS shader_INCLUDE_DIRECTORIES)
        file(RELATIVE_PATH relative_include "${CMAKE_CURRENT_BINARY_DIR}" "${include_dir}")
        if(relative_include MATCHES "[ \t#$]")
            message(FATAL_ERROR "glslc depfiles cannot represent shader include path: ${relative_include}")
        endif()
        list(APPEND shader_args -I "${relative_include}")
    endforeach()

    # glslc's -MT writes its argument verbatim rather than Make-escaping it.
    set(dep_target "${shader_OUTPUT}")
    string(REPLACE "\\" "\\\\" dep_target "${dep_target}")
    string(REPLACE "$" "$$" dep_target "${dep_target}")
    string(REPLACE "#" "\\#" dep_target "${dep_target}")
    string(REPLACE " " "\\ " dep_target "${dep_target}")
    set(depfile "${shader_OUTPUT}.d")
    set(compiler_arguments -O --target-env=vulkan1.3 ${shader_args}
        -MD -MF "${depfile}" -MT "${dep_target}"
        "${shader_source}" -o "${shader_OUTPUT}")
    set(outputs "${shader_OUTPUT}")
    set(dependencies "${shader_SOURCE}")
    set(command "${Vulkan_GLSLC_EXECUTABLE}" ${compiler_arguments})
    set(receipt "")
    if(MGFX_ENABLE_SHADER_BUILD_RECEIPTS)
        set(request "{\"version\":1}")
        foreach(key IN ITEMS compiler working_directory source output depfile)
            if(key STREQUAL "compiler")
                set(value "${Vulkan_GLSLC_EXECUTABLE}")
            elseif(key STREQUAL "working_directory")
                set(value "${CMAKE_CURRENT_BINARY_DIR}")
            elseif(key STREQUAL "source")
                set(value "${shader_SOURCE}")
            elseif(key STREQUAL "output")
                set(value "${shader_OUTPUT}")
            else()
                set(value "${depfile}")
            endif()
            _mgfx_shader_json_string(quoted "${value}")
            string(JSON request SET "${request}" "${key}" "${quoted}")
        endforeach()
        set(arguments "[]")
        set(index 0)
        foreach(argument IN LISTS compiler_arguments)
            _mgfx_shader_json_string(quoted "${argument}")
            string(JSON arguments SET "${arguments}" ${index} "${quoted}")
            math(EXPR index "${index} + 1")
        endforeach()
        string(JSON request SET "${request}" arguments "${arguments}")
        set(request_file "${shader_OUTPUT}.request.json")
        # Only rewrite changed requests; no generator expressions in argv.
        file(CONFIGURE OUTPUT "${request_file}" CONTENT "@request@\n" @ONLY)
        set(tool "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools/shader_build_receipt.py")
        set(command "${Python3_EXECUTABLE}" "${tool}" compile --request "${request_file}")
        set(receipt "${shader_OUTPUT}.build.json")
        list(APPEND outputs "${receipt}")
        list(APPEND dependencies "${request_file}" "${tool}" "${Vulkan_GLSLC_EXECUTABLE}")
    endif()
    if(shader_OUT_RECEIPT)
        # Targets must depend on this second OUTPUT as well, so Make also
        # rebuilds a deleted receipt when the SPIR-V file still exists.
        set(${shader_OUT_RECEIPT} "${receipt}" PARENT_SCOPE)
    endif()
    add_custom_command(
        OUTPUT ${outputs}
        COMMAND ${command}
        DEPENDS ${dependencies}
        DEPFILE "${depfile}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
        COMMENT "${shader_COMMENT}"
        VERBATIM)
endfunction()
