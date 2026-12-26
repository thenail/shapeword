if(EMSCRIPTEN)
    # No Vulkan in a browser: the processor renders.
    set(_gpu_sources src/gpu_none.cpp)
else()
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
    set(_gpu_sources src/gpu.cpp ${_trace_spirv})
endif()

add_library(shapeword_render
    src/bloom.cpp
    src/denoise.cpp
    src/network.cpp
    src/oidn.cpp
    src/path_tracer.cpp
    ${_gpu_sources})
add_library(shapeword::render ALIAS shapeword_render)

target_include_directories(shapeword_render
    PUBLIC include
    PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(shapeword_render
    PUBLIC shapeword::core
    PRIVATE shapeword::ops)
if(NOT EMSCRIPTEN)
    target_link_libraries(shapeword_render PRIVATE volk::volk ${CMAKE_DL_LIBS})  # dl: Open Image Denoise, if the user has it
endif()
shapeword_configure_target(shapeword_render)
if(NOT SHAPEWORD_SMALL)
    # The noise filter's weights, kept in the program as an array of 8 bytes each (the first is the highest).
    set(_weights ${PROJECT_SOURCE_DIR}/third_party/oidn-weights/rt_hdr_alb_nrm.tza)
    set(_weights_header ${CMAKE_CURRENT_BINARY_DIR}/generated/network_weights.h)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_weights})
    if(NOT EXISTS ${_weights_header} OR ${_weights} IS_NEWER_THAN ${_weights_header})
        file(READ ${_weights} _hex HEX)
        string(REGEX REPLACE "(................)" "0x\\1,\n" _hex "${_hex}")
        file(WRITE ${_weights_header} "#pragma once\n#include <cstdint>\nstatic const std::uint64_t kNetworkWeights[] = {\n${_hex}};\n")
        unset(_hex)
    endif()
    target_compile_definitions(shapeword_render PRIVATE SHAPEWORD_NETWORK_WEIGHTS)
endif()
if(SHAPEWORD_SMALL)
    target_compile_options(shapeword_render PRIVATE -O2)
endif()
