add_library(shapeword_render
    src/denoise.cpp
    src/path_tracer.cpp)
add_library(shapeword::render ALIAS shapeword_render)

target_include_directories(shapeword_render PUBLIC include)
target_link_libraries(shapeword_render
    PUBLIC shapeword::core
    PRIVATE shapeword::ops)
shapeword_configure_target(shapeword_render)
