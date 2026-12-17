add_library(shapeword_io
    src/fonts.cpp
    src/gltf.cpp
    src/gltf_import.cpp
    src/mesh_files.cpp
    src/image.cpp
    src/gif.cpp
    src/png.cpp
    src/scene_file.cpp)
add_library(shapeword::io ALIAS shapeword_io)

target_include_directories(shapeword_io PUBLIC include)
target_include_directories(shapeword_io SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/stb)
target_link_libraries(shapeword_io
    PUBLIC shapeword::core
    PRIVATE shapeword::ops nlohmann_json::nlohmann_json)
shapeword_configure_target(shapeword_io)
