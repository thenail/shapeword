add_library(shapeword_mcp
    src/base64.cpp
    src/server.cpp)
add_library(shapeword::mcp ALIAS shapeword_mcp)

target_include_directories(shapeword_mcp PUBLIC include)
target_link_libraries(shapeword_mcp PUBLIC nlohmann_json::nlohmann_json)
shapeword_configure_target(shapeword_mcp)
