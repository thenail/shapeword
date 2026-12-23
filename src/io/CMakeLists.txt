add_library(shapeword_io
    src/fonts.cpp
    src/gltf.cpp
    src/gltf_import.cpp
    src/fbx_import.cpp
    src/mesh_files.cpp
    src/image.cpp
    src/gif.cpp
    src/png.cpp
    src/scene_file.cpp
    src/three_mf.cpp
    src/zip.cpp
    src/video.cpp)
add_library(shapeword::io ALIAS shapeword_io)

target_include_directories(shapeword_io PUBLIC include)
target_include_directories(shapeword_io SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/stb)
target_link_libraries(shapeword_io
    PUBLIC shapeword::core
    PRIVATE shapeword::ops nlohmann_json::nlohmann_json meshoptimizer draco::draco)
if(WIN32)
    # Media Foundation, part of Windows: the H.264 encoder for .mp4 video.
    target_link_libraries(shapeword_io PRIVATE mfplat mfreadwrite mfuuid ole32)
endif()
shapeword_configure_target(shapeword_io)
