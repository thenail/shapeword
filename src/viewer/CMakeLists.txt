add_library(shapeword_viewer
    src/camera.cpp
    src/follow.cpp
    src/gl.cpp
    src/note.cpp
    src/renderer.cpp
    src/viewer.cpp)
add_library(shapeword::viewer ALIAS shapeword_viewer)

target_include_directories(shapeword_viewer
    PUBLIC include
    PRIVATE src)
target_include_directories(shapeword_viewer SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/stb)
target_link_libraries(shapeword_viewer
    PUBLIC shapeword::core shapeword::ops
    PRIVATE shapeword::io glfw)
target_compile_definitions(shapeword_viewer PRIVATE GLFW_INCLUDE_NONE)
shapeword_configure_target(shapeword_viewer)
