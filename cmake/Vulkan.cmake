# The renderer's Vulkan layer (src/app/vk): the loader, glslang for GLSL to
# SPIR-V at run time, and the Vulkan Memory Allocator.
include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

# Every build compiles against this Vulkan-Headers release (older systems'
# headers lack extensions the layer uses) and links the system's loader.
FetchContent_Declare(fv_vulkan_headers
    URL https://codeload.github.com/KhronosGroup/Vulkan-Headers/tar.gz/refs/tags/v1.4.341
    URL_HASH SHA256=8876aad926b2e72bdefddc34885472d5332e2d20aa3ed57313466f0bc982cf3f
    SOURCE_SUBDIR unused)
FetchContent_MakeAvailable(fv_vulkan_headers)
if(MINGW)
    # Link against the system's vulkan-1.dll (the driver's loader) through an
    # import library made from Khronos' export list.
    FetchContent_Declare(fv_vulkan_loader_exports
        URL https://raw.githubusercontent.com/KhronosGroup/Vulkan-Loader/v1.4.341/loader/vulkan-1.def
        URL_HASH SHA256=9ba339b7f5ee2df28487698a6840ecf095fac58b415c2c89ad9f161e9d316378
        DOWNLOAD_NO_EXTRACT TRUE)
    FetchContent_MakeAvailable(fv_vulkan_loader_exports)
    if(NOT CMAKE_DLLTOOL)
        message(FATAL_ERROR "A MinGW dlltool is required for the Vulkan loader import library")
    endif()
    set(fv_vulkan_import "${CMAKE_CURRENT_BINARY_DIR}/libvulkan-1.dll.a")
    # (dlltool writes its temporary files where it runs: the build tree.)
    execute_process(COMMAND "${CMAKE_DLLTOOL}"
        -d "${fv_vulkan_loader_exports_SOURCE_DIR}/vulkan-1.def"
        -l "${fv_vulkan_import}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
        COMMAND_ERROR_IS_FATAL ANY)
    add_library(Vulkan::Vulkan STATIC IMPORTED)
    set_target_properties(Vulkan::Vulkan PROPERTIES
        IMPORTED_LOCATION "${fv_vulkan_import}"
        INTERFACE_INCLUDE_DIRECTORIES "${fv_vulkan_headers_SOURCE_DIR}/include")
else()
    find_package(Vulkan 1.2 REQUIRED)
    foreach(target Vulkan::Vulkan Vulkan::Headers)
        if(TARGET ${target})
            set_property(TARGET ${target} PROPERTY
                INTERFACE_INCLUDE_DIRECTORIES "${fv_vulkan_headers_SOURCE_DIR}/include")
        endif()
    endforeach()
endif()
find_package(Threads REQUIRED)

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
FetchContent_Declare(fv_vma
    URL https://codeload.github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/tar.gz/refs/tags/v3.1.0
    SOURCE_SUBDIR unused)
FetchContent_MakeAvailable(fv_glslang fv_vma)

add_library(foreverviewer_vk STATIC
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/vk/device.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/vk/resources.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/vk/program.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/vk/program_cache.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/vk/spirv_lint.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/vk/pipeline.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/vk/frame.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/vk/gpu.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/vk/kernels.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/vk/video_encoder.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/vk/cull.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/vk/resident.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/vk/gpu_profile.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/vk/state_audit.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/vk/presenter.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app/vk/interop.cpp")
target_include_directories(foreverviewer_vk
    PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../src" "${fv_vma_SOURCE_DIR}/include")
target_link_libraries(foreverviewer_vk
    PUBLIC Vulkan::Vulkan Threads::Threads
    PRIVATE glslang::glslang glslang::SPIRV glslang::glslang-default-resource-limits)
target_compile_features(foreverviewer_vk PUBLIC cxx_std_17)
if(WIN32)
    target_compile_definitions(foreverviewer_vk PUBLIC NOMINMAX)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(foreverviewer_vk PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
    # VMA's implementation trips these; the layer's own code does not.
    set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/../src/app/vk/resources.cpp"
        PROPERTIES COMPILE_OPTIONS "-Wno-unused-variable;-Wno-unused-parameter;-Wno-unused-function")
endif()

# Compiles GLSL programs from a directory through the Vulkan rewrite.
add_executable(foreverviewer-vk-programs "${CMAKE_CURRENT_LIST_DIR}/../tools/vk_programs.cpp")
target_link_libraries(foreverviewer-vk-programs PRIVATE foreverviewer_vk)

add_executable(foreverviewer-vk-gpu-tests "${CMAKE_CURRENT_LIST_DIR}/../tests/vk_gpu_tests.cpp")
target_link_libraries(foreverviewer-vk-gpu-tests PRIVATE foreverviewer_vk)

add_executable(foreverviewer-vk-cull-tests "${CMAKE_CURRENT_LIST_DIR}/../tests/vk_cull_tests.cpp")
target_link_libraries(foreverviewer-vk-cull-tests PRIVATE foreverviewer_vk)

# CPU cost per draw through DrawState (tools/vk_draw_benchmark.cpp).
add_executable(foreverviewer-vk-draw-benchmark "${CMAKE_CURRENT_LIST_DIR}/../tools/vk_draw_benchmark.cpp")
target_link_libraries(foreverviewer-vk-draw-benchmark PRIVATE foreverviewer_vk)
