include(FetchContent)

# GLM: header-only math library.
set(GLM_BUILD_LIBRARY OFF CACHE BOOL "" FORCE)
set(GLM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLM_BUILD_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG 1.0.1
    GIT_SHALLOW TRUE
    SYSTEM)
FetchContent_MakeAvailable(glm)

# nlohmann/json: JSON for commands and the MCP protocol.
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
set(JSON_Install OFF CACHE BOOL "" FORCE)
FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    SYSTEM)
FetchContent_MakeAvailable(nlohmann_json)

# Manifold: robust mesh booleans (Apache-2.0). Single-threaded build, no extras.
set(MANIFOLD_PAR OFF CACHE BOOL "" FORCE)
# CrossSection (2D polygons through Clipper2) merges overlapping glyph contours for text.
set(MANIFOLD_CROSS_SECTION ON CACHE BOOL "" FORCE)
set(MANIFOLD_USE_BUILTIN_CLIPPER2 ON CACHE BOOL "" FORCE)
set(MANIFOLD_TEST OFF CACHE BOOL "" FORCE)
set(MANIFOLD_CBIND OFF CACHE BOOL "" FORCE)
set(MANIFOLD_PYBIND OFF CACHE BOOL "" FORCE)
set(MANIFOLD_JSBIND OFF CACHE BOOL "" FORCE)
set(MANIFOLD_EXPORT OFF CACHE BOOL "" FORCE)
set(MANIFOLD_DEBUG OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(manifold
    GIT_REPOSITORY https://github.com/elalish/manifold.git
    GIT_TAG v3.5.5
    GIT_SHALLOW TRUE
    SYSTEM)
FetchContent_MakeAvailable(manifold)
if(MSVC)
    # Third-party code: silence its size_t narrowing warnings so our own warnings stay visible.
    target_compile_options(manifold PRIVATE /wd4267 /wd4244)
endif()

if(SHAPEWORD_BUILD_VIEWER)
    # GLFW: window, OpenGL context and input.
    set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
    set(USE_MSVC_RUNTIME_LIBRARY_DLL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(glfw
        GIT_REPOSITORY https://github.com/glfw/glfw.git
        GIT_TAG 3.4
        GIT_SHALLOW TRUE
        SYSTEM)
    FetchContent_MakeAvailable(glfw)
endif()

# meshoptimizer (MIT): only its decoders, for glTF files compressed with EXT/KHR_meshopt_compression.
FetchContent_Declare(meshoptimizer
    GIT_REPOSITORY https://github.com/zeux/meshoptimizer.git
    GIT_TAG v1.3
    GIT_SHALLOW TRUE
    SYSTEM)
set(MESHOPT_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(MESHOPT_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(meshoptimizer)
if(MSVC)
    target_compile_options(meshoptimizer PRIVATE /W0)
endif()

# Draco (Apache 2.0): for glTF files compressed with KHR_draco_mesh_compression. Only the library
# is built (not its tools), limited to what the glTF extension allows.
FetchContent_Declare(draco
    GIT_REPOSITORY https://github.com/google/draco.git
    GIT_TAG 1.5.7
    GIT_SHALLOW TRUE
    SYSTEM
    EXCLUDE_FROM_ALL)
set(DRACO_GLTF_BITSTREAM ON CACHE BOOL "" FORCE)
set(DRACO_JS_GLUE OFF CACHE BOOL "" FORCE)
set(DRACO_TESTS OFF CACHE BOOL "" FORCE)
set(DRACO_INSTALL OFF CACHE BOOL "" FORCE)
set(DRACO_TRANSCODER_SUPPORTED OFF CACHE BOOL "" FORCE)
if(EMSCRIPTEN AND NOT DEFINED ENV{EMSCRIPTEN})
    # Draco stops unless this names Emscripten's folder, though only its own JavaScript build uses it.
    set(ENV{EMSCRIPTEN} "${EMSCRIPTEN_ROOT_PATH}")
endif()
FetchContent_MakeAvailable(draco)
# Its target does not carry its include folders: the sources, and the top build folder, where it
# writes draco/draco_features.h.
# (draco with MSVC, draco_static elsewhere: draco::draco names either.)
get_target_property(_draco_target draco::draco ALIASED_TARGET)
target_include_directories(${_draco_target} SYSTEM INTERFACE "${draco_SOURCE_DIR}/src" "${CMAKE_BINARY_DIR}")

# MikkTSpace: the tangent frames normal maps are baked against (zlib), as glTF and Blender use them.
FetchContent_Declare(mikktspace
    GIT_REPOSITORY https://github.com/mmikk/MikkTSpace.git
    GIT_TAG 3e895b49d05ea07e4c2133156cfa94369e19e409
    SYSTEM)
FetchContent_MakeAvailable(mikktspace)
add_library(mikktspace STATIC ${mikktspace_SOURCE_DIR}/mikktspace.c)
target_include_directories(mikktspace SYSTEM PUBLIC ${mikktspace_SOURCE_DIR})
set_target_properties(mikktspace PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(mikktspace PRIVATE /W0)
endif()

if(EMSCRIPTEN)
    # These use std::back_inserter, std::istream and std::all_of without including their headers, which
    # Emscripten's newer libc++ no longer brings in by itself.
    foreach(_target Clipper2 manifold draco_io draco_points_enc)
        target_compile_options(${_target} PRIVATE
            "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include algorithm -include istream -include iterator>")
    endforeach()
else()
    # The GPU renderer (Vulkan compute). Vulkan-Headers (Apache-2.0/MIT) and volk (MIT), which loads the
    # Vulkan driver at run time, so shapeword runs (rendering on the processor) where there is none.
    FetchContent_Declare(vulkan_headers
        GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git
        GIT_TAG vulkan-sdk-1.4.335.0
        GIT_SHALLOW TRUE
        SYSTEM)
    FetchContent_MakeAvailable(vulkan_headers)
    set(VOLK_PULL_IN_VULKAN ON CACHE BOOL "" FORCE)
    set(VOLK_INSTALL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(volk
        GIT_REPOSITORY https://github.com/zeux/volk.git
        GIT_TAG vulkan-sdk-1.4.335.0
        GIT_SHALLOW TRUE
        SYSTEM)
    FetchContent_MakeAvailable(volk)

    # glslang (BSD-3-Clause and others): only its command-line compiler, run at build time to turn the
    # renderer's GLSL into SPIR-V; nothing of it is linked into shapeword.
    set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
    set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(ENABLE_GLSLANG_BINARIES ON CACHE BOOL "" FORCE)
    set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
    set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
    set(ENABLE_SPVREMAPPER OFF CACHE BOOL "" FORCE)
    set(ENABLE_CTEST OFF CACHE BOOL "" FORCE)
    set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(glslang
        GIT_REPOSITORY https://github.com/KhronosGroup/glslang.git
        GIT_TAG vulkan-sdk-1.4.335.0
        GIT_SHALLOW TRUE
        SYSTEM)
    FetchContent_MakeAvailable(glslang)
endif()
