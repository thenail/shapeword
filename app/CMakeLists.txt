add_executable(shapeword
    client_setup.cpp
    main.cpp
    mcp_tools.cpp
    pointing.cpp
    presence.cpp
    render_queue.cpp
    scripts.cpp
    live_link.cpp
    stdio_channel.cpp)
if(WIN32)
    target_sources(shapeword PRIVATE shapeword.rc)
    string(REPLACE "." "," _version_commas "${PROJECT_VERSION}")
    set_source_files_properties(shapeword.rc PROPERTIES COMPILE_DEFINITIONS
        "SHAPEWORD_VERSION_COMMAS=${_version_commas},0;SHAPEWORD_DESCRIPTION=\"Shapeword 3D engine\"")
endif()
target_compile_definitions(shapeword PRIVATE SHAPEWORD_VERSION="${PROJECT_VERSION}")
target_link_libraries(shapeword PRIVATE
    shapeword::commands
    shapeword::mcp
    shapeword::viewer
    shapeword::io)
if(WIN32)
    target_link_libraries(shapeword PRIVATE advapi32 shell32)
elseif(APPLE)
    target_link_libraries(shapeword PRIVATE "-framework ApplicationServices" "-framework IOKit")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # As on Windows, the C++ runtime is linked in, so the binary runs on systems with an older GCC.
    target_link_options(shapeword PRIVATE -static-libstdc++ -static-libgcc)
endif()
if(UNIX AND NOT APPLE)
    target_link_libraries(shapeword PRIVATE ${CMAKE_DL_LIBS})  # presence.cpp looks for the X server's libraries
endif()
shapeword_configure_target(shapeword)

# What the Start menu entry runs: starts "shapeword --watch" without a console window.
if(WIN32)
    add_executable(shapeword_launcher WIN32 launcher.cpp launcher.rc)
    set_target_properties(shapeword_launcher PROPERTIES OUTPUT_NAME shapeword-viewer)
    shapeword_configure_target(shapeword_launcher)
endif()
