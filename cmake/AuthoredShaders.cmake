include(FetchContent)
include(ExternalProject)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

if(NOT ((CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING) OR
        MINGW OR FOREVERVIEWER_VKD3D_PREBUILT))
    message(FATAL_ERROR "The native authored-shader compiler is currently qualified only on native Linux and MinGW-w64 Windows builds (other Windows builds: FOREVERVIEWER_VKD3D_PREBUILT)")
endif()
enable_language(C)

# Only readable compiler source is fetched. No game bytecode, Windows compiler
# or Wine executable is used by the build or the resulting application.
FetchContent_Declare(fv_spirv_headers
    URL https://codeload.github.com/KhronosGroup/SPIRV-Headers/tar.gz/86f980c731e62ae4eaf383d320449d71687936bf
    URL_HASH SHA256=d11ef011d0788ed002d7cc96224d298f43b126cabe887cd4d46199cb19ecf386
    SOURCE_SUBDIR unused)
FetchContent_Declare(fv_perl_json
    URL https://cpan.metacpan.org/authors/id/I/IS/ISHIGAKI/JSON-4.10.tar.gz
    URL_HASH SHA256=df8b5143d9a7de99c47b55f1a170bd1f69f711935c186a6dc0ab56dd05758e35
    SOURCE_SUBDIR unused)
FetchContent_Declare(fv_spirv_cross
    URL https://codeload.github.com/KhronosGroup/SPIRV-Cross/tar.gz/aa217aeb6c9f0ace7a0ab233b28807edf45eb165
    URL_HASH SHA256=b99db6ee6182dbeb102257e755bf6d4978c23dcfd3329033304779279bc27212)
