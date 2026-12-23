add_library(shapeword_core
    src/animation.cpp
    src/ik.cpp
    src/job.cpp
    src/display.cpp
    src/exposure.cpp
    src/mesh.cpp
    src/path.cpp
    src/transform.cpp
    src/scene.cpp
    src/shape_keys.cpp
    src/skin.cpp
    src/sky.cpp)
add_library(shapeword::core ALIAS shapeword_core)

target_include_directories(shapeword_core PUBLIC include)
target_link_libraries(shapeword_core PUBLIC glm::glm Threads::Threads)
shapeword_configure_target(shapeword_core)
