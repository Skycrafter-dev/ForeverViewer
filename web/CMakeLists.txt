# ForeverViewer for the browser (WebAssembly + WebGPU). The same project also
# builds natively, so the native and web builds of a tool run identical code.
#
# It compiles the engine from the repository's own folders (globbed, like the
# root project), so engine changes reach the web build without edits here.
cmake_minimum_required(VERSION 3.20)
project(foreverviewer_web LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(FV_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")

if(EMSCRIPTEN)
    # Threads (shared memory) and WebAssembly exceptions in every object,
    # fetched dependencies included.
    # SIMD: the browsers this runs in (WebGPU) all have it; no fast-math, so
    # results stay those of the scalar code.
    string(APPEND CMAKE_C_FLAGS " -pthread -fwasm-exceptions -msimd128")
    string(APPEND CMAKE_CXX_FLAGS " -pthread -fwasm-exceptions -msimd128")
    # libcrypto built for WebAssembly (see web/README.md); zlib from Emscripten.
    set(FV_WEB_DEPS "" CACHE PATH "Prefix with lib/libcrypto.a and include/openssl")
    add_library(fv_crypto STATIC IMPORTED)
    set_target_properties(fv_crypto PROPERTIES
        IMPORTED_LOCATION "${FV_WEB_DEPS}/lib/libcrypto.a"
        INTERFACE_INCLUDE_DIRECTORIES "${FV_WEB_DEPS}/include")
    add_library(fv_zlib INTERFACE)
    target_compile_options(fv_zlib INTERFACE -sUSE_ZLIB=1)
    target_link_options(fv_zlib INTERFACE -sUSE_ZLIB=1)
    set(FV_WEB_COMMON_FLAGS -fwasm-exceptions -pthread)
    set(FV_WEB_COMPILE_FLAGS "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/compat/fenv_compat.h")
else()
    find_package(OpenSSL REQUIRED COMPONENTS Crypto)
    find_package(ZLIB REQUIRED)
    add_library(fv_crypto ALIAS OpenSSL::Crypto)
    add_library(fv_zlib ALIAS ZLIB::ZLIB)
    set(FV_WEB_COMMON_FLAGS)
    set(FV_WEB_COMPILE_FLAGS)
endif()

function(fv_web_configure target)
    target_compile_definitions(${target} PRIVATE NOMINMAX OPENSSL_SUPPRESS_DEPRECATED)
    target_compile_options(${target} PRIVATE
        -Wno-deprecated-declarations -ffp-contract=off ${FV_WEB_COMMON_FLAGS} ${FV_WEB_COMPILE_FLAGS})
    if(FV_WEB_COMMON_FLAGS)
        target_link_options(${target} PRIVATE ${FV_WEB_COMMON_FLAGS})
    endif()
endfunction()

# Scenes: installed assets, maps and render scenes (the root project's
# foreverviewer_scene: src/engine, src/format, src/scene).
file(GLOB_RECURSE FV_SCENE_SOURCES CONFIGURE_DEPENDS
    "${FV_ROOT}/src/engine/*.cpp"
    "${FV_ROOT}/src/format/*.cpp"
    "${FV_ROOT}/src/scene/*.cpp")
add_library(fv_scene STATIC ${FV_SCENE_SOURCES})
target_include_directories(fv_scene PUBLIC "${FV_ROOT}/include" "${FV_ROOT}/src")
target_link_libraries(fv_scene PUBLIC fv_crypto fv_zlib)
fv_web_configure(fv_scene)

# Host file access for installed packs (the root project's foreverviewer_native).
file(GLOB_RECURSE FV_NATIVE_SOURCES CONFIGURE_DEPENDS "${FV_ROOT}/src/platform/native/*.cpp")
add_library(fv_native STATIC ${FV_NATIVE_SOURCES})
target_link_libraries(fv_native PUBLIC fv_scene)
fv_web_configure(fv_native)

# Loads maps through the scene loader and prints what it built (native vs web check).
add_executable(fv-scene-probe tools/scene_probe.cpp)
target_link_libraries(fv-scene-probe PRIVATE fv_native)
fv_web_configure(fv-scene-probe)
if(EMSCRIPTEN)
    # Node with the host's files (the probe reads packs and maps from disk).
    target_link_options(fv-scene-probe PRIVATE -sNODERAWFS=1 -sALLOW_MEMORY_GROWTH=1
        -sMAXIMUM_MEMORY=4GB -sSTACK_SIZE=8MB -sEXIT_RUNTIME=1)
endif()

if(EMSCRIPTEN)
    # Offscreen WebGPU triangle with readback (C++ -> WebAssembly -> WebGPU).
    # Dawn's C++ API needs C++20; the engine stays C++17.
    add_executable(fv-webgpu-smoke tools/webgpu_smoke.cpp)
    set_target_properties(fv-webgpu-smoke PROPERTIES CXX_STANDARD 20 SUFFIX ".html")
    target_compile_options(fv-webgpu-smoke PRIVATE --use-port=emdawnwebgpu)
    target_link_options(fv-webgpu-smoke PRIVATE --use-port=emdawnwebgpu -sEXIT_RUNTIME=0)
endif()


# Tint (SPIR-V to WGSL) and SPIRV-Tools, from a Dawn checkout and a build of
# it: native (Dawn's own build) or WebAssembly (web/README.md, tint-wasm).
set(FV_DAWN_DIR "" CACHE PATH "Dawn source checkout")
set(FV_TINT_BUILD_DIR "" CACHE PATH "Dawn/Tint build directory")
set(FV_SPIRV_TOOLS_BUILD_DIR "" CACHE PATH "SPIRV-Tools build directory (generated headers)")
function(fv_use_tint target)
    file(GLOB_RECURSE tint_libs "${FV_TINT_BUILD_DIR}/*libtint_*.a")
    file(GLOB_RECURSE spirv_tools_libs "${FV_TINT_BUILD_DIR}/*libSPIRV-Tools*.a")
    file(GLOB_RECURSE absl_libs "${FV_TINT_BUILD_DIR}/*libabsl_*.a")
    target_include_directories(${target} PRIVATE "${FV_DAWN_DIR}"
        "${FV_DAWN_DIR}/third_party/spirv-headers/src/include"
        "${FV_DAWN_DIR}/third_party/spirv-tools/src/include"
        "${FV_DAWN_DIR}/third_party/spirv-tools/src"
        "${FV_SPIRV_TOOLS_BUILD_DIR}"
        "${FV_DAWN_DIR}/third_party/abseil-cpp")
    target_compile_definitions(${target} PRIVATE DAWN_HAVE_UTILS_BUILD_CONFIG NDEBUG
        TINT_BUILD_SPV_READER=1 TINT_BUILD_WGSL_WRITER=1 TINT_BUILD_WGSL_READER=1)
    if(EMSCRIPTEN)
        target_link_libraries(${target} PRIVATE ${tint_libs} ${spirv_tools_libs} ${absl_libs})
    else()
        target_link_libraries(${target} PRIVATE -Wl,--start-group ${tint_libs} ${spirv_tools_libs} ${absl_libs}
            -Wl,--end-group)
    endif()
endfunction()

# ---------------------------------------------------------------------------
# The renderer and the race layer, on the web GPU layer (web/vk).
#
# Source lists come from the root CMakeLists.txt itself (its
# add_library(foreverviewer_render ...) and add_library(foreverviewer_race ...)
# calls and the embedded shader list), so files added on main reach this build
# without edits here. Of src/app/vk, the files without device work compile
# unchanged; web/vk replaces the ones that talk to Vulkan.
if(EMSCRIPTEN)
    file(READ "${FV_ROOT}/CMakeLists.txt" fv_root_cmake)
    function(fv_root_library name out)
        string(REGEX MATCH "add_library\\(${name} STATIC([^)]*)\\)" match "${fv_root_cmake}")
        if(NOT match)
            message(FATAL_ERROR "No add_library(${name}) in the root CMakeLists.txt")
        endif()
        string(REGEX REPLACE "[ \t\r\n]+" ";" files "${CMAKE_MATCH_1}")
        set(result)
        foreach(file IN LISTS files)
            if(file)
                list(APPEND result "${FV_ROOT}/${file}")
            endif()
        endforeach()
        set(${out} ${result} PARENT_SCOPE)
    endfunction()
    fv_root_library(foreverviewer_render FV_RENDER_SOURCES)
    fv_root_library(foreverviewer_race FV_RACE_SOURCES)
    # Window surfaces have a web replacement; no window or video playback.
    list(FILTER FV_RENDER_SOURCES EXCLUDE REGEX "/render_api_window\\.cpp$")
    list(APPEND FV_RENDER_SOURCES
        "${FV_ROOT}/src/app/viewer/video_playback_none.cpp"
        "${FV_ROOT}/src/app/viewer/render_window_none.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/platform/native_world_resources_web.cpp")

    # The embedded GLSL (shader.stage -> shader_stage.h), as the root build makes them.
    string(REGEX MATCH "set\\(fv_embedded_shaders([^)]*)\\)" match "${fv_root_cmake}")
    string(REGEX REPLACE "[ \t\r\n]+" ";" fv_embedded "${CMAKE_MATCH_1}")
    list(FILTER fv_embedded EXCLUDE REGEX "^$")
    set(fv_world_shaders "${CMAKE_CURRENT_BINARY_DIR}/generated/world_shaders")
    file(GLOB fv_world_shader_pieces CONFIGURE_DEPENDS "${FV_ROOT}/src/app/viewer/shaders/world/*.glsl")
    set(fv_shader_headers)
    list(LENGTH fv_embedded fv_embedded_count)
    math(EXPR fv_embedded_last "${fv_embedded_count} - 1")
    foreach(index RANGE 0 ${fv_embedded_last} 2)
        math(EXPR symbol_index "${index} + 1")
        list(GET fv_embedded ${index} file)
        list(GET fv_embedded ${symbol_index} symbol)
        string(REPLACE "." "_" header "${file}")
        add_custom_command(OUTPUT "${fv_world_shaders}/${header}.h"
            COMMAND "${CMAKE_COMMAND}" "-DINPUT=${FV_ROOT}/src/app/viewer/shaders/${file}"
                "-DOUTPUT=${fv_world_shaders}/${header}.h" "-DSYMBOL=${symbol}"
                -P "${FV_ROOT}/cmake/embed_text.cmake"
            DEPENDS "${FV_ROOT}/src/app/viewer/shaders/${file}" ${fv_world_shader_pieces}
                "${FV_ROOT}/cmake/embed_text.cmake"
            VERBATIM)
        list(APPEND fv_shader_headers "${fv_world_shaders}/${header}.h")
    endforeach()

    # Simulation and validation (the root project's foreverviewer_core).
    file(GLOB_RECURSE FV_CORE_SOURCES CONFIGURE_DEPENDS
        "${FV_ROOT}/src/simulation/*.cpp"
        "${FV_ROOT}/src/validation/api/*.cpp"
        "${FV_ROOT}/src/validation/evaluation/*.cpp"
        "${FV_ROOT}/src/validation/planning/*.cpp")
    list(FILTER FV_CORE_SOURCES EXCLUDE REGEX
        "/simulation/backends/(batched|cuda|optimized_cpu|speculative_ticking)/")
    add_library(fv_core STATIC ${FV_CORE_SOURCES})
    target_link_libraries(fv_core PUBLIC fv_scene)
    target_compile_definitions(fv_core PRIVATE FOREVERVIEWER_REFERENCE_ONLY=1)
    fv_web_configure(fv_core)

    # Header-only and fetched dependencies of the GPU layer: Vulkan's types
    # (no loader), VMA's types, glslang for GLSL to SPIR-V, GLM.
    include(FetchContent)
    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()
    FetchContent_Declare(fv_vulkan_headers
        URL https://codeload.github.com/KhronosGroup/Vulkan-Headers/tar.gz/refs/tags/v1.4.341
        URL_HASH SHA256=8876aad926b2e72bdefddc34885472d5332e2d20aa3ed57313466f0bc982cf3f
        SOURCE_SUBDIR unused)
    FetchContent_Declare(fv_vma
        URL https://codeload.github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/tar.gz/refs/tags/v3.1.0
        SOURCE_SUBDIR unused)
    set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
    set(ENABLE_GLSLANG_JS OFF CACHE BOOL "" FORCE)
    set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
    set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
    set(ENABLE_SPIRV ON CACHE BOOL "" FORCE)
    set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
    set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(fv_glslang
        URL https://codeload.github.com/KhronosGroup/glslang/tar.gz/refs/tags/16.2.0
        URL_HASH SHA256=01985335785c97906a91afe3cb5ee015997696181ec6c125bab5555602ba08e2)
    FetchContent_MakeAvailable(fv_vulkan_headers fv_vma fv_glslang)
    find_path(FV_GLM_INCLUDE_DIR glm/glm.hpp REQUIRED)

    # The GPU layer: src/app/vk as it is, over web/vk's Vulkan on WebGPU.
    file(GLOB FV_VK_SOURCES CONFIGURE_DEPENDS "${FV_ROOT}/src/app/vk/*.cpp")
    file(GLOB FV_WEB_VK_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/vk/*.cpp")
    add_library(fv_vk STATIC ${FV_VK_SOURCES} ${FV_WEB_VK_SOURCES})
    target_include_directories(fv_vk PUBLIC
        "${FV_ROOT}/src" "${fv_vulkan_headers_SOURCE_DIR}/include" "${fv_vma_SOURCE_DIR}/include")
    target_include_directories(fv_vk PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    # Handles as pointers, as on 64-bit hosts (the renderer forward-declares
    # them so and casts them to uintptr_t); the web layer gives them meaning.
    target_compile_definitions(fv_vk PUBLIC VK_USE_64_BIT_PTR_DEFINES=1)
    target_link_libraries(fv_vk PRIVATE glslang::glslang glslang::SPIRV glslang::glslang-default-resource-limits)
    # Dawn's webgpu_cpp.h is C++20.
    set_target_properties(fv_vk PROPERTIES CXX_STANDARD 20)
    fv_use_tint(fv_vk)
    target_compile_options(fv_vk PUBLIC --use-port=emdawnwebgpu)
    target_link_options(fv_vk PUBLIC --use-port=emdawnwebgpu)
    fv_web_configure(fv_vk)

    add_library(fv_render STATIC ${FV_RENDER_SOURCES} ${fv_shader_headers}
        "${CMAKE_CURRENT_SOURCE_DIR}/platform/render_api_window_web.cpp")
    target_include_directories(fv_render PUBLIC "${FV_ROOT}/include" "${FV_GLM_INCLUDE_DIR}")
    target_include_directories(fv_render PRIVATE "${FV_ROOT}/src" "${fv_world_shaders}")
    target_link_libraries(fv_render PUBLIC fv_native fv_scene fv_vk)
    target_compile_options(fv_render PUBLIC -sUSE_LIBJPEG=1)
    target_link_options(fv_render PUBLIC -sUSE_LIBJPEG=1)
    fv_web_configure(fv_render)

    add_library(fv_race STATIC ${FV_RACE_SOURCES})
    target_include_directories(fv_race PRIVATE "${FV_ROOT}/src")
    target_link_libraries(fv_race PUBLIC fv_render fv_core)
    fv_web_configure(fv_race)

endif()

if(EMSCRIPTEN)
    # The viewer's pieces: game files from the page's store.
    add_library(fv_viewer_web STATIC viewer/web_files.cpp)
    target_include_directories(fv_viewer_web PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${FV_ROOT}/include")
    fv_web_configure(fv_viewer_web)
    set(FV_WEB_LINK -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=4GB -sSTACK_SIZE=8MB -sPTHREAD_POOL_SIZE=8
        -sEXIT_RUNTIME=0 -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAPU32,HEAPF64,UTF8ToString,stringToNewUTF8
        -sEXPORTED_FUNCTIONS=_main,_malloc,_free,_fvw_store_done)
    # The viewer: an ES module (fv-viewer.js) the page's viewer.js starts.
    add_executable(fv-viewer viewer/viewer.cpp)
    set_target_properties(fv-viewer PROPERTIES CXX_STANDARD 20)
    target_link_libraries(fv-viewer PRIVATE fv_race fv_viewer_web fv_vk)
    fv_web_configure(fv-viewer)
    # (The heap grows 16 MB past what it needs at most: by default a fifth,
    # up to 96 MB, which it never gives back.)
    target_link_options(fv-viewer PRIVATE -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=4GB -sSTACK_SIZE=8MB
        -sMEMORY_GROWTH_GEOMETRIC_CAP=16777216
        -sPTHREAD_POOL_SIZE=8 -sEXIT_RUNTIME=0 -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createViewer
        -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAPU32,HEAPF64,UTF8ToString,stringToNewUTF8,ccall,ENV,FS
        -sEXPORTED_FUNCTIONS=_main,_malloc,_free,_fvw_start,_fvw_open,_fvw_play,_fvw_seek,_fvw_speed,_fvw_camera,_fvw_free_camera,_fvw_orbit,_fvw_hud,_fvw_resize,_fvw_frame,_fvw_store_done,_fvw_host_memory,_fvw_heap_in_use
        --profiling-funcs)
    # Milestone check: one frame of a replay, hashed (and as a PNG).
    add_executable(fv-render-probe viewer/probe.cpp)
    set_target_properties(fv-render-probe PROPERTIES CXX_STANDARD 20)
    target_link_libraries(fv-render-probe PRIVATE fv_race fv_viewer_web fv_vk)
    fv_web_configure(fv-render-probe)
    target_link_options(fv-render-probe PRIVATE ${FV_WEB_LINK} --profiling-funcs)
endif()

# The shader translation natively, for fast checks: fv-spirv-to-wgsl stage.spv...
if(NOT EMSCRIPTEN AND FV_DAWN_DIR AND FV_TINT_BUILD_DIR)
    add_executable(fv-spirv-to-wgsl tools/spirv_to_wgsl.cpp vk/spirv_web.cpp)
    set_target_properties(fv-spirv-to-wgsl PROPERTIES CXX_STANDARD 20)
    target_include_directories(fv-spirv-to-wgsl PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    fv_use_tint(fv-spirv-to-wgsl)
endif()
