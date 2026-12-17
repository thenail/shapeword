add_library(shapeword_viewer
    src/camera.cpp
    src/gl.cpp
    src/renderer.cpp
    src/viewer.cpp)
add_library(shapeword::viewer ALIAS shapeword_viewer)

target_include_directories(shapeword_viewer
    PUBLIC include
    PRIVATE src)
target_link_libraries(shapeword_viewer
    PUBLIC shapeword::core
    PRIVATE shapeword::io shapeword::ops glfw)
target_compile_definitions(shapeword_viewer PRIVATE GLFW_INCLUDE_NONE)
shapeword_configure_target(shapeword_viewer)