set(SPIRV_CROSS_STATIC ON CACHE BOOL "" FORCE)
set(SPIRV_CROSS_SHARED OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_EXCEPTIONS_TO_ASSERTIONS OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_CLI OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_GLSL ON CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_HLSL OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_MSL OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_CPP OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_REFLECT OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_C_API OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_UTIL OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_SKIP_INSTALL ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(fv_spirv_headers fv_perl_json fv_spirv_cross)

# Consume the assembler and its bytecode-only validation profile unmodified.
# The source archive does not contain its Git submodule, so pin both sources.
FetchContent_Declare(fv_mojoshader_assembler
    URL https://codeload.github.com/icculus/mojoshader_assembler/tar.gz/c4b96e2ff21afbbbb844d933fe96936e6aeeea3b
    URL_HASH SHA256=50fbae01b9cc4a1048ddc73b1ca7db36640131ee540c67fdfae2ded09e3ca16f
    SOURCE_SUBDIR unused)
FetchContent_Declare(fv_mojoshader
    URL https://codeload.github.com/icculus/mojoshader/tar.gz/03a44ef9520a1a626ea600cccd93e3cbd199b7d5
    URL_HASH SHA256=d4ce1af72d01dd18105a02e01ecdd7a796a8cba78a36d08c3710f6d5264c5ce9
    SOURCE_SUBDIR unused)
FetchContent_MakeAvailable(fv_mojoshader_assembler fv_mojoshader)
add_library(foreverviewer_shader_assembler STATIC
    "${fv_mojoshader_assembler_SOURCE_DIR}/mojoshader_assembler_common.c"
    "${fv_mojoshader_assembler_SOURCE_DIR}/mojoshader_preprocessor.c"
    "${fv_mojoshader_assembler_SOURCE_DIR}/mojoshader_lexer.c"
    "${fv_mojoshader_assembler_SOURCE_DIR}/mojoshader_assembler.c"
    "${fv_mojoshader_SOURCE_DIR}/mojoshader.c"
    "${fv_mojoshader_SOURCE_DIR}/profiles/mojoshader_profile_common.c"
    "${fv_mojoshader_SOURCE_DIR}/profiles/mojoshader_profile_bytecode.c")
set_target_properties(foreverviewer_shader_assembler PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON C_EXTENSIONS ON)
target_include_directories(foreverviewer_shader_assembler PUBLIC
    "${fv_mojoshader_assembler_SOURCE_DIR}" "${fv_mojoshader_SOURCE_DIR}")
# DECLSPEC empty: its header otherwise marks every function dllexport on
# Windows, which the shared libraries would export.
target_compile_definitions(foreverviewer_shader_assembler PUBLIC
    MOJOSHADER_NO_VERSION_INCLUDE MOJOSHADER_ASSEMBLER_NO_VERSION_INCLUDE
    DECLSPEC=)
target_compile_definitions(foreverviewer_shader_assembler PRIVATE
    SUPPORT_PROFILE_D3D=0 SUPPORT_PROFILE_HLSL=0 SUPPORT_PROFILE_GLSL120=0
    SUPPORT_PROFILE_GLSLES=0 SUPPORT_PROFILE_GLSLES3=0 SUPPORT_PROFILE_GLSL=0
    SUPPORT_PROFILE_ARB1=0 SUPPORT_PROFILE_ARB1_NV=0 SUPPORT_PROFILE_METAL=0
    SUPPORT_PROFILE_SPIRV=0 SUPPORT_PROFILE_GLSPIRV=0)
if(NOT MSVC)
    target_link_libraries(foreverviewer_shader_assembler PRIVATE m)
endif()
if(MSVC AND CMAKE_C_COMPILER_ID STREQUAL "Clang")
    # Its Windows path passes NULL as a DWORD flag argument.
    target_compile_options(foreverviewer_shader_assembler PRIVATE -Wno-error=int-conversion)
endif()

if(FOREVERVIEWER_VKD3D_PREBUILT)
    # A compiler built by a MinGW-w64 build of this project (its
    # native-shader-compiler/<hash> directory: source/include and
    # build/.libs), for toolchains that cannot run its Autotools build.
    set(fv_compiler_prefix "${FOREVERVIEWER_VKD3D_PREBUILT}")
    find_library(fv_compiler_import_library
        NAMES vkd3d-shader.lib libvkd3d-shader.dll.a
        PATHS "${fv_compiler_prefix}/build/.libs" NO_DEFAULT_PATH REQUIRED)
    add_library(foreverviewer_vkd3d SHARED IMPORTED)
    set_target_properties(foreverviewer_vkd3d PROPERTIES
        IMPORTED_LOCATION "${fv_compiler_prefix}/build/.libs/libvkd3d-shader-1.dll"
        IMPORTED_IMPLIB "${fv_compiler_import_library}"
        INTERFACE_INCLUDE_DIRECTORIES "${fv_compiler_prefix}/source/include")
else()
find_program(FOREVERVIEWER_MAKE_EXECUTABLE NAMES gmake make REQUIRED)
find_program(FOREVERVIEWER_PATCH_EXECUTABLE NAMES patch REQUIRED)
find_package(Perl REQUIRED)
set(fv_compiler_patch "${CMAKE_CURRENT_LIST_DIR}/../third_party/vkd3d/foreverviewer.patch")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${fv_compiler_patch}")
file(SHA256 "${fv_compiler_patch}" fv_compiler_patch_hash)
# A changed source patch gets a fresh extraction, never a second application
# on already patched sources or a stale compiler behind an unchanged stamp.
set(fv_compiler_prefix "${CMAKE_CURRENT_BINARY_DIR}/native-shader-compiler/${fv_compiler_patch_hash}")
set(fv_compiler_source "${fv_compiler_prefix}/source")
set(fv_compiler_binary "${fv_compiler_prefix}/build")
# The compiler stays a shared library: libvkd3d-shader.so, or on Windows a
# DLL that ships beside the executable, with the MinGW runtime linked in.
set(fv_compiler_host)
set(fv_compiler_environment)
# Its configure requires a vulkan.h at least 1.3.228 (older systems have
# older ones): the renderer's Vulkan-Headers release (cmake/Vulkan.cmake).
FetchContent_Declare(fv_vulkan_headers
    URL https://codeload.github.com/KhronosGroup/Vulkan-Headers/tar.gz/refs/tags/v1.4.341
    URL_HASH SHA256=8876aad926b2e72bdefddc34885472d5332e2d20aa3ed57313466f0bc982cf3f
    SOURCE_SUBDIR unused)
FetchContent_MakeAvailable(fv_vulkan_headers)
set(fv_compiler_cppflags
    "-I${fv_spirv_headers_SOURCE_DIR}/include -I${fv_vulkan_headers_SOURCE_DIR}/include")
if(WIN32)
    # Only libvkd3d, never built here, would load vulkan-1.dll.
    execute_process(COMMAND "${CMAKE_C_COMPILER}" -dumpmachine
        OUTPUT_VARIABLE fv_compiler_triple OUTPUT_STRIP_TRAILING_WHITESPACE
        COMMAND_ERROR_IS_FATAL ANY)
    set(fv_compiler_host "--host=${fv_compiler_triple}")
    list(APPEND fv_compiler_environment
        "LDFLAGS=-static-libgcc" "SONAME_LIBVULKAN=vulkan-1.dll")
    set(fv_compiler_library "${fv_compiler_binary}/.libs/libvkd3d-shader-1.dll")
    set(fv_compiler_import_library "${fv_compiler_binary}/.libs/libvkd3d-shader.dll.a")
else()
    set(fv_compiler_library "${fv_compiler_binary}/.libs/libvkd3d-shader.so.1.18.0")
    set(fv_compiler_import_library)
endif()
file(MAKE_DIRECTORY "${fv_compiler_source}/include")
set(fv_compiler_timestamps)
if(POLICY CMP0135)
    # This release archive contains generated Autotools inputs. Preserve its
    # timestamp ordering so the source-only patch does not require autoreconf.
    set(fv_compiler_timestamps DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
endif()
ExternalProject_Add(foreverviewer_vkd3d_build
    PREFIX "${fv_compiler_prefix}"
    SOURCE_DIR "${fv_compiler_source}"
    BINARY_DIR "${fv_compiler_binary}"
    URL https://dl.winehq.org/vkd3d/source/vkd3d-2.0.tar.xz
    URL_HASH SHA256=9ad29bb236808186a47ec66e853b21e6fca59b9dc62a9474b05d5e3eda2710ef
    ${fv_compiler_timestamps}
    PATCH_COMMAND "${FOREVERVIEWER_PATCH_EXECUTABLE}" -p1 --batch --forward
        -i "${fv_compiler_patch}"
    CONFIGURE_COMMAND "${CMAKE_COMMAND}" -E env
        "CC=${CMAKE_C_COMPILER}" "CFLAGS=-O2 -g0 -fno-lto"
        ${fv_compiler_environment}
        "CPPFLAGS=${fv_compiler_cppflags}"
        "PERL=${PERL_EXECUTABLE}" "PERL5LIB=${fv_perl_json_SOURCE_DIR}/lib"
        "WIDL=no" "CROSSCC32=no" "CROSSCC64=no"
        <SOURCE_DIR>/configure ${fv_compiler_host} --disable-demos
        --disable-tests --disable-static
        --without-opengl --without-xcb --without-ncurses
    BUILD_COMMAND "${CMAKE_COMMAND}" -E env "PERL5LIB=${fv_perl_json_SOURCE_DIR}/lib"
        "${FOREVERVIEWER_MAKE_EXECUTABLE}" -j1
        include/private/vkd3d_version.h libvkd3d-shader.la
    INSTALL_COMMAND ""
    BUILD_BYPRODUCTS "${fv_compiler_library}" ${fv_compiler_import_library}
    LOG_DOWNLOAD ON LOG_CONFIGURE ON LOG_BUILD ON)
add_library(foreverviewer_vkd3d SHARED IMPORTED)
set_target_properties(foreverviewer_vkd3d PROPERTIES
    IMPORTED_LOCATION "${fv_compiler_library}"
    INTERFACE_INCLUDE_DIRECTORIES "${fv_compiler_source}/include")
if(fv_compiler_import_library)
    set_target_properties(foreverviewer_vkd3d PROPERTIES
        IMPORTED_IMPLIB "${fv_compiler_import_library}")
endif()
add_dependencies(foreverviewer_vkd3d foreverviewer_vkd3d_build)
endif()

add_library(foreverviewer_authored_shaders STATIC
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/authored_shader_compiler.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/authored_shader_gpu.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/native_shader_include.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/native_world_resources.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/native_authored_bindings.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/native_shader_pass_samplers.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/native_world_shader_constants.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/native_world_fixed_state.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/native_assembly_pixel.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/authored_shader_pipeline.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/authored_shader_geometry.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/authored_world_pass.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/authored_fixed_pass.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/authored_prelight.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/authored_tselfi.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/authored_std_gpu_pass.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/game_batch.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/authored_stream_pull.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/native_std_gpu_programs.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/viewer/native_game_caster_program.cpp")
target_include_directories(foreverviewer_authored_shaders PUBLIC
    "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/include")
target_link_libraries(foreverviewer_authored_shaders
    PRIVATE foreverviewer_vkd3d foreverviewer_shader_assembler spirv-cross-glsl
    PUBLIC foreverviewer_vk foreverviewer_scene)
forevervalidator_configure_target(foreverviewer_authored_shaders)
