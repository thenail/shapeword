add_library(shapeword_ops
    src/bevel.cpp
    src/body.cpp
    src/bvh.cpp
    src/camera_sight.cpp
    src/cloth.cpp
    src/deform.cpp
    src/explode.cpp
    src/face_edit.cpp
    src/furniture.cpp
    src/generators.cpp
    src/loft.cpp
    src/sparse_cholesky.cpp
    src/hair.cpp
    src/boolean.cpp
    src/mesh_tools.cpp
    src/modifiers.cpp
    src/material_graph.cpp
    src/pattern.cpp
    src/physics.cpp
    src/plants.cpp
    src/pointing.cpp
    src/primitives.cpp
    src/print_check.cpp
    src/remesh.cpp
    src/sculpt.cpp
    src/rounded_extrude.cpp
    src/scene_check.cpp
    src/scene_query.cpp
    src/shapes.cpp
    src/skin.cpp
    src/subdivide.cpp
    src/tangents.cpp
    src/sweep.cpp
    src/terrain.cpp
    src/text.cpp
    src/uv_project.cpp)
add_library(shapeword::ops ALIAS shapeword_ops)

target_include_directories(shapeword_ops PUBLIC include)
target_include_directories(shapeword_ops SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/stb)
target_link_libraries(shapeword_ops
    PUBLIC shapeword::core
    PRIVATE manifold mikktspace nlohmann_json::nlohmann_json)
shapeword_configure_target(shapeword_ops)
