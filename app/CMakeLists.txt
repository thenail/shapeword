add_executable(shapeword
    client_setup.cpp
    main.cpp
    mcp_tools.cpp
    scripts.cpp
    stdio_channel.cpp)
target_compile_definitions(shapeword PRIVATE SHAPEWORD_VERSION="${PROJECT_VERSION}")
target_link_libraries(shapeword PRIVATE
    shapeword::commands
    shapeword::mcp
    shapeword::viewer)
shapeword_configure_target(shapeword)
