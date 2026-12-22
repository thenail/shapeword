# The GPU renderer's shader, compiled to SPIR-V at build time and kept in the program as an array.
set(_trace_spirv ${CMAKE_CURRENT_BINARY_DIR}/generated/trace_spirv.h)
add_custom_command(
    OUTPUT ${_trace_spirv}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/generated
    COMMAND glslang-standalone -V --target-env vulkan1.1 --vn kTraceSpirv
            -o ${_trace_spirv} ${CMAKE_CURRENT_SOURCE_DIR}/shaders/trace.comp
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/trace.comp glslang-standalone
    COMMENT "Compiling the GPU renderer's shader"
    VERBATIM)

add_library(shapeword_render
    src/denoise.cpp
    src/gpu.cpp
    src/path_tracer.cpp
    ${_trace_spirv})
add_library(shapeword::render ALIAS shapeword_render)

target_include_directories(shapeword_render
    PUBLIC include
    PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(shapeword_render
    PUBLIC shapeword::core
    PRIVATE shapeword::ops volk::volk)
shapeword_configure_target(shapeword_render)
