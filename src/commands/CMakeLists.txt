add_library(shapeword_commands
    src/animation_commands.cpp
    src/args.cpp
    src/command_processor.cpp
    src/file_commands.cpp
    src/formula.cpp
    src/frames.cpp
    src/body_commands.cpp
    src/generator_commands.cpp
    src/layout_commands.cpp
    src/render_commands.cpp
    src/modeling_commands.cpp
    src/lighting_commands.cpp
    src/modifier_commands.cpp
    src/present_commands.cpp
    src/rig_commands.cpp
    src/click_commands.cpp
    src/clip_commands.cpp
    src/cloth_commands.cpp
    src/shape_commands.cpp
    src/room.cpp
    src/room_faults.cpp
    src/room_light.cpp
    src/rules.cpp
    src/scene_commands.cpp
    src/second_look.cpp
    src/recipe_commands.cpp
    src/relation_commands.cpp
    src/document_commands.cpp
    src/help_commands.cpp)
add_library(shapeword::commands ALIAS shapeword_commands)

target_include_directories(shapeword_commands
    PUBLIC include
    PRIVATE src)
target_link_libraries(shapeword_commands
    PUBLIC shapeword::core nlohmann_json::nlohmann_json
    PRIVATE shapeword::ops shapeword::io shapeword::render)
shapeword_configure_target(shapeword_commands)
