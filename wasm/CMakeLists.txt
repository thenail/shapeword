# The WebAssembly module and the JavaScript around it, together in build/wasm/dist.
set(_dist "${CMAKE_BINARY_DIR}/dist")

add_executable(shapeword_wasm bindings.cpp)
target_link_libraries(shapeword_wasm PRIVATE shapeword::commands shapeword::io)
shapeword_configure_target(shapeword_wasm)
set_target_properties(shapeword_wasm PROPERTIES
    OUTPUT_NAME shapeword-core
    SUFFIX .js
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
if(SHAPEWORD_WASM_THREADS)
    # The threads are there from the start: one that is only made when asked for waits for the calling thread to be
    # idle, which it is not while it waits for them. Past these, starting one fails instead of waiting forever.
    target_link_options(shapeword_wasm PRIVATE
        "-sPTHREAD_POOL_SIZE=globalThis.navigator?.hardwareConcurrency??4"
        -sPTHREAD_POOL_SIZE_STRICT=2
        -Wno-pthreads-mem-growth)
endif()

add_custom_target(shapeword_wasm_js ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/shapeword.js" "${CMAKE_CURRENT_SOURCE_DIR}/shapeword-worker.js" "${_dist}"
    DEPENDS shapeword_wasm)

option(SHAPEWORD_BUILD_DEMO "Put together the demo page in build/wasm/demo" ON)
if(SHAPEWORD_BUILD_DEMO)
    # Everything the page needs is copied next to it, so it runs from any static host. three.js (MIT)
    # draws the scene; DejaVu Sans is the font create_text starts with.
    FetchContent_Declare(three
        URL https://registry.npmjs.org/three/-/three-0.188.0.tgz
        URL_HASH SHA512=19a8af9aa8006a772177925cc37a95d8163a1f05a3909b180c8b86ecc1c534089516aac9263814b5947ec1f08d3487e859bee9146708e67cb0cdf7b2bc26a662)
    FetchContent_Declare(dejavu
        URL https://registry.npmjs.org/dejavu-fonts-ttf/-/dejavu-fonts-ttf-2.37.3.tgz
        URL_HASH SHA512=7f585dee325b7906b5556730f8ad8aad35d2e74cd331a1e9542e1720a26935c0de611e5a8ccb63fe22e540360dbcb38a6a6501dc04555427fbf65370355ced49)
    FetchContent_MakeAvailable(three dejavu)
    set(_demo "${CMAKE_BINARY_DIR}/demo")
    set(_page "${CMAKE_CURRENT_SOURCE_DIR}/demo")
    set(_addons "${three_SOURCE_DIR}/examples/jsm")
    add_custom_target(shapeword_wasm_demo ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_demo}/three/addons/controls" "${_demo}/three/addons/environments"
            "${_demo}/three/addons/loaders" "${_demo}/three/addons/utils" "${_demo}/fonts"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_page}/index.html" "${_page}/spectrum.css" "${_page}/demo.css" "${_page}/demo.js"
            "${_page}/view.js" "${_page}/webmcp.js" "${_demo}"
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${_dist}" "${_demo}/shapeword"
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${_page}/scenes" "${_demo}/scenes"
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${_page}/pictures" "${_demo}/pictures"
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${_page}/fonts" "${_demo}/fonts"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${three_SOURCE_DIR}/build/three.module.js"
            "${three_SOURCE_DIR}/build/three.core.js" "${three_SOURCE_DIR}/LICENSE" "${_demo}/three"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_addons}/controls/OrbitControls.js" "${_demo}/three/addons/controls"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_addons}/environments/RoomEnvironment.js" "${_demo}/three/addons/environments"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_addons}/loaders/GLTFLoader.js" "${_demo}/three/addons/loaders"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_addons}/utils/BufferGeometryUtils.js" "${_addons}/utils/SkeletonUtils.js"
            "${_demo}/three/addons/utils"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${dejavu_SOURCE_DIR}/ttf/DejaVuSans.ttf" "${dejavu_SOURCE_DIR}/LICENSE" "${_demo}/fonts"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md" "${_demo}"
        # The core with threads, when preset "wasm-threads" has been built.
        COMMAND ${CMAKE_COMMAND} "-DFROM=${PROJECT_SOURCE_DIR}/build/wasm-threads/dist" "-DTO=${_demo}/shapeword/threads"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/copy_threads.cmake"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_page}/_headers" "${_demo}"
        VERBATIM)
    add_dependencies(shapeword_wasm_demo shapeword_wasm_js)
endif()

if(SHAPEWORD_BUILD_TESTS)
    add_test(NAME shapeword_wasm_module
        COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} "${CMAKE_CURRENT_SOURCE_DIR}/test.mjs" "${_dist}" "${PROJECT_SOURCE_DIR}")
endif()
