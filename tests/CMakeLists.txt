add_executable(shapeword_tests
    test_main.cpp
    test_core.cpp
    test_commands.cpp
    test_modeling.cpp
    test_modifiers.cpp
    test_phase5.cpp
    test_phase6.cpp
    test_phase7.cpp
    test_phase8.cpp
    test_phase9.cpp
    test_phase10.cpp
    test_phase11.cpp
    test_phase12.cpp
    test_phase13.cpp
    test_phase14.cpp
    test_phase15.cpp
    test_phase16.cpp
    test_phase17.cpp
    test_phase18.cpp
    test_phase19.cpp
    test_phase20.cpp
    test_phase21.cpp
    test_phase22.cpp
    test_phase23.cpp
    test_phase24.cpp
    test_phase25.cpp
    test_phase26.cpp
    test_phase27.cpp
    test_phase28.cpp
    test_phase29.cpp
    test_phase30.cpp
    test_phase31.cpp
    test_phase32.cpp
    test_phase33.cpp
    test_phase34.cpp
    test_phase35.cpp
    test_phase36.cpp
    test_phase37.cpp
    test_phase38.cpp
    test_phase39.cpp
    test_phase40.cpp
    test_phase41.cpp
    test_phase42.cpp
    test_phase43.cpp
    test_phase44.cpp
    test_phase45.cpp
    test_phase46.cpp
    test_phase47.cpp
    test_phase48.cpp
    test_phase49.cpp
    test_phase50.cpp
    test_phase51.cpp
    test_phase52.cpp
    test_phase53.cpp
    test_phase54.cpp
    test_phase55.cpp
    test_phase56.cpp
    test_phase57.cpp
    test_phase58.cpp
    test_phase59.cpp
    test_phase60.cpp
    test_phase61.cpp
    test_phase62.cpp
    test_phase63.cpp
    test_phase64.cpp
    test_run_tools.cpp
    test_recipes.cpp
    test_relations.cpp
    test_document.cpp
    test_kept.cpp
    test_3mf.cpp
    test_camera.cpp
    test_fuzz.cpp
    fuzz.cpp
    test_mcp.cpp
    test_pointing.cpp
    test_jobs.cpp
    test_render_queue.cpp
    test_surfaces.cpp
    test_first_scene.cpp
    test_present.cpp
    test_denoiser.cpp
    test_lamp_shades.cpp
    test_gloss.cpp
    test_reference_pictures.cpp
    test_body.cpp
    test_second_look.cpp
    test_parts.cpp
    test_room_light.cpp
    test_furniture.cpp
    ${PROJECT_SOURCE_DIR}/app/client_setup.cpp
    ${PROJECT_SOURCE_DIR}/app/scripts.cpp
    ${PROJECT_SOURCE_DIR}/app/live_link.cpp
    ${PROJECT_SOURCE_DIR}/app/pointing.cpp
    ${PROJECT_SOURCE_DIR}/app/presence.cpp
    ${PROJECT_SOURCE_DIR}/app/render_queue.cpp
    ${PROJECT_SOURCE_DIR}/src/viewer/src/follow.cpp
    ${PROJECT_SOURCE_DIR}/src/viewer/src/camera.cpp)  # the viewer's camera needs no window
target_link_libraries(shapeword_tests PRIVATE
    shapeword::ops
    shapeword::commands
    shapeword::io
    shapeword::render
    shapeword::mcp
    meshoptimizer draco::draco)  # their encoders make compressed test files
shapeword_configure_target(shapeword_tests)
target_include_directories(shapeword_tests SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/stb)
target_include_directories(shapeword_tests PRIVATE ${PROJECT_SOURCE_DIR}/app
    ${PROJECT_SOURCE_DIR}/src/viewer/src ${PROJECT_SOURCE_DIR}/src/viewer/include)
if(EMSCRIPTEN)
    target_compile_definitions(shapeword_tests PRIVATE SHAPEWORD_SOURCE_DIR="/source")
else()
    target_compile_definitions(shapeword_tests PRIVATE SHAPEWORD_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
endif()

if(WIN32)
    target_link_libraries(shapeword_tests PRIVATE advapi32 shell32)
elseif(APPLE)
    target_link_libraries(shapeword_tests PRIVATE "-framework ApplicationServices" "-framework IOKit")
else()
    target_link_libraries(shapeword_tests PRIVATE ${CMAKE_DL_LIBS})
endif()

if(EMSCRIPTEN)
    # Run in Node with files in memory, as in the module, the source folder mounted at /source and the
    # computer's fonts where they are looked for.
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/mount.js" CONTENT
"Module.preRun = () => {
    const mount = (root, at) => { FS.mkdirTree(at); FS.mount(NODEFS, { root }, at); };
    mount('@PROJECT_SOURCE_DIR@', '/source');
    const fonts = ['C:/Windows/Fonts', '/usr/share/fonts', '/System/Library/Fonts'].find((f) => require('fs').existsSync(f));
    if (fonts) mount(fonts, '/usr/share/fonts');
};
" @ONLY)
    target_link_options(shapeword_tests PRIVATE
        -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=4GB -sSTACK_SIZE=8MB -sEXIT_RUNTIME=1
        -lnodefs.js "SHELL:--pre-js ${CMAKE_CURRENT_BINARY_DIR}/mount.js")
endif()

# One test per section of test_main.cpp, so that ctest -j can run them side by side. The names are read from
# there: a section added to it is a test here too.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS test_main.cpp)
file(STRINGS test_main.cpp _sections REGEX "^    run\\(\"[^\"]+\", ")
if(NOT _sections)
    message(FATAL_ERROR "no test sections found in test_main.cpp")
endif()
foreach(_line IN LISTS _sections)
    string(REGEX REPLACE "^    run\\(\"([^\"]+)\".*" "\\1" _section "${_line}")
    add_test(NAME "${_section}" COMMAND shapeword_tests "${_section}")
endforeach()
# These measure how long something takes or wait for other threads: they get the computer to themselves.
set_tests_properties("pointing" "jobs" "render queue" "phase 24" "phase 29" "phase 30" "phase 31" "phase 32" "phase 33" "phase 38" "fuzz" PROPERTIES RUN_SERIAL TRUE)

# Long fuzzing runs: shapeword_fuzz [target|all] --iterations N --seed S
add_executable(shapeword_fuzz fuzz_main.cpp fuzz.cpp)
target_link_libraries(shapeword_fuzz PRIVATE
    shapeword::ops
    shapeword::commands
    shapeword::io
    shapeword::mcp)
shapeword_configure_target(shapeword_fuzz)
target_include_directories(shapeword_fuzz SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/stb)

# Render timing on saved scenes: shapeword_bench scene.shapeword [--samples N] [--fixed] [--raw] ...
add_executable(shapeword_bench bench_main.cpp)
target_link_libraries(shapeword_bench PRIVATE shapeword::ops shapeword::io shapeword::render)
shapeword_configure_target(shapeword_bench)
