cmake_minimum_required(VERSION 3.25)

project(Shapeword
    VERSION 1.36.2
    DESCRIPTION "AI-driven 3D modeling core with a minimal viewer"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Link the C/C++ runtime statically so shapeword.exe runs without extra DLLs.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Release builds optimize across files too (inlining the sky, patterns and ray index into the
# renderer's inner loops).
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)

option(SHAPEWORD_BUILD_VIEWER "Build the viewer library and the shapeword app" ON)
option(SHAPEWORD_BUILD_TESTS "Build the test executable" ON)
option(SHAPEWORD_SMALL "Build everything but the renderer for size (GCC and Clang; the plugin for AI clients)" OFF)
option(SHAPEWORD_SANITIZE "Build everything with AddressSanitizer (for testing, not for release)" OFF)

if(SHAPEWORD_SANITIZE)
    if(NOT MSVC)
        message(FATAL_ERROR "SHAPEWORD_SANITIZE is set up for MSVC only")
    endif()
    # Out-of-bounds and use-after-free reads stop the program with a report. Incremental linking
    # and edit-and-continue debug info do not work with it.
    # The runtime comes with Visual Studio's optional "C++ AddressSanitizer" component.
    get_filename_component(_compiler_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    file(GLOB _asan_libs "${_compiler_dir}/../../../lib/x64/clang_rt.asan*.lib")
    if(NOT _asan_libs)
        message(FATAL_ERROR "SHAPEWORD_SANITIZE needs the \"C++ AddressSanitizer\" component of Visual Studio "
                            "(Visual Studio Installer > Modify > Individual components).")
    endif()
    add_compile_options(/fsanitize=address /Zi)
    add_link_options(/INCREMENTAL:NO /DEBUG)
endif()

if(EMSCRIPTEN)
    # WebAssembly (preset "wasm"): these apply to the dependencies too, as all code must agree on how
    # exceptions work. SIMD and WebAssembly exceptions are in every current browser.
    add_compile_options(-fwasm-exceptions -msimd128 -msse2)
    add_link_options(-fwasm-exceptions)
    option(SHAPEWORD_WASM_THREADS "Use several processor cores, on pages that may (preset \"wasm-threads\")" OFF)
    if(SHAPEWORD_WASM_THREADS)
        add_compile_options(-pthread)
        add_link_options(-pthread)
    endif()
endif()

if(SHAPEWORD_SMALL)
    add_compile_options(-Os)  # after the build type's own flags, so it wins; the renderer adds -O2 again
endif()

include(cmake/Dependencies.cmake)
include(cmake/CompilerOptions.cmake)

# std::thread: nothing extra with MSVC; -pthread where the C library needs it.
find_package(Threads REQUIRED)

add_subdirectory(src/core)
add_subdirectory(src/ops)
add_subdirectory(src/io)
add_subdirectory(src/render)
add_subdirectory(src/commands)
add_subdirectory(src/mcp)

if(SHAPEWORD_BUILD_VIEWER)
    add_subdirectory(src/viewer)
    add_subdirectory(app)
endif()

# The ZIP package (build.ps1 -Package): shapeword.exe, the installer script, docs and examples.
# Only the Shapeword component is packed, not the libraries the dependencies would install.
# On Linux and macOS a .tar.gz of the same (without the Windows installer script).
if(SHAPEWORD_BUILD_VIEWER)
    install(TARGETS shapeword RUNTIME DESTINATION . COMPONENT Shapeword)
    if(WIN32)
        install(TARGETS shapeword_launcher RUNTIME DESTINATION . COMPONENT Shapeword)
        install(FILES README.md LICENSE THIRD_PARTY_NOTICES.md packaging/install.ps1 DESTINATION . COMPONENT Shapeword)
    else()
        install(FILES README.md LICENSE THIRD_PARTY_NOTICES.md DESTINATION . COMPONENT Shapeword)
    endif()
    install(DIRECTORY docs examples DESTINATION . COMPONENT Shapeword PATTERN images EXCLUDE)
    set(CPACK_PACKAGE_NAME Shapeword)
    if(WIN32)
        set(CPACK_GENERATOR ZIP)
        set(CPACK_PACKAGE_FILE_NAME "Shapeword-${PROJECT_VERSION}-windows-x64")
    else()
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64|ARM64)$" OR CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
            set(_package_arch arm64)
        else()
            set(_package_arch x64)
        endif()
        if(APPLE)
            set(_package_system macos)
        else()
            string(TOLOWER "${CMAKE_SYSTEM_NAME}" _package_system)
        endif()
        set(CPACK_GENERATOR TGZ)
        set(CPACK_PACKAGE_FILE_NAME "Shapeword-${PROJECT_VERSION}-${_package_system}-${_package_arch}")
    endif()
    set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
    set(CPACK_INSTALL_CMAKE_PROJECTS "${CMAKE_BINARY_DIR};Shapeword;Shapeword;/")
    include(CPack)
endif()

if(SHAPEWORD_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(EMSCRIPTEN)
    # After enable_testing(), as it has a test of its own.
    add_subdirectory(wasm)
endif()
