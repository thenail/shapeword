# The WebAssembly module and the JavaScript around it, together in build/wasm/dist.
set(_dist "${CMAKE_BINARY_DIR}/dist")

add_executable(shapeword_wasm bindings.cpp)
target_link_libraries(shapeword_wasm PRIVATE shapeword::commands shapeword::io)
shapeword_configure_target(shapeword_wasm)
set_target_properties(shapeword_wasm PROPERTIES
    OUTPUT_NAME shapeword-core
    SUFFIX .mjs
    RUNTIME_OUTPUT_DIRECTORY "${_dist}")
target_link_options(shapeword_wasm PRIVATE
    -lembind
    -sMODULARIZE=1
    -sEXPORT_ES6=1
    -sENVIRONMENT=web,worker,node
    -sALLOW_MEMORY_GROWTH=1
    -sMAXIMUM_MEMORY=4GB
    -sSTACK_SIZE=8MB  # the default 64 KB is too little for the recursive mesh code
    -sFORCE_FILESYSTEM=1
    -sEXPORTED_RUNTIME_METHODS=FS)

add_custom_target(shapeword_wasm_js ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/shapeword.js" "${CMAKE_CURRENT_SOURCE_DIR}/shapeword-worker.js" "${_dist}"
    DEPENDS shapeword_wasm)

if(SHAPEWORD_BUILD_TESTS)
    add_test(NAME shapeword_wasm_module
        COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} "${CMAKE_CURRENT_SOURCE_DIR}/test.mjs" "${_dist}" "${PROJECT_SOURCE_DIR}")
endif()
