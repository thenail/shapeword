# Puts the core built with threads next to the other one, if there is one: cmake -DFROM=... -DTO=... -P copy_threads.cmake
if(EXISTS "${FROM}/shapeword-core.wasm")
    file(MAKE_DIRECTORY "${TO}")
    file(COPY "${FROM}/shapeword-core.js" "${FROM}/shapeword-core.wasm" DESTINATION "${TO}")
else()
    message(STATUS "The demo page renders on one core: build preset wasm-threads first to give it more")
endif()
