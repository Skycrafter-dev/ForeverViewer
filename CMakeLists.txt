cmake_minimum_required(VERSION 3.21)

project(ForeverViewer VERSION 0.3.0 LANGUAGES CXX)

option(FOREVERVALIDATOR_BUILD_CLI "Build the inherited ForeverValidator CLI"
       OFF)
option(FOREVERVIEWER_BUILD_APP "Build the ForeverViewer application"
       ${PROJECT_IS_TOP_LEVEL})
option(FOREVERVIEWER_BUILD_RENDER_LIBRARY
       "Build the embeddable foreverviewer_render library" ON)
option(FOREVERVIEWER_BUILD_FOREVERTAS_MODULE
       "Build the ForeverTAS render module (forevertas/)" OFF)
option(FOREVERVIEWER_BUILD_RACE
       "Build race playback (the simulation) on top of the renderer" ON)
option(FOREVERVIEWER_WITH_FFMPEG
       "Play Bink videos (adverts, screens) through FFmpeg; off keeps their still image"
       ON)
option(FOREVERVIEWER_WITH_WINDOW
       "The renderer's own window (GLFW); off leaves windows to the host"
       ON)
option(FOREVERVIEWER_BUILD_EXAMPLES "Build the example programs"
       ${PROJECT_IS_TOP_LEVEL})
option(FOREVERVIEWER_SHARED
       "Also build self-contained shared libraries exporting only the API"
       OFF)
option(FOREVERVIEWER_INSTALL
       "Install the shared libraries, headers and package files"
       ${PROJECT_IS_TOP_LEVEL})
set(FOREVERVIEWER_BUILD_RENDERER OFF)
if(FOREVERVIEWER_BUILD_APP OR FOREVERVIEWER_BUILD_RENDER_LIBRARY)
    set(FOREVERVIEWER_BUILD_RENDERER ON)
endif()
if(FOREVERVIEWER_BUILD_APP AND NOT FOREVERVIEWER_BUILD_RACE)
    message(FATAL_ERROR "FOREVERVIEWER_BUILD_APP needs FOREVERVIEWER_BUILD_RACE")
endif()
if(FOREVERVIEWER_SHARED)
    # Archives linked whole into the shared libraries.
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()
option(FOREVERVALIDATOR_BUILD_TESTS "Build ForeverValidator public tests" OFF)
option(FOREVERVALIDATOR_BUILD_BENCHMARKS
       "Build ForeverValidator developer benchmarks" OFF)
option(FOREVERVALIDATOR_BUILD_TOOLS
       "Build inherited ForeverValidator inspection tools"
       ${FOREVERVALIDATOR_BUILD_TESTS})
option(FOREVERVALIDATOR_ENABLE_RELEASE_IPO
       "Enable supported GCC or Clang interprocedural optimization in Release builds"
       ON)
option(FOREVERVALIDATOR_ENABLE_CUDA
       "Build the optional NVIDIA CUDA simulation backend" OFF)
set(FOREVERVALIDATOR_CUDA_SPLIT_COMPILE_JOBS "1" CACHE STRING
    "Parallel NVCC optimization jobs per CUDA translation unit; may change code generation (1 disables)")
set(FOREVERVALIDATOR_CUDA_SEARCH_PREBUILT_OBJECT "" CACHE FILEPATH
    "Exact prebuilt cuda_search_executor object for release/CI reuse")

if(FOREVERVALIDATOR_ENABLE_CUDA)
    include(CheckLanguage)
    check_language(CUDA)
    if(NOT CMAKE_CUDA_COMPILER)
        message(FATAL_ERROR
            "FOREVERVALIDATOR_ENABLE_CUDA is ON, but no CUDA compiler "
            "was found")
    endif()
    enable_language(CUDA)
    find_package(CUDAToolkit REQUIRED)
    if(NOT ("${FOREVERVALIDATOR_CUDA_SPLIT_COMPILE_JOBS}"
            MATCHES "^[1-9][0-9]*$"))
        message(FATAL_ERROR
            "FOREVERVALIDATOR_CUDA_SPLIT_COMPILE_JOBS must be a positive "
            "integer")
    endif()
    if(NOT ("${FOREVERVALIDATOR_CUDA_SPLIT_COMPILE_JOBS}" STREQUAL "1"))
        include(CheckCompilerFlag)
        check_compiler_flag(
            CUDA
            "--split-compile=${FOREVERVALIDATOR_CUDA_SPLIT_COMPILE_JOBS}"
            FOREVERVALIDATOR_CUDA_SPLIT_COMPILE_SUPPORTED)
    endif()
endif()

set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(ZLIB REQUIRED)

set(FOREVERVALIDATOR_RELEASE_IPO_AVAILABLE OFF)
# GCC (LTO) or Clang (ThinLTO; needs a linker with LTO support, for example
# -fuse-ld=lld) outside MSVC-style drivers.
if(FOREVERVALIDATOR_ENABLE_RELEASE_IPO AND
   (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR
    (CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND
     NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")))
    include(CheckIPOSupported)
    check_ipo_supported(
        RESULT FOREVERVALIDATOR_RELEASE_IPO_AVAILABLE
        OUTPUT FOREVERVALIDATOR_RELEASE_IPO_ERROR
        LANGUAGES CXX)
    if(NOT FOREVERVALIDATOR_RELEASE_IPO_AVAILABLE)
        message(WARNING
            "${CMAKE_CXX_COMPILER_ID} Release IPO is unavailable; using the "
            "portable non-IPO build: ${FOREVERVALIDATOR_RELEASE_IPO_ERROR}")
    endif()
elseif(FOREVERVALIDATOR_ENABLE_RELEASE_IPO)
    message(STATUS
        "Release IPO is enabled only for GCC and Clang; using the portable "
        "non-IPO build")
endif()

file(GLOB_RECURSE FOREVERVALIDATOR_CORE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/format/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/scene/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/validation/api/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/validation/evaluation/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/validation/planning/*.cpp")
list(FILTER FOREVERVALIDATOR_CORE_SOURCES EXCLUDE REGEX
    "/simulation/backends/cuda/(cuda_driver_shim|cuda_session_specialization)\.cpp$")
if(FOREVERVIEWER_BUILD_RENDERER)
    set(FOREVERVIEWER_CORE_SOURCES ${FOREVERVALIDATOR_CORE_SOURCES})
    # ELF links let --gc-sections discard the unreachable references to the
    # alternate backends. PE links report them as undefined first, so
    # Windows builds compile those backends for --gc-sections to discard.
    if(NOT WIN32)
        list(FILTER FOREVERVIEWER_CORE_SOURCES EXCLUDE REGEX
            "/simulation/backends/(batched|cuda|optimized_cpu|speculative_ticking)/")
    endif()
    # Scenes (assets, maps, render scenes) build without the simulation;
    # the simulation and validation build on top of them.
    set(FOREVERVIEWER_SCENE_SOURCES ${FOREVERVIEWER_CORE_SOURCES})
    list(FILTER FOREVERVIEWER_SCENE_SOURCES INCLUDE REGEX
        "/src/(engine|format|scene)/")
    list(FILTER FOREVERVIEWER_CORE_SOURCES EXCLUDE REGEX
        "/src/(engine|format|scene)/")
endif()
file(GLOB_RECURSE FOREVERVALIDATOR_JSON_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/validation/serialization/*.cpp")
file(GLOB_RECURSE FOREVERVALIDATOR_NATIVE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/native/*.cpp")
file(GLOB_RECURSE FOREVERVALIDATOR_CLI_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/app/cli/*.cpp")

function(forevervalidator_configure_target target)
    target_compile_features(${target} PUBLIC cxx_std_17)
    target_compile_definitions(${target} PRIVATE
        NOMINMAX
        OPENSSL_SUPPRESS_DEPRECATED)
    if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC" OR MSVC)
        target_compile_options(${target} PRIVATE
            "$<$<COMPILE_LANGUAGE:CXX>:/W4>"
            "$<$<COMPILE_LANGUAGE:CXX>:/wd4996>"
            # Compound literals (Vec3){...} in the simulation core.
            "$<$<COMPILE_LANGUAGE:CXX>:/wd4576>"
            # renderer.cpp exceeds COFF's default section count.
            "$<$<COMPILE_LANGUAGE:CXX>:/bigobj>"
            # IEEE arithmetic without contraction, as -ffp-contract=off on
            # GCC (/fp:strict's exception semantics block optimisation).
            "$<$<COMPILE_LANGUAGE:CXX>:/fp:precise>"
            "$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:Clang>>:/clang:-ffp-contract=off>")
    else()
        target_compile_options(${target} PRIVATE
            "$<$<COMPILE_LANGUAGE:CXX>:-Wall>"
            "$<$<COMPILE_LANGUAGE:CXX>:-Wextra>"
            "$<$<COMPILE_LANGUAGE:CXX>:-Wno-deprecated-declarations>"
            "$<$<COMPILE_LANGUAGE:CXX>:-ffp-contract=off>"
            "$<$<COMPILE_LANGUAGE:CXX>:-frandom-seed=forevervalidator>"
            "$<$<COMPILE_LANGUAGE:CXX>:-ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=.>")
    endif()
endfunction()

set(FOREVERVALIDATOR_BUILD_INHERITED OFF)
if(FOREVERVALIDATOR_BUILD_CLI OR FOREVERVALIDATOR_BUILD_TESTS OR
   FOREVERVALIDATOR_BUILD_BENCHMARKS OR FOREVERVALIDATOR_BUILD_TOOLS)
    set(FOREVERVALIDATOR_BUILD_INHERITED ON)
endif()

if(FOREVERVALIDATOR_BUILD_INHERITED)
add_library(forevervalidator_core STATIC ${FOREVERVALIDATOR_CORE_SOURCES})
add_library(ForeverValidator::core ALIAS forevervalidator_core)
target_include_directories(forevervalidator_core
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(forevervalidator_core
    PUBLIC OpenSSL::Crypto ZLIB::ZLIB)
forevervalidator_configure_target(forevervalidator_core)
if(FOREVERVALIDATOR_ENABLE_CUDA)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(FOREVERVALIDATOR_CUDA_SEARCH_LTO_IR
        "${CMAKE_CURRENT_BINARY_DIR}/generated/forevervalidator_cuda_search.ltoir")
    set(FOREVERVALIDATOR_CUDA_SEARCH_LTO_HEADER
        "${CMAKE_CURRENT_BINARY_DIR}/generated/forevervalidator_cuda_search_lto_ir.h")
    file(GLOB_RECURSE FOREVERVALIDATOR_CUDA_SPECIALIZATION_HEADERS
        CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/*.cuh")
    set(FOREVERVALIDATOR_CUDA_COMPILER_COMMAND
        "${CMAKE_CUDA_COMPILER}")
    if(CMAKE_CUDA_COMPILER_LAUNCHER)
        set(FOREVERVALIDATOR_CUDA_COMPILER_COMMAND
            ${CMAKE_CUDA_COMPILER_LAUNCHER}
            "${CMAKE_CUDA_COMPILER}")
    endif()
    add_custom_command(
        OUTPUT "${FOREVERVALIDATOR_CUDA_SEARCH_LTO_IR}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory
                "${CMAKE_CURRENT_BINARY_DIR}/generated"
        COMMAND ${FOREVERVALIDATOR_CUDA_COMPILER_COMMAND}
                -O3 -DNDEBUG -std=c++17 -arch=sm_75
                --fmad=false --prec-div=true --prec-sqrt=true --ftz=false
                -DFOREVERVALIDATOR_HAS_CUDA=1
                -DFOREVERVALIDATOR_RELEASE_IPO_BUILD=1
                -DFOREVERVALIDATOR_CUDA_RESEARCH_SESSION_LTO=1
                -DNOMINMAX -DOPENSSL_SUPPRESS_DEPRECATED
                "-I${CMAKE_CURRENT_SOURCE_DIR}/include"
                "-I${CMAKE_CURRENT_SOURCE_DIR}/src"
                -dlto -ltoir
                "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/cuda_search_executor.cu"
                -o "${FOREVERVALIDATOR_CUDA_SEARCH_LTO_IR}"
        DEPENDS
                "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/cuda_search_executor.cu"
                ${FOREVERVALIDATOR_CUDA_SPECIALIZATION_HEADERS}
        VERBATIM)
    add_custom_command(
        OUTPUT "${FOREVERVALIDATOR_CUDA_SEARCH_LTO_HEADER}"
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_binary.py"
                --input "${FOREVERVALIDATOR_CUDA_SEARCH_LTO_IR}"
                --output "${FOREVERVALIDATOR_CUDA_SEARCH_LTO_HEADER}"
                --symbol ForeverValidatorCudaSearchLtoIr
        DEPENDS
                "${FOREVERVALIDATOR_CUDA_SEARCH_LTO_IR}"
                "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_binary.py"
        VERBATIM)
    add_custom_target(forevervalidator_cuda_search_lto
        DEPENDS "${FOREVERVALIDATOR_CUDA_SEARCH_LTO_HEADER}")
    add_dependencies(forevervalidator_core
        forevervalidator_cuda_search_lto)
    target_sources(forevervalidator_core PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/cuda_backend.cu"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/cuda_arithmetic_certification.cu"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/cuda_dynamics_certification.cu"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/cuda_collision_certification.cu"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/cuda_physics_step_certification.cu"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/cuda_race_certification.cu"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/cuda_vehicle_prefix_certification.cu"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/cuda_vehicle_force_certification.cu"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/cuda_stunt_certification.cu"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/cuda_scene_storage.cu"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/cuda_driver_shim.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/cuda_session_specialization.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/cuda_timeline_executor.cu")
    if(FOREVERVALIDATOR_CUDA_SEARCH_PREBUILT_OBJECT)
        if(NOT EXISTS "${FOREVERVALIDATOR_CUDA_SEARCH_PREBUILT_OBJECT}")
            message(FATAL_ERROR
                "FOREVERVALIDATOR_CUDA_SEARCH_PREBUILT_OBJECT does not exist: "
                "${FOREVERVALIDATOR_CUDA_SEARCH_PREBUILT_OBJECT}")
        endif()
        set_source_files_properties(
            "${FOREVERVALIDATOR_CUDA_SEARCH_PREBUILT_OBJECT}"
            PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
        target_sources(forevervalidator_core PRIVATE
            "${FOREVERVALIDATOR_CUDA_SEARCH_PREBUILT_OBJECT}")
        message(STATUS
            "ForeverValidator using prebuilt CUDA search object: "
            "${FOREVERVALIDATOR_CUDA_SEARCH_PREBUILT_OBJECT}")
    else()
        target_sources(forevervalidator_core PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/cuda/cuda_search_executor.cu")
    endif()
    target_include_directories(forevervalidator_core PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_link_libraries(forevervalidator_core PUBLIC
        CUDA::cudart CUDA::nvrtc CUDA::nvJitLink)
    target_compile_definitions(forevervalidator_core PUBLIC
        FOREVERVALIDATOR_HAS_CUDA=1)
    target_compile_options(forevervalidator_core PRIVATE
        "$<$<COMPILE_LANGUAGE:CUDA>:--fmad=false>"
        "$<$<COMPILE_LANGUAGE:CUDA>:--prec-div=true>"
        "$<$<COMPILE_LANGUAGE:CUDA>:--prec-sqrt=true>"
        "$<$<COMPILE_LANGUAGE:CUDA>:--ftz=false>"
        "$<$<COMPILE_LANGUAGE:CUDA>:-Xcompiler=-ffp-contract=off>")
    if(FOREVERVALIDATOR_CUDA_SPLIT_COMPILE_SUPPORTED AND
       NOT ("${FOREVERVALIDATOR_CUDA_SPLIT_COMPILE_JOBS}" STREQUAL "1"))
        target_compile_options(forevervalidator_core PRIVATE
            "$<$<COMPILE_LANGUAGE:CUDA>:--split-compile=${FOREVERVALIDATOR_CUDA_SPLIT_COMPILE_JOBS}>")
    endif()
    set_target_properties(forevervalidator_core PROPERTIES
        CUDA_STANDARD 17
        CUDA_STANDARD_REQUIRED ON
        CUDA_EXTENSIONS OFF
        CUDA_SEPARABLE_COMPILATION OFF)
    if(NOT DEFINED CMAKE_CUDA_ARCHITECTURES)
        if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
            set_property(TARGET forevervalidator_core PROPERTY
                CUDA_ARCHITECTURES native)
        else()
            set_property(TARGET forevervalidator_core PROPERTY
                CUDA_ARCHITECTURES "75-real;80-real;86")
        endif()
    endif()
    message(STATUS "ForeverValidator CUDA backend enabled")
else()
    message(STATUS
        "ForeverValidator CUDA backend disabled "
        "(set FOREVERVALIDATOR_ENABLE_CUDA=ON to enable)")
endif()

if(FOREVERVALIDATOR_RELEASE_IPO_AVAILABLE)
    set_property(TARGET forevervalidator_core PROPERTY
        INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
    target_compile_definitions(forevervalidator_core PRIVATE
        "$<$<CONFIG:Release>:FOREVERVALIDATOR_RELEASE_IPO_BUILD=1>")
    # Keep Reference routing and its observable mesh boundary as ordinary
    # externally visible code while the OptimizedCpu hot graph uses GCC IPA.
    set_source_files_properties(
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/backends/reference/reference_backend.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/physics/geometry/mesh_collision_queries.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/runtime/replay_simulation_runtime.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/simulation/runtime/replay_simulation_session.cpp"
        PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Release>:-fno-lto>")
endif()

if(FOREVERVALIDATOR_BUILD_CLI OR FOREVERVALIDATOR_BUILD_TESTS)
    add_library(forevervalidator_json STATIC ${FOREVERVALIDATOR_JSON_SOURCES})
    add_library(ForeverValidator::json ALIAS forevervalidator_json)
    target_include_directories(forevervalidator_json
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator_json PUBLIC forevervalidator_core)
    forevervalidator_configure_target(forevervalidator_json)
endif()

add_library(forevervalidator_native STATIC ${FOREVERVALIDATOR_NATIVE_SOURCES})
add_library(ForeverValidator::native ALIAS forevervalidator_native)
target_include_directories(forevervalidator_native
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(forevervalidator_native PUBLIC forevervalidator_core)
forevervalidator_configure_target(forevervalidator_native)
endif()

if(FOREVERVIEWER_BUILD_RENDERER)
    find_package(JPEG REQUIRED)
    if(FOREVERVIEWER_WITH_FFMPEG)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
            libavformat libavcodec libswscale libavutil)
    endif()
    # The renderer's window, the race benchmark's window mode and the host
    # examples use GLFW.
    if(FOREVERVIEWER_WITH_WINDOW OR FOREVERVALIDATOR_BUILD_BENCHMARKS OR
       FOREVERVIEWER_BUILD_EXAMPLES)
        find_package(glfw3 REQUIRED)
    endif()
    # GLM is header only: the system's or one under CMAKE_PREFIX_PATH.
    find_path(FOREVERVIEWER_GLM_INCLUDE_DIR glm/glm.hpp REQUIRED)
    include(cmake/Vulkan.cmake)
    # The installed PreLight consumer compiles entirely in-process on Linux
    # and in MinGW-w64 Windows builds. Other platforms retain the existing
    # renderer pending qualification.
    set(FOREVERVIEWER_VKD3D_PREBUILT "" CACHE PATH
        "Prebuilt authored-shader compiler of a MinGW-w64 build (MSVC builds)")
    if((CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING) OR
       MINGW OR FOREVERVIEWER_VKD3D_PREBUILT)
        include(cmake/AuthoredShaders.cmake)
    endif()

    # Installed assets, maps and render scenes: everything the renderer needs
    # from the game, without the simulation.
    add_library(foreverviewer_scene STATIC ${FOREVERVIEWER_SCENE_SOURCES})
    target_include_directories(foreverviewer_scene
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(foreverviewer_scene
        PUBLIC OpenSSL::Crypto ZLIB::ZLIB)
    forevervalidator_configure_target(foreverviewer_scene)

    # The viewer is a reference-backend specialization, not a frontend linked
    # to the multi-backend validator archive. Give it an independently filtered
    # core so enabling tests or developer tools cannot pull alternate engines
    # into the shipped executable.
    add_library(foreverviewer_core STATIC ${FOREVERVIEWER_CORE_SOURCES})
    target_include_directories(foreverviewer_core
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(foreverviewer_core PUBLIC foreverviewer_scene)
    target_compile_definitions(foreverviewer_core PRIVATE
        FOREVERVIEWER_REFERENCE_ONLY=1)
    forevervalidator_configure_target(foreverviewer_core)

    add_library(foreverviewer_native STATIC ${FOREVERVALIDATOR_NATIVE_SOURCES})
    target_include_directories(foreverviewer_native
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(foreverviewer_native PUBLIC foreverviewer_scene)
    forevervalidator_configure_target(foreverviewer_native)

    # No IPO (LTO) in the viewer's archives: hosts link them into their own
    # programs, and LTO bytecode breaks under some host flags (for example
    # -mno-direct-extern-access, which Qt 6 adds) and costs every host link.

    # The renderer: scenes from installed maps or caller-authored blocks,
    # drawn through Vulkan. Links no simulation; games and tools embed it
    # through include/foreverviewer/embed.h.
    add_library(foreverviewer_render STATIC
        src/app/assets/asset_provider.cpp
        src/app/assets/game_files.cpp
        src/app/assets/pack_source.cpp
        src/app/embed/embed.cpp
        src/app/embed/embed_crowd.cpp
        src/app/embed/embed_skins.cpp
        src/app/render_api/render_api.cpp
        src/app/render_api/flat_map.cpp
        src/app/render_api/share_test.cpp
        src/app/render_api/video_encode_api.cpp
        src/app/render_api/render_api_window.cpp
        src/app/viewer/block_skin_images.cpp
        src/app/viewer/debug_overlay.cpp
        src/app/viewer/installed_user_content.cpp
        src/app/viewer/renderer.cpp
        src/app/viewer/render_diagnostics.cpp
        src/app/viewer/draw/instance_draw.cpp
        src/app/viewer/draw/renderer_game_window.cpp
        src/app/viewer/draw/game_values_gpu.cpp
        src/app/viewer/draw/instance_classification.cpp
        src/app/viewer/frame/frame_setup.cpp
        src/app/viewer/draw/world_frame_uniforms.cpp
        src/app/viewer/shadows/shadow_dump.cpp
        src/app/viewer/vehicle/ghost_pose.cpp
        src/app/viewer/crowd/crowd.cpp
        src/app/viewer/crowd/crowd_mesh.cpp
        src/app/viewer/crowd/crowd_raster.cpp
        src/app/viewer/crowd/crowd_rays.cpp
        src/app/viewer/crowd/crowd_shading.cpp
        src/app/viewer/crowd/crowd_shadows.cpp
        src/app/viewer/crowd/crowd_glass.cpp
        src/app/viewer/crowd/crowd_flares.cpp
        src/app/viewer/crowd/crowd_light.cpp
        src/app/viewer/crowd/crowd_local_lights.cpp
        src/app/viewer/crowd/crowd_hemi.cpp
        src/app/viewer/crowd/crowd_wheels.cpp
        src/app/viewer/vehicle/vehicle_hemisphere.cpp
        src/app/viewer/water/vdep_capture.cpp
        src/app/viewer/water/water_captures.cpp
        src/app/viewer/frame/main_view_culling.cpp
        src/app/viewer/draw/instance_recorder.cpp
        src/app/viewer/draw/main_queue.cpp
        src/app/viewer/clouds/cloud_light_occlusion.cpp
        src/app/viewer/draw/programs.cpp
        src/app/viewer/draw/sprite_sorting.cpp
        src/app/viewer/draw/texture_upload.cpp
        src/app/viewer/scene/installed_assets.cpp
        src/app/viewer/scene/scene_diagnostics.cpp
        src/app/viewer/scene/scene_upload.cpp
        src/app/viewer/scene/lightmap_upload.cpp
        src/app/viewer/scene/material_textures.cpp
        src/app/viewer/scene/material_upload.cpp
        src/app/viewer/scene/mood_upload.cpp
        src/app/viewer/scene/prelight.cpp
        src/app/viewer/shadows/shadow_cascades.cpp
        src/app/viewer/passes/deferred_occlusion.cpp
        src/app/viewer/passes/main_pass.cpp
        src/app/viewer/passes/off_scene.cpp
        src/app/viewer/passes/particles_fog.cpp
        src/app/viewer/shadows/shadow_cascade_pass.cpp
        src/app/viewer/vehicle/particle_presentations.cpp
        src/app/viewer/post/colors_effect.cpp
        src/app/viewer/post/composite.cpp
        src/app/viewer/post/scene_fx.cpp
        src/app/viewer/vehicle/car_hologram.cpp
        src/app/viewer/hud/race_hud.cpp
        src/app/viewer/frame/frame_camera.cpp
        src/app/viewer/frame/frame_clock.cpp
        src/app/viewer/frame/instance_poses.cpp
        src/app/viewer/frame/instance_table.cpp
        src/app/viewer/frame/mip_selection.cpp
        src/app/viewer/lighting/directional_body.cpp
        src/app/viewer/lighting/headlights.cpp
        src/app/viewer/lighting/light_grid.cpp
        src/app/viewer/lighting/lamp_reflections.cpp
        src/app/viewer/lighting/light_from_map.cpp
        src/app/viewer/lighting/local_lights.cpp
        src/app/viewer/vehicle/light_from_map_camera.cpp
        src/app/viewer/vehicle/vehicle_frame.cpp
        src/app/viewer/vehicle/particle_simulation.cpp
        src/app/viewer/vehicle/vehicle_particles.cpp
        src/app/viewer/vehicle/falling_leaves.cpp
        src/app/viewer/vehicle/vehicle_visual_rig.cpp
        src/app/viewer/renderer_resident_window.cpp
        src/app/viewer/renderer_water_capture.cpp
        src/app/viewer/renderer_vehicle_shadows.cpp
        src/app/viewer/renderer_transparent.cpp
        src/app/viewer/renderer_flares.cpp
        src/app/viewer/presentation_state.cpp
        src/app/viewer/standalone_lightmap_baker.cpp
        src/app/viewer/lightmap/bake_casters.cpp
        src/app/viewer/lightmap/bake_raster.cpp
        src/app/viewer/lightmap/bake_sampling.cpp
        src/app/viewer/lightmap/bake_scene.cpp
        src/app/viewer/lightmap/bake_shadows.cpp
        src/app/viewer/lightmap/bake_testing.cpp
        src/app/viewer/lightmap/prelight_mappings.cpp
        src/app/viewer/lightmap/vpacker_scene.cpp
        src/app/viewer/lightmap_gpu_baker.cpp
        src/app/viewer/lightmap_bake_pipeline.cpp
        src/app/viewer/lightmap_bc1_gpu.cpp
        src/app/viewer/standalone_lightmap_cache.cpp)
    add_library(ForeverViewer::render ALIAS foreverviewer_render)
    if(FOREVERVIEWER_WITH_FFMPEG)
        target_sources(foreverviewer_render PRIVATE
            src/app/viewer/video_playback.cpp)
        target_link_libraries(foreverviewer_render PRIVATE PkgConfig::FFMPEG)
    else()
        target_sources(foreverviewer_render PRIVATE
            src/app/viewer/video_playback_none.cpp)
    endif()
    if(FOREVERVIEWER_WITH_WINDOW)
        target_sources(foreverviewer_render PRIVATE
            src/app/viewer/render_window_glfw.cpp)
        target_link_libraries(foreverviewer_render PRIVATE glfw)
    else()
        target_sources(foreverviewer_render PRIVATE
            src/app/viewer/render_window_none.cpp)
    endif()
    target_include_directories(foreverviewer_render
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
               "$<BUILD_INTERFACE:${FOREVERVIEWER_GLM_INCLUDE_DIR}>"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    # The renderer's GLSL programs (src/app/viewer/shaders) as char arrays,
    # one generated header per file (shader.stage -> shader_stage.h) holding
    # its symbol: MSVC limits string literals to 64 KB.
    set(fv_world_shaders "${CMAKE_CURRENT_BINARY_DIR}/generated/world_shaders")
    set(fv_embedded_shaders
        world.vert WorldVertexShaderSource
        world.frag WorldFragmentShaderSource
        hemi.vert HemiVertexShader
        hemi.frag HemiFragmentShader
        light_from_map.vert LightFromMapVertexShader
        light_from_map_mip.frag LightFromMapMipFragmentShader
        light_from_map.frag LightFromMapFragmentShader
        shadow.vert ShadowVertexShader
        vehicle_projector.vert VehicleProjectorVertexShader
        vehicle_projector.frag VehicleProjectorFragmentShader
        vehicle_flare.vert VehicleFlareVertexShader
        vehicle_flare.frag VehicleFlareFragmentShader
        vehicle_particle.vert VehicleParticleVertexShader
        vehicle_particle.frag VehicleParticleFragmentShader
        vehicle_flare_occlusion.vert VehicleFlareOcclusionVertexShader
        vehicle_flare_occlusion.frag VehicleFlareOcclusionFragmentShader
        shadow.frag ShadowFragmentShader
        shadow_opaque.frag ShadowOpaqueFragmentShader
        vehicle_shadow_caster.vert VehicleShadowCasterVertexShader
        vehicle_shadow_caster.frag VehicleShadowCasterFragmentShader
        vehicle_shadow_blur.vert VehicleShadowBlurVertexShader
        vehicle_shadow_blur.frag VehicleShadowBlurFragmentShader
        vehicle_shadow_receiver.vert VehicleShadowReceiverVertexShader
        vehicle_shadow_receiver.frag VehicleShadowReceiverFragmentShader
        shadow_receiver_pass.vert ShadowReceiverPassVertexShader
        shadow_receiver_pass.frag ShadowReceiverPassFragmentShader
        cloud_light_occ.vert CloudLightOccVertexShader
        cloud_light_occ.frag CloudLightOccFragmentShader
        cloud_light_occ_copy.frag CloudLightOccCopyFragmentShader
        post.vert PostVertexShader
        vdep_gutter.frag VDepGutterFragmentShader
        depth_blur.frag DepthBlurFragmentShader
        post.frag PostFragmentShader
        fog.frag FogFragmentShader
        bloom.frag BloomFragmentShader
        colors.frag ColorsFragmentShader
        sky.vert SkyVertexShader
        sky.frag SkyFragmentShader
        hud.vert HudVertexShader
        hud.frag HudFragmentShader
        lamp_reflection.vert LampReflectionVertexShader
        lamp_reflection.frag LampReflectionFragmentShader
    )
    # world.frag's pieces (#pragma fv_include, see cmake/embed_text.cmake).
    file(GLOB fv_world_shader_pieces CONFIGURE_DEPENDS
         "${CMAKE_CURRENT_SOURCE_DIR}/src/app/viewer/shaders/world/*.glsl")
    list(LENGTH fv_embedded_shaders fv_embedded_count)
    math(EXPR fv_embedded_last "${fv_embedded_count} - 1")
    foreach(index RANGE 0 ${fv_embedded_last} 2)
        math(EXPR symbol_index "${index} + 1")
        list(GET fv_embedded_shaders ${index} file)
        list(GET fv_embedded_shaders ${symbol_index} symbol)
        string(REPLACE "." "_" header "${file}")
        add_custom_command(OUTPUT "${fv_world_shaders}/${header}.h"
            COMMAND "${CMAKE_COMMAND}"
                "-DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/src/app/viewer/shaders/${file}"
                "-DOUTPUT=${fv_world_shaders}/${header}.h" "-DSYMBOL=${symbol}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_text.cmake"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/app/viewer/shaders/${file}"
                    ${fv_world_shader_pieces}
                    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_text.cmake"
            VERBATIM)
        target_sources(foreverviewer_render PRIVATE "${fv_world_shaders}/${header}.h")
    endforeach()
    target_include_directories(foreverviewer_render PRIVATE "${fv_world_shaders}")
    # What the occluder pre-pass relies on in world.frag.
    add_executable(foreverviewer-world-occluder-rule-tests tests/world_occluder_rule_tests.cpp
        "${fv_world_shaders}/world_frag.h")
    target_include_directories(foreverviewer-world-occluder-rule-tests PRIVATE "${fv_world_shaders}")
    add_test(NAME foreverviewer-world-occluder-rule COMMAND foreverviewer-world-occluder-rule-tests)
    # The crowd's packed runs.
    add_executable(foreverviewer-crowd-runs-tests tests/crowd_runs_tests.cpp)
    target_include_directories(foreverviewer-crowd-runs-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_include_directories(foreverviewer-crowd-runs-tests SYSTEM PRIVATE "${FOREVERVIEWER_GLM_INCLUDE_DIR}")
    add_test(NAME foreverviewer-crowd-runs COMMAND foreverviewer-crowd-runs-tests)
    add_executable(foreverviewer-crowd-value-bounds-tests tests/crowd_value_bounds_tests.cpp)
    target_include_directories(foreverviewer-crowd-value-bounds-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    add_test(NAME foreverviewer-crowd-value-bounds COMMAND foreverviewer-crowd-value-bounds-tests)
    add_executable(foreverviewer-crowd-mesh-cache-tests tests/crowd_mesh_cache_tests.cpp)
    target_include_directories(foreverviewer-crowd-mesh-cache-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_include_directories(foreverviewer-crowd-mesh-cache-tests SYSTEM PRIVATE "${FOREVERVIEWER_GLM_INCLUDE_DIR}")
    add_test(NAME foreverviewer-crowd-mesh-cache COMMAND foreverviewer-crowd-mesh-cache-tests)
    # The crowd's levels of detail are simplified with meshoptimizer (MIT).
    include(FetchContent)
    FetchContent_Declare(fv_meshoptimizer
        URL https://codeload.github.com/zeux/meshoptimizer/tar.gz/refs/tags/v0.22
        URL_HASH SHA256=e296cf0685b6421f84bd8a44d0a3cca82a219500f11c793dfbb6087ec86bb1a3
        SOURCE_SUBDIR unused)
    FetchContent_MakeAvailable(fv_meshoptimizer)
    file(GLOB fv_meshoptimizer_sources "${fv_meshoptimizer_SOURCE_DIR}/src/*.cpp")
    add_library(foreverviewer_meshoptimizer STATIC ${fv_meshoptimizer_sources})
    target_include_directories(foreverviewer_meshoptimizer PUBLIC "${fv_meshoptimizer_SOURCE_DIR}/src")
    set_target_properties(foreverviewer_meshoptimizer PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_link_libraries(foreverviewer_render PRIVATE foreverviewer_meshoptimizer)
    target_link_libraries(foreverviewer_render PUBLIC
        foreverviewer_native
        foreverviewer_scene
        foreverviewer_vk
        JPEG::JPEG)
    if(WIN32)
        # Known folders locate a native TMUF install and its user content.
        target_link_libraries(foreverviewer_render PUBLIC shell32 ole32 uuid)
    endif()
    if(TARGET foreverviewer_authored_shaders)
        target_link_libraries(foreverviewer_render PUBLIC
            foreverviewer_authored_shaders)
        target_compile_definitions(foreverviewer_render PRIVATE
            FOREVERVIEWER_AUTHORED_SHADERS=1)
    endif()
    forevervalidator_configure_target(foreverviewer_render)

    # Race playback on the renderer: the simulation, race presentation
    # (cameras, ghosts, HUD) and replay files. Optional for render-only use.
    if(FOREVERVIEWER_BUILD_RACE)
    add_library(foreverviewer_race STATIC
        src/app/embed/embed_race.cpp
        src/app/embed/embed_replay.cpp
        src/app/render_api/render_race_api.cpp
        src/app/viewer/video_capture.cpp
        src/app/viewer/encoder/encoder_args.cpp
        src/app/viewer/encoder/ffmpeg_process.cpp
        src/app/viewer/encoder/video_encoder_backend.cpp)
    add_library(ForeverViewer::race ALIAS foreverviewer_race)
    target_include_directories(foreverviewer_race
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(foreverviewer_race PUBLIC
        foreverviewer_render
        foreverviewer_core)
    forevervalidator_configure_target(foreverviewer_race)

    # The map scene loader against the physics sandbox (same render scene).
    add_executable(foreverviewer-map-scene-tests EXCLUDE_FROM_ALL
        tests/map_scene_loader_tests.cpp)
    target_include_directories(foreverviewer-map-scene-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(foreverviewer-map-scene-tests PRIVATE
        foreverviewer_core foreverviewer_native)
    forevervalidator_configure_target(foreverviewer-map-scene-tests)
    endif()

    if(NOT MSVC)
        foreach(target foreverviewer_scene foreverviewer_core
                foreverviewer_native foreverviewer_render foreverviewer_race)
            if(NOT TARGET ${target})
                continue()
            endif()
            target_compile_options(${target} PRIVATE
                -ffunction-sections -fdata-sections)
        endforeach()
        # Every consumer of the filtered archives must discard unreachable
        # alternate-backend sections, including native renderer tests.
        target_link_options(foreverviewer_scene INTERFACE -Wl,--gc-sections)
    endif()

    if(FOREVERVALIDATOR_BUILD_TESTS AND FOREVERVIEWER_BUILD_RACE)
        add_executable(foreverviewer-long-run-race-tests tests/long_run_race_tests.cpp)
        target_include_directories(foreverviewer-long-run-race-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_definitions(foreverviewer-long-run-race-tests PRIVATE
            FOREVERVIEWER_LONG_RUN_PENDING_TEST=1)
        target_link_libraries(foreverviewer-long-run-race-tests PRIVATE foreverviewer_race)
        forevervalidator_configure_target(foreverviewer-long-run-race-tests)
        # Written replays read as TMUF reads them (run by hand: a map and a
        # replay TMUF saved, neither in the repository).
        add_executable(foreverviewer-replay-writer-tests tests/replay_writer_tests.cpp)
        target_include_directories(foreverviewer-replay-writer-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(foreverviewer-replay-writer-tests PRIVATE foreverviewer_race)
        forevervalidator_configure_target(foreverviewer-replay-writer-tests)
    endif()

    if(FOREVERVALIDATOR_BUILD_BENCHMARKS AND FOREVERVIEWER_BUILD_RACE)
        # Frame rate of replays through the embed API, on a headless GPU.
        add_executable(foreverviewer-race-benchmark tools/race_benchmark.cpp)
        target_include_directories(foreverviewer-race-benchmark PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(foreverviewer-race-benchmark PRIVATE
            foreverviewer_race glfw)
        forevervalidator_configure_target(foreverviewer-race-benchmark)
        # Texture kernels against their CPU references (exact bytes).
        add_executable(foreverviewer-texture-kernel-parity tools/texture_kernel_parity.cpp)
        target_include_directories(foreverviewer-texture-kernel-parity PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(foreverviewer-texture-kernel-parity PRIVATE
            foreverviewer_render)
        forevervalidator_configure_target(foreverviewer-texture-kernel-parity)
        add_executable(foreverviewer-lightmap-bake tools/lightmap_bake.cpp)
        target_include_directories(foreverviewer-lightmap-bake PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(foreverviewer-lightmap-bake PRIVATE
            foreverviewer_race)
        forevervalidator_configure_target(foreverviewer-lightmap-bake)
        # The bake pipeline (cache, background job) around a stand-in kernel.
        add_executable(foreverviewer-lightmap-bake-pipeline-tests
            tests/lightmap_bake_pipeline_tests.cpp)
        target_include_directories(foreverviewer-lightmap-bake-pipeline-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(foreverviewer-lightmap-bake-pipeline-tests PRIVATE
            foreverviewer_render)
        forevervalidator_configure_target(foreverviewer-lightmap-bake-pipeline-tests)
        add_test(NAME foreverviewer-lightmap-bake-pipeline
            COMMAND foreverviewer-lightmap-bake-pipeline-tests)
        # The GPU DXT1 encoder against the CPU one (needs a Vulkan device).
        add_executable(foreverviewer-lightmap-bc1-gpu-tests
            tests/lightmap_bc1_gpu_tests.cpp)
        target_include_directories(foreverviewer-lightmap-bc1-gpu-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(foreverviewer-lightmap-bc1-gpu-tests PRIVATE
            foreverviewer_render)
        forevervalidator_configure_target(foreverviewer-lightmap-bc1-gpu-tests)

        # What an OpenGL host pays to show frames: zero-copy against readback.
        find_library(FOREVERVIEWER_EGL_LIBRARY EGL)
        if(NOT WIN32 AND FOREVERVIEWER_EGL_LIBRARY)
            add_executable(foreverviewer-interop-gl-benchmark tools/interop_gl_benchmark.cpp)
            target_include_directories(foreverviewer-interop-gl-benchmark PRIVATE
                "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/tools")
            target_link_libraries(foreverviewer-interop-gl-benchmark PRIVATE
                foreverviewer_race "${FOREVERVIEWER_EGL_LIBRARY}")
            forevervalidator_configure_target(foreverviewer-interop-gl-benchmark)
        endif()
    endif()

    if(FOREVERVIEWER_BUILD_FOREVERTAS_MODULE AND FOREVERVIEWER_BUILD_RACE)
        add_subdirectory(forevertas)
    endif()

    if(FOREVERVIEWER_BUILD_EXAMPLES)
        # Programs on the public headers alone: a map to an image (C), a
        # window (GLFW), replay playback (race layer).
        add_subdirectory(examples/library)
    endif()
    if(FOREVERVIEWER_BUILD_EXAMPLES AND FOREVERVIEWER_BUILD_RACE)
        # Hosts showing the renderer's frames: OpenGL (shared memory) and a
        # Vulkan app sharing its device.
        set(examples glfw_gl_host vulkan_host)
        if(WIN32)
            list(APPEND examples d3d11_host d3d12_host)
        endif()
        foreach(example ${examples})
            string(REPLACE "_" "-" name "foreverviewer-example-${example}")
            add_executable(${name} examples/interop/${example}.cpp)
            target_include_directories(${name} PRIVATE
                "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/tools")
            target_link_libraries(${name} PRIVATE foreverviewer_race glfw)
            forevervalidator_configure_target(${name})
        endforeach()
        # A Qt host on QRhi sharing the device (Qt 6.6+ with ShaderTools).
        find_package(Qt6 6.6 QUIET COMPONENTS Gui ShaderTools OPTIONAL_COMPONENTS GuiPrivate)
        if(Qt6_FOUND AND TARGET Qt6::GuiPrivate)
            add_executable(foreverviewer-example-qt-rhi examples/interop/qt/qt_rhi_host.cpp)
            target_include_directories(foreverviewer-example-qt-rhi PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
            target_link_libraries(foreverviewer-example-qt-rhi PRIVATE
                foreverviewer_race Qt6::Gui Qt6::GuiPrivate)
            target_compile_definitions(foreverviewer-example-qt-rhi PRIVATE QT_NO_KEYWORDS)
            qt_add_shaders(foreverviewer-example-qt-rhi "frame_shaders"
                PREFIX "/"
                BASE examples/interop/qt
                FILES examples/interop/qt/frame.vert examples/interop/qt/frame.frag)
            forevervalidator_configure_target(foreverviewer-example-qt-rhi)
        endif()
        if(WIN32)
            target_link_libraries(foreverviewer-example-d3d11-host PRIVATE d3d11 dxgi d3dcompiler)
            target_link_libraries(foreverviewer-example-d3d12-host PRIVATE d3d12 dxgi d3dcompiler)
        endif()
    endif()

    if((FOREVERVALIDATOR_BUILD_BENCHMARKS OR FOREVERVALIDATOR_BUILD_TESTS) AND
       FOREVERVIEWER_BUILD_RACE)
        # The C render API against the embed API, frame for frame.
        add_executable(foreverviewer-render-api-test tests/render_api_test.cpp
            tests/render_api_test_window.cpp)
        target_include_directories(foreverviewer-render-api-test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(foreverviewer-render-api-test PRIVATE
            foreverviewer_race)
        forevervalidator_configure_target(foreverviewer-render-api-test)
        # The C header from C: compiles as C99, links, fails cleanly.
        enable_language(C)
        add_executable(foreverviewer-render-api-c-check tests/render_api_c_check.c)
        set_target_properties(foreverviewer-render-api-c-check PROPERTIES
            C_STANDARD 99 C_STANDARD_REQUIRED ON LINKER_LANGUAGE CXX)
        target_compile_options(foreverviewer-render-api-c-check PRIVATE
            $<$<C_COMPILER_ID:GNU,Clang>:-Wall -Wextra -pedantic -Werror>)
        target_link_libraries(foreverviewer-render-api-c-check PRIVATE
            foreverviewer_race)
    endif()

    if(FOREVERVIEWER_BUILD_APP)
        add_executable(foreverviewer src/app/viewer/main.cpp)
        target_include_directories(foreverviewer PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(foreverviewer PRIVATE foreverviewer_race)
        if(NOT MSVC)
            # ForeverViewer is the single product entry point. Keep inherited
            # validation APIs available in the archive, but do not retain
            # their unreachable CLI, search, differential, or alternate-backend
            # code in the viewer executable.
            target_compile_options(foreverviewer PRIVATE
                -ffunction-sections -fdata-sections)
            target_link_options(foreverviewer PRIVATE
                -Wl,--gc-sections)
        endif()
        forevervalidator_configure_target(foreverviewer)
    endif()

    include(cmake/Package.cmake)

    option(FOREVERVIEWER_BUILD_TESTS "Build the render module's test suite (ctest)" OFF)
    if(FOREVERVIEWER_BUILD_TESTS AND FOREVERVIEWER_BUILD_RACE)
        enable_testing()
        add_subdirectory(tests/module)
    endif()
endif()

if(FOREVERVALIDATOR_BUILD_CLI)
    add_executable(forevervalidator ${FOREVERVALIDATOR_CLI_SOURCES})
    target_include_directories(forevervalidator PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(forevervalidator PRIVATE
        forevervalidator_native
        forevervalidator_json
        forevervalidator_core)
    if(WIN32)
        target_link_libraries(forevervalidator PRIVATE
            ws2_32
            gdi32
            crypt32)
    endif()
    if(MINGW)
        target_link_options(forevervalidator PRIVATE
            -static
            -Wl,--no-insert-timestamp)
    endif()
    forevervalidator_configure_target(forevervalidator)
    if(FOREVERVALIDATOR_RELEASE_IPO_AVAILABLE)
        set_property(TARGET forevervalidator PROPERTY
            INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
    endif()
endif()

if(FOREVERVALIDATOR_BUILD_BENCHMARKS)
    enable_testing()

    add_executable(optimized_cpu_benchmark
        tools/optimized_cpu_benchmark.cpp)
    target_include_directories(optimized_cpu_benchmark PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(optimized_cpu_benchmark PRIVATE
        forevervalidator_native
        forevervalidator_core)
    forevervalidator_configure_target(optimized_cpu_benchmark)
    if(FOREVERVALIDATOR_RELEASE_IPO_AVAILABLE)
        set_property(TARGET optimized_cpu_benchmark PROPERTY
            INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
    endif()

    if(FOREVERVALIDATOR_ENABLE_CUDA)

        add_executable(cuda_backend_benchmark
            tools/cuda_backend_benchmark.cpp)
        target_include_directories(
            cuda_backend_benchmark PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(
            cuda_backend_benchmark PRIVATE
            forevervalidator_native
            forevervalidator_core)
        forevervalidator_configure_target(
            cuda_backend_benchmark)

        add_executable(cuda_search_benchmark
            tools/cuda_search_benchmark.cpp)
        target_include_directories(
            cuda_search_benchmark PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(
            cuda_search_benchmark PRIVATE
            forevervalidator_native
            forevervalidator_core)
        forevervalidator_configure_target(
            cuda_search_benchmark)

        add_executable(cuda_modifier_event_ops_benchmark
            tools/cuda_modifier_event_ops_benchmark.cpp)
        target_include_directories(
            cuda_modifier_event_ops_benchmark PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        forevervalidator_configure_target(
            cuda_modifier_event_ops_benchmark)

        add_executable(cuda_replay_parity
            tools/cuda_replay_parity.cpp)
        target_include_directories(
            cuda_replay_parity PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(
            cuda_replay_parity PRIVATE
            forevervalidator_native
            forevervalidator_core)
        forevervalidator_configure_target(
            cuda_replay_parity)
    endif()

    add_executable(optimized_cpu_ellipsoid_mesh_kernel_benchmark
        tools/optimized_cpu_ellipsoid_mesh_kernel_benchmark.cpp)
    target_include_directories(
        optimized_cpu_ellipsoid_mesh_kernel_benchmark PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        optimized_cpu_ellipsoid_mesh_kernel_benchmark PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        optimized_cpu_ellipsoid_mesh_kernel_benchmark)
    if(FOREVERVALIDATOR_RELEASE_IPO_AVAILABLE)
        set_property(
            TARGET optimized_cpu_ellipsoid_mesh_kernel_benchmark
            PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
    endif()

    add_executable(optimized_cpu_compiled_tuning_curve_benchmark
        tools/optimized_cpu_compiled_tuning_curve_benchmark.cpp)
    target_include_directories(
        optimized_cpu_compiled_tuning_curve_benchmark PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        optimized_cpu_compiled_tuning_curve_benchmark PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        optimized_cpu_compiled_tuning_curve_benchmark)
    if(FOREVERVALIDATOR_RELEASE_IPO_AVAILABLE)
        set_property(
            TARGET optimized_cpu_compiled_tuning_curve_benchmark
            PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
    endif()

    add_executable(optimized_cpu_differential
        tools/optimized_cpu_differential.cpp)
    target_include_directories(optimized_cpu_differential PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(optimized_cpu_differential PRIVATE
        forevervalidator_native
        forevervalidator_core)
    forevervalidator_configure_target(optimized_cpu_differential)

    add_executable(optimized_cpu_sphere_mesh_differential
        tools/optimized_cpu_sphere_mesh_differential.cpp)
    target_include_directories(optimized_cpu_sphere_mesh_differential PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(optimized_cpu_sphere_mesh_differential PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        optimized_cpu_sphere_mesh_differential)

    add_executable(optimized_cpu_ellipsoid_mesh_differential
        tools/optimized_cpu_ellipsoid_mesh_differential.cpp)
    target_include_directories(optimized_cpu_ellipsoid_mesh_differential PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(optimized_cpu_ellipsoid_mesh_differential PRIVATE
        forevervalidator_core)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND NOT APPLE)
        target_compile_definitions(
            optimized_cpu_ellipsoid_mesh_differential PRIVATE
            FOREVERVALIDATOR_HAS_GNU_LD_WRAP=1)
        target_link_options(optimized_cpu_ellipsoid_mesh_differential PRIVATE
            "LINKER:--wrap=_Z26GmCollision_Ellipsoid_MeshRK13LocatedGmSurfS1_R18CGmCollisionBuffer")
    endif()
    forevervalidator_configure_target(
        optimized_cpu_ellipsoid_mesh_differential)

    add_executable(optimized_cpu_static_transform_cache_differential
        tools/optimized_cpu_static_transform_cache_differential.cpp)
    target_include_directories(
        optimized_cpu_static_transform_cache_differential PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        optimized_cpu_static_transform_cache_differential PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        optimized_cpu_static_transform_cache_differential)

    add_executable(optimized_cpu_static_triangle_sidecar_differential
        tools/optimized_cpu_static_triangle_sidecar_differential.cpp)
    target_include_directories(
        optimized_cpu_static_triangle_sidecar_differential PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        optimized_cpu_static_triangle_sidecar_differential PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        optimized_cpu_static_triangle_sidecar_differential)

    add_executable(optimized_cpu_static_scene_lifecycle_differential
        tools/optimized_cpu_static_scene_lifecycle_differential.cpp)
    target_include_directories(
        optimized_cpu_static_scene_lifecycle_differential PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        optimized_cpu_static_scene_lifecycle_differential PRIVATE
        forevervalidator_native
        forevervalidator_core)
    forevervalidator_configure_target(
        optimized_cpu_static_scene_lifecycle_differential)

    add_executable(optimized_cpu_vehicle_forces_differential
        tools/optimized_cpu_vehicle_forces_differential.cpp)
    target_include_directories(
        optimized_cpu_vehicle_forces_differential PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        optimized_cpu_vehicle_forces_differential PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        optimized_cpu_vehicle_forces_differential)

    add_executable(optimized_cpu_vehicle_collision_bounds_plan_differential
        tools/optimized_cpu_vehicle_collision_bounds_plan_differential.cpp)
    target_include_directories(
        optimized_cpu_vehicle_collision_bounds_plan_differential PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        optimized_cpu_vehicle_collision_bounds_plan_differential PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        optimized_cpu_vehicle_collision_bounds_plan_differential)

    add_executable(optimized_cpu_static_bounds_overlap_differential
        tools/optimized_cpu_static_bounds_overlap_differential.cpp)
    target_include_directories(
        optimized_cpu_static_bounds_overlap_differential PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        optimized_cpu_static_bounds_overlap_differential PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        optimized_cpu_static_bounds_overlap_differential)

    add_executable(optimized_cpu_static_bvh_differential
        tools/optimized_cpu_static_bvh_differential.cpp)
    target_include_directories(
        optimized_cpu_static_bvh_differential PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        optimized_cpu_static_bvh_differential PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        optimized_cpu_static_bvh_differential)

    add_executable(optimized_cpu_ellipsoid_mesh_packet_differential
        tools/optimized_cpu_ellipsoid_mesh_packet_differential.cpp)
    target_include_directories(
        optimized_cpu_ellipsoid_mesh_packet_differential PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        optimized_cpu_ellipsoid_mesh_packet_differential PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        optimized_cpu_ellipsoid_mesh_packet_differential)

    add_test(NAME optimized_cpu_sphere_mesh
        COMMAND optimized_cpu_sphere_mesh_differential)
    add_test(NAME optimized_cpu_ellipsoid_mesh
        COMMAND optimized_cpu_ellipsoid_mesh_differential)
    add_test(NAME optimized_cpu_static_transform_cache
        COMMAND optimized_cpu_static_transform_cache_differential)
    add_test(NAME optimized_cpu_static_triangle_sidecar
        COMMAND optimized_cpu_static_triangle_sidecar_differential)
    add_test(NAME optimized_cpu_vehicle_forces
        COMMAND optimized_cpu_vehicle_forces_differential)
    add_test(NAME optimized_cpu_vehicle_collision_bounds_plan
        COMMAND optimized_cpu_vehicle_collision_bounds_plan_differential)
    add_test(NAME optimized_cpu_static_bounds_overlap
        COMMAND optimized_cpu_static_bounds_overlap_differential)
    add_test(NAME optimized_cpu_static_bvh
        COMMAND optimized_cpu_static_bvh_differential)
    add_test(NAME optimized_cpu_ellipsoid_mesh_packet
        COMMAND optimized_cpu_ellipsoid_mesh_packet_differential)
endif()

if(FOREVERVALIDATOR_BUILD_TOOLS)
    # Heavy drawing: crowd runs made on the GPU (a CUDA build), packed.
    add_executable(foreverviewer-crowd-generate tools/crowd_generate.cpp)
    target_include_directories(foreverviewer-crowd-generate PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(foreverviewer-crowd-generate PRIVATE forevervalidator_native forevervalidator_core)
    forevervalidator_configure_target(foreverviewer-crowd-generate)

    add_executable(forevervalidator-installed-pack-inspect
        tools/installed_pack_inspect.cpp)
    target_include_directories(forevervalidator-installed-pack-inspect PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-installed-pack-inspect PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-installed-pack-inspect)

    add_executable(forevervalidator-replay-inspect
        tools/replay_inspect.cpp)
    target_include_directories(forevervalidator-replay-inspect PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-replay-inspect PRIVATE
        forevervalidator_core
        forevervalidator_native)
    forevervalidator_configure_target(forevervalidator-replay-inspect)
endif()

if(FOREVERVALIDATOR_BUILD_TESTS)
    enable_testing()
    set(FOREVERVIEWER_LONG_RUN_TMUF_ROOT "" CACHE PATH
        "Installed TMUF root for optional 40-minute CPU race regression tests")
    if(TARGET foreverviewer-long-run-race-tests AND FOREVERVIEWER_LONG_RUN_TMUF_ROOT)
        foreach(mode IN ITEMS unfinished finish)
            add_test(NAME foreverviewer-long-run-${mode}
                COMMAND foreverviewer-long-run-race-tests
                    "${FOREVERVIEWER_LONG_RUN_TMUF_ROOT}/Packs"
                    "${FOREVERVIEWER_LONG_RUN_TMUF_ROOT}/GameData/Tracks/Campaigns/Nations/White/A04-Acrobatic.Challenge.Gbx"
                    ${mode} 240000 "${CMAKE_CURRENT_BINARY_DIR}/long-run-${mode}.bin" 1)
            set_tests_properties(foreverviewer-long-run-${mode} PROPERTIES
                LABELS "long-run;cpu" TIMEOUT 180)
            add_test(NAME foreverviewer-long-run-retained-${mode}
                COMMAND foreverviewer-long-run-race-tests
                    "${FOREVERVIEWER_LONG_RUN_TMUF_ROOT}/Packs"
                    "${FOREVERVIEWER_LONG_RUN_TMUF_ROOT}/GameData/Tracks/Campaigns/Nations/White/A04-Acrobatic.Challenge.Gbx"
                    ${mode} 240000 "${CMAKE_CURRENT_BINARY_DIR}/long-run-retained-${mode}.bin" 2)
            set_tests_properties(foreverviewer-long-run-retained-${mode} PROPERTIES
                LABELS "long-run;cpu" TIMEOUT 180)
        endforeach()
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME foreverviewer-race-oracle-manifest
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/race_oracle_tests.py")
    add_test(NAME foreverviewer-pc3-reference-config
        COMMAND "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/pc3_native_references_tests.py")
    add_test(NAME foreverviewer-world-cold-cache-restoration
        COMMAND "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_world_pc3_cold_bake.py")
    add_test(NAME foreverviewer-renderdoc-race-extract
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderdoc_race_extract_tests.py")
    add_test(NAME foreverviewer-material-shader-inventory
        COMMAND "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/material_shader_audit_tests.py")
    add_test(NAME foreverviewer-material-reference-identity
        COMMAND "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/material_reference_compare_tests.py")

    add_executable(forevervalidator-race-camera-tests
        tests/race_camera_tests.cpp)
    target_include_directories(forevervalidator-race-camera-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-race-camera-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-race-camera-tests)
    add_test(NAME forevervalidator-race-camera
             COMMAND forevervalidator-race-camera-tests)

    add_executable(forevervalidator-native-race-camera-tests
        tests/native_race_camera_tests.cpp)
    target_include_directories(forevervalidator-native-race-camera-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/tests")
    target_compile_definitions(forevervalidator-native-race-camera-tests PRIVATE
        NATIVE_CAMERA_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/camera/ordinary-race.bin")
    target_link_libraries(forevervalidator-native-race-camera-tests PRIVATE forevervalidator_native)
    forevervalidator_configure_target(forevervalidator-native-race-camera-tests)
    add_test(NAME forevervalidator-native-race-camera
             COMMAND forevervalidator-native-race-camera-tests)

    add_executable(forevervalidator-race-camera-pack-tests
        tests/race_camera_pack_tests.cpp)
    target_include_directories(forevervalidator-race-camera-pack-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-race-camera-pack-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-race-camera-pack-tests)
    add_test(NAME forevervalidator-race-camera-pack
             COMMAND forevervalidator-race-camera-pack-tests)

    add_executable(forevervalidator-dds-image-tests
        tests/dds_image_tests.cpp)
    target_include_directories(forevervalidator-dds-image-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-dds-image-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-dds-image-tests)
    add_test(NAME forevervalidator-dds-image
             COMMAND forevervalidator-dds-image-tests)

    add_executable(forevervalidator-native-bitmap-opacity-tests
        tests/native_bitmap_opacity_tests.cpp)
    target_include_directories(
        forevervalidator-native-bitmap-opacity-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-native-bitmap-opacity-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-native-bitmap-opacity-tests)
    add_test(NAME forevervalidator-native-bitmap-opacity
             COMMAND forevervalidator-native-bitmap-opacity-tests)

    add_executable(forevervalidator-light-map-mood-tests
        tests/light_map_mood_gbx_tests.cpp)
    target_include_directories(forevervalidator-light-map-mood-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-light-map-mood-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-light-map-mood-tests)
    add_test(NAME forevervalidator-light-map-mood
             COMMAND forevervalidator-light-map-mood-tests)

    add_executable(forevervalidator-directional-scene-light-tests
        tests/directional_scene_light_gbx_tests.cpp)
    target_include_directories(
        forevervalidator-directional-scene-light-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        forevervalidator-directional-scene-light-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-directional-scene-light-tests)
    add_test(NAME forevervalidator-directional-scene-light
        COMMAND forevervalidator-directional-scene-light-tests)

    add_executable(forevervalidator-cloud-function-tests
        tests/cloud_function_gbx_tests.cpp)
    target_include_directories(forevervalidator-cloud-function-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-cloud-function-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-cloud-function-tests)
    add_test(NAME forevervalidator-cloud-function
        COMMAND forevervalidator-cloud-function-tests)

    add_executable(forevervalidator-weather-light-tests
        tests/weather_light_gbx_tests.cpp)
    target_include_directories(forevervalidator-weather-light-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-weather-light-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-weather-light-tests)
    add_test(NAME forevervalidator-weather-light COMMAND forevervalidator-weather-light-tests)

    add_executable(forevervalidator-ambient-occlusion-tests
        tests/ambient_occlusion_gbx_tests.cpp)
    target_include_directories(forevervalidator-ambient-occlusion-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-ambient-occlusion-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-ambient-occlusion-tests)
    add_test(NAME forevervalidator-ambient-occlusion
        COMMAND forevervalidator-ambient-occlusion-tests)

    add_executable(forevervalidator-scene-fx-graph-tests
        tests/scene_fx_graph_gbx_tests.cpp)
    target_include_directories(forevervalidator-scene-fx-graph-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-scene-fx-graph-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-scene-fx-graph-tests)
    add_test(NAME forevervalidator-scene-fx-graph
        COMMAND forevervalidator-scene-fx-graph-tests)

    add_executable(forevervalidator-scene-fx-graph-archive-tests
        tests/scene_fx_graph_archive_tests.cpp)
    target_include_directories(
        forevervalidator-scene-fx-graph-archive-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        forevervalidator-scene-fx-graph-archive-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-scene-fx-graph-archive-tests)
    add_test(NAME forevervalidator-scene-fx-graph-archive
        COMMAND forevervalidator-scene-fx-graph-archive-tests)

    add_executable(forevervalidator-game-interface-archive-tests
        tests/game_interface_archive_reader_tests.cpp)
    target_include_directories(forevervalidator-game-interface-archive-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-game-interface-archive-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-game-interface-archive-tests)
    add_test(NAME forevervalidator-game-interface-archive
        COMMAND forevervalidator-game-interface-archive-tests)

    add_executable(forevervalidator-colors-gbx-tests
        tests/colors_gbx_reader_tests.cpp)
    target_include_directories(forevervalidator-colors-gbx-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-colors-gbx-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-colors-gbx-tests)
    add_test(NAME forevervalidator-colors-gbx
        COMMAND forevervalidator-colors-gbx-tests)

    add_executable(forevervalidator-native-scene-fx-runtime-tests
        tests/viewer_native_scene_fx_runtime_tests.cpp)
    target_include_directories(
        forevervalidator-native-scene-fx-runtime-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        forevervalidator-native-scene-fx-runtime-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-native-scene-fx-runtime-tests)
    add_test(NAME forevervalidator-native-scene-fx-runtime
        COMMAND forevervalidator-native-scene-fx-runtime-tests)

    add_executable(forevervalidator-native-scene-fx-capabilities-tests
        tests/viewer_native_scene_fx_capabilities_tests.cpp)
    target_include_directories(
        forevervalidator-native-scene-fx-capabilities-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(
        forevervalidator-native-scene-fx-capabilities-tests)
    add_test(NAME forevervalidator-native-scene-fx-capabilities
        COMMAND forevervalidator-native-scene-fx-capabilities-tests)

    add_executable(forevervalidator-native-scene-fx-graph-tests
        tests/viewer_native_scene_fx_graph_tests.cpp)
    target_include_directories(
        forevervalidator-native-scene-fx-graph-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(
        forevervalidator-native-scene-fx-graph-tests)
    add_test(NAME forevervalidator-native-scene-fx-graph
        COMMAND forevervalidator-native-scene-fx-graph-tests)

    add_executable(forevervalidator-finish-time-tests
        tests/replay_finish_time_estimator_tests.cpp)
    target_include_directories(forevervalidator-finish-time-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-finish-time-tests PRIVATE
        forevervalidator_json
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-finish-time-tests)
    add_test(NAME forevervalidator-finish-time
             COMMAND forevervalidator-finish-time-tests)

    add_executable(forevervalidator-backend-routing-tests
        tests/backend_routing_tests.cpp)
    target_include_directories(forevervalidator-backend-routing-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-backend-routing-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-backend-routing-tests)
    add_test(NAME forevervalidator-backend-routing
             COMMAND forevervalidator-backend-routing-tests)

    add_executable(forevervalidator-cuda-state-layout-tests
        tests/cuda_state_layout_tests.cpp)
    target_include_directories(
        forevervalidator-cuda-state-layout-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        forevervalidator-cuda-state-layout-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-cuda-state-layout-tests)
    add_test(NAME forevervalidator-cuda-state-layout
             COMMAND forevervalidator-cuda-state-layout-tests)

    add_executable(forevervalidator-cuda-candidate-events-tests
        tests/cuda_candidate_events_tests.cpp)
    target_include_directories(
        forevervalidator-cuda-candidate-events-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(
        forevervalidator-cuda-candidate-events-tests)
    add_test(NAME forevervalidator-cuda-candidate-events
             COMMAND forevervalidator-cuda-candidate-events-tests)

    add_executable(forevervalidator-cuda-static-configuration-tests
        tests/cuda_static_configuration_tests.cpp)
    target_include_directories(
        forevervalidator-cuda-static-configuration-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        forevervalidator-cuda-static-configuration-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-cuda-static-configuration-tests)
    add_test(NAME forevervalidator-cuda-static-configuration
             COMMAND forevervalidator-cuda-static-configuration-tests)

    if(FOREVERVALIDATOR_ENABLE_CUDA)
        add_executable(forevervalidator-cuda-arithmetic-tests
            tests/cuda_arithmetic_tests.cpp)
        target_include_directories(
            forevervalidator-cuda-arithmetic-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(
            forevervalidator-cuda-arithmetic-tests PRIVATE
            forevervalidator_core)
        forevervalidator_configure_target(
            forevervalidator-cuda-arithmetic-tests)
        add_test(NAME forevervalidator-cuda-arithmetic
                 COMMAND forevervalidator-cuda-arithmetic-tests)

        add_executable(forevervalidator-cuda-dynamics-tests
            tests/cuda_dynamics_tests.cpp)
        target_include_directories(
            forevervalidator-cuda-dynamics-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(
            forevervalidator-cuda-dynamics-tests PRIVATE
            forevervalidator_core)
        forevervalidator_configure_target(
            forevervalidator-cuda-dynamics-tests)
        add_test(NAME forevervalidator-cuda-dynamics
                 COMMAND forevervalidator-cuda-dynamics-tests)

        add_executable(forevervalidator-cuda-timeline-tests
            tests/cuda_timeline_executor_tests.cpp)
        target_include_directories(
            forevervalidator-cuda-timeline-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(
            forevervalidator-cuda-timeline-tests PRIVATE
            forevervalidator_core CUDA::cudart)
        forevervalidator_configure_target(
            forevervalidator-cuda-timeline-tests)
        add_test(NAME forevervalidator-cuda-timeline
                 COMMAND forevervalidator-cuda-timeline-tests)

        add_executable(forevervalidator-cuda-stunt-tests
            tests/cuda_stunt_tests.cpp)
        target_include_directories(
            forevervalidator-cuda-stunt-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(
            forevervalidator-cuda-stunt-tests PRIVATE
            forevervalidator_core)
        forevervalidator_configure_target(
            forevervalidator-cuda-stunt-tests)
        add_test(NAME forevervalidator-cuda-stunts
                 COMMAND forevervalidator-cuda-stunt-tests)

        add_executable(forevervalidator-cuda-collision-tests
            tests/cuda_collision_tests.cpp)
        target_include_directories(
            forevervalidator-cuda-collision-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(
            forevervalidator-cuda-collision-tests PRIVATE
            forevervalidator_core CUDA::cudart)
        forevervalidator_configure_target(
            forevervalidator-cuda-collision-tests)
        add_test(NAME forevervalidator-cuda-collision
                 COMMAND forevervalidator-cuda-collision-tests)

        add_executable(forevervalidator-cuda-race-tests
            tests/cuda_race_tests.cpp)
        target_include_directories(
            forevervalidator-cuda-race-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(
            forevervalidator-cuda-race-tests PRIVATE
            forevervalidator_core CUDA::cudart)
        forevervalidator_configure_target(
            forevervalidator-cuda-race-tests)
        add_test(NAME forevervalidator-cuda-race
                 COMMAND forevervalidator-cuda-race-tests)

        add_executable(forevervalidator-cuda-finish-time-origin-tests
            tests/cuda_finish_time_origin_tests.cu)
        target_include_directories(
            forevervalidator-cuda-finish-time-origin-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(
            forevervalidator-cuda-finish-time-origin-tests PRIVATE
            CUDA::cudart)
        forevervalidator_configure_target(
            forevervalidator-cuda-finish-time-origin-tests)
        add_test(NAME forevervalidator-cuda-finish-time-origin
                 COMMAND forevervalidator-cuda-finish-time-origin-tests)

        add_executable(forevervalidator-cuda-search-winner-reduction-tests
            tests/cuda_search_winner_reduction_tests.cu)
        target_include_directories(
            forevervalidator-cuda-search-winner-reduction-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        forevervalidator_configure_target(
            forevervalidator-cuda-search-winner-reduction-tests)
        add_test(NAME forevervalidator-cuda-search-winner-reduction
                 COMMAND
                 forevervalidator-cuda-search-winner-reduction-tests)

        add_executable(forevervalidator-cuda-modifier-event-ops-tests
            tests/cuda_modifier_event_ops_tests.cpp)
        target_include_directories(
            forevervalidator-cuda-modifier-event-ops-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        forevervalidator_configure_target(
            forevervalidator-cuda-modifier-event-ops-tests)
        add_test(NAME forevervalidator-cuda-modifier-event-ops
                 COMMAND
                 forevervalidator-cuda-modifier-event-ops-tests)

        add_executable(forevervalidator-cuda-search-branch-state-tests
            tests/cuda_search_branch_state_tests.cu)
        target_include_directories(
            forevervalidator-cuda-search-branch-state-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(
            forevervalidator-cuda-search-branch-state-tests PRIVATE
            CUDA::cudart)
        forevervalidator_configure_target(
            forevervalidator-cuda-search-branch-state-tests)
        add_test(NAME forevervalidator-cuda-search-branch-state
                 COMMAND forevervalidator-cuda-search-branch-state-tests)
    endif()

    add_executable(forevervalidator-render-scene-tests
        tests/render_scene_tests.cpp)
    target_include_directories(forevervalidator-render-scene-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-render-scene-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-render-scene-tests)
    add_test(NAME forevervalidator-render-scene
             COMMAND forevervalidator-render-scene-tests)

    add_executable(forevervalidator-water-scene-archive-tests
        tests/water_scene_archive_tests.cpp)
    target_include_directories(forevervalidator-water-scene-archive-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-water-scene-archive-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-water-scene-archive-tests)
    add_test(NAME forevervalidator-water-scene-archive
        COMMAND forevervalidator-water-scene-archive-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/water_scene_native.tsv")

    add_executable(forevervalidator-water-clip-scope-tests tests/water_clip_scope_tests.cpp)
    target_include_directories(forevervalidator-water-clip-scope-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(forevervalidator-water-clip-scope-tests)
    add_test(NAME forevervalidator-water-clip-scope
        COMMAND forevervalidator-water-clip-scope-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/water_clip_scope_native.tsv")

    add_executable(forevervalidator-capture-lighting-native-tests tests/capture_lighting_native_tests.cpp)
    target_include_directories(forevervalidator-capture-lighting-native-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(forevervalidator-capture-lighting-native-tests)
    add_test(NAME forevervalidator-capture-lighting-native
        COMMAND forevervalidator-capture-lighting-native-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/capture_lighting_native.tsv"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/planar_lighting_native.tsv")

    add_executable(forevervalidator-water-capture-passes-native-tests tests/water_capture_passes_native_tests.cpp)
    target_include_directories(forevervalidator-water-capture-passes-native-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(forevervalidator-water-capture-passes-native-tests)
    add_test(NAME forevervalidator-water-capture-passes-native
        COMMAND forevervalidator-water-capture-passes-native-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/water_capture_dispatch_native.tsv"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/water_capture_state_native.tsv"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/water_capture_rect_native.tsv")

    add_executable(forevervalidator-texture-blur-native-tests tests/texture_blur_native_tests.cpp)
    target_include_directories(forevervalidator-texture-blur-native-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(forevervalidator-texture-blur-native-tests)
    add_test(NAME forevervalidator-texture-blur-native
        COMMAND forevervalidator-texture-blur-native-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/texture_blur_native.tsv"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/texture_blur_uv_native.tsv"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/planar_origin_native.tsv"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/texture_post_quad_native.tsv")

    add_executable(forevervalidator-water-multisample-native-tests tests/water_multisample_native_tests.cpp)
    target_include_directories(forevervalidator-water-multisample-native-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(forevervalidator-water-multisample-native-tests)
    add_test(NAME forevervalidator-water-multisample-native
        COMMAND forevervalidator-water-multisample-native-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/water_multisample_native.tsv")

    foreach(water_test IN ITEMS geometry plane_table)
        add_executable(forevervalidator-water-${water_test}-native-tests
            tests/water_${water_test}_native_tests.cpp)
        target_include_directories(forevervalidator-water-${water_test}-native-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-water-${water_test}-native-tests PRIVATE forevervalidator_core)
        forevervalidator_configure_target(forevervalidator-water-${water_test}-native-tests)
        add_test(NAME forevervalidator-water-${water_test}-native
            COMMAND forevervalidator-water-${water_test}-native-tests
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/water_${water_test}_native.tsv")
    endforeach()

    add_executable(forevervalidator-shader-bitmap-updates-tests tests/shader_bitmap_updates_tests.cpp)
    target_include_directories(forevervalidator-shader-bitmap-updates-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-shader-bitmap-updates-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-shader-bitmap-updates-tests)
    add_test(NAME forevervalidator-shader-bitmap-updates
        COMMAND forevervalidator-shader-bitmap-updates-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_bitmap_updates_native.tsv")

    add_executable(forevervalidator-water-scene-geometry-tests tests/water_scene_geometry_tests.cpp)
    target_include_directories(forevervalidator-water-scene-geometry-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-water-scene-geometry-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-water-scene-geometry-tests)
    add_test(NAME forevervalidator-water-scene-geometry
        COMMAND forevervalidator-water-scene-geometry-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/water_geometry_native.tsv"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/water_scene_table_native.tsv")

    add_executable(forevervalidator-shader-parameter-identity-tests
        tests/shader_parameter_identity_tests.cpp)
    target_include_directories(forevervalidator-shader-parameter-identity-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(forevervalidator-shader-parameter-identity-tests PRIVATE
        FV_SHADER_PARAMETER_WORDS)
    target_link_libraries(forevervalidator-shader-parameter-identity-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-shader-parameter-identity-tests)
    add_test(NAME forevervalidator-shader-parameter-identity
             COMMAND forevervalidator-shader-parameter-identity-tests)

    add_executable(forevervalidator-fid-header-metadata-tests
        tests/fid_header_metadata_tests.cpp)
    target_include_directories(forevervalidator-fid-header-metadata-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(forevervalidator-fid-header-metadata-tests PRIVATE
        FV_NATIVE_HEADER_METADATA)
    target_link_libraries(forevervalidator-fid-header-metadata-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-fid-header-metadata-tests)
    add_test(NAME forevervalidator-fid-header-metadata
             COMMAND forevervalidator-fid-header-metadata-tests)

    add_executable(forevervalidator-manual-fid-dependency-tests
        tests/manual_fid_dependency_tests.cpp)
    target_include_directories(forevervalidator-manual-fid-dependency-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-manual-fid-dependency-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-manual-fid-dependency-tests)
    add_test(NAME forevervalidator-manual-fid-dependency
             COMMAND forevervalidator-manual-fid-dependency-tests)

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND
       CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        add_executable(forevervalidator-material-shader-parameter-scope-tests
            tests/material_shader_parameter_scope_tests.cpp)
        target_include_directories(forevervalidator-material-shader-parameter-scope-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-material-shader-parameter-scope-tests PRIVATE
            forevervalidator_core)
        target_link_options(forevervalidator-material-shader-parameter-scope-tests PRIVATE
            "LINKER:--wrap=_ZNK19CPlugMaterialCustom28AssociatedMaterialParametersEv"
            "LINKER:--wrap=_ZN10CSystemFid8LoadNodeERP6CMwNod"
            "LINKER:--wrap=_ZN17CSystemArchiveNod11LoadFromFidERP6CMwNodP10CSystemFidNS_8EArchiveE")
        forevervalidator_configure_target(forevervalidator-material-shader-parameter-scope-tests)
        add_test(NAME forevervalidator-material-shader-parameter-scope
                 COMMAND forevervalidator-material-shader-parameter-scope-tests)

        add_executable(forevervalidator-plug-tree-resource-clone-tests
            tests/plug_tree_resource_clone_tests.cpp)
        target_include_directories(forevervalidator-plug-tree-resource-clone-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-plug-tree-resource-clone-tests PRIVATE
            forevervalidator_core)
        target_link_options(forevervalidator-plug-tree-resource-clone-tests PRIVATE
            "LINKER:--wrap=_ZN20CSystemFidParameters19RemappedLoadFromFidERP6CMwNodP10CSystemFidS1_")
        forevervalidator_configure_target(forevervalidator-plug-tree-resource-clone-tests)
        add_test(NAME forevervalidator-plug-tree-resource-clone
                 COMMAND forevervalidator-plug-tree-resource-clone-tests)

        add_executable(forevervalidator-resource-load-lifecycle-tests
            tests/resource_load_lifecycle_tests.cpp)
        target_include_directories(forevervalidator-resource-load-lifecycle-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-resource-load-lifecycle-tests PRIVATE
            forevervalidator_core)
        target_link_options(forevervalidator-resource-load-lifecycle-tests PRIVATE
            "LINKER:--wrap=_ZN20CSystemFidParameters20GetCurrentParametersEv"
            "LINKER:--wrap=_ZN20CSystemFidParameters8AddParamERKNS_6SParamE"
            "LINKER:--wrap=_ZN20CSystemFidParameters16MergeForAudienceERKS_RK13AssetAudience"
            "LINKER:--wrap=_ZN20CSystemFidParameters16MergeForClassIdsERKS_RK11CFastBufferIP10CSystemFidE"
            "LINKER:--wrap=_ZN20CSystemFidParameters19SimplifyForAudienceERK13AssetAudience"
            "LINKER:--wrap=_ZN20CSystemFidParametersaSERKS_")
        forevervalidator_configure_target(forevervalidator-resource-load-lifecycle-tests)
        add_test(NAME forevervalidator-resource-load-lifecycle
                 COMMAND forevervalidator-resource-load-lifecycle-tests)
    endif()

    add_executable(forevervalidator-resource-table-tests tests/resource_table_tests.cpp)
    target_include_directories(forevervalidator-resource-table-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-resource-table-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-resource-table-tests)
    add_test(NAME forevervalidator-resource-table COMMAND forevervalidator-resource-table-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/resource_table_native.tsv")

    add_executable(forevervalidator-resource-admission-tests
        tests/resource_admission_tests.cpp)
    target_include_directories(forevervalidator-resource-admission-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-resource-admission-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-resource-admission-tests)
    add_test(NAME forevervalidator-resource-admission
             COMMAND forevervalidator-resource-admission-tests
                 "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/resource_admission_native.tsv")

    add_executable(forevervalidator-gpu-source-import-tests tests/gpu_source_import_tests.cpp)
    target_include_directories(forevervalidator-gpu-source-import-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-gpu-source-import-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-gpu-source-import-tests)
    add_test(NAME forevervalidator-gpu-source-import COMMAND forevervalidator-gpu-source-import-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/gpu_source_import_native.tsv")

    add_executable(forevervalidator-plug-shader-fixed-vertex-tests tests/plug_shader_fixed_vertex_tests.cpp)
    target_include_directories(forevervalidator-plug-shader-fixed-vertex-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-plug-shader-fixed-vertex-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-plug-shader-fixed-vertex-tests)
    add_test(NAME forevervalidator-plug-shader-fixed-vertex COMMAND forevervalidator-plug-shader-fixed-vertex-tests)

    add_executable(forevervalidator-gpu-parameter-tests tests/gpu_parameter_tests.cpp)
    target_include_directories(forevervalidator-gpu-parameter-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-gpu-parameter-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-gpu-parameter-tests)
    add_test(NAME forevervalidator-gpu-parameters COMMAND forevervalidator-gpu-parameter-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/gpu_parameters_native.tsv")
    add_test(NAME forevervalidator-gpu-shadow-power COMMAND forevervalidator-gpu-parameter-tests
        --powers "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/gpu_power_native.tsv")

    add_executable(forevervalidator-gpu-compile-policy-tests tests/gpu_compile_policy_tests.cpp)
    target_include_directories(forevervalidator-gpu-compile-policy-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-gpu-compile-policy-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-gpu-compile-policy-tests)
    add_test(NAME forevervalidator-gpu-compile-capabilities COMMAND forevervalidator-gpu-compile-policy-tests
        --capabilities "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/gpu_compile_capabilities_native.tsv")
    add_test(NAME forevervalidator-gpu-compile-policy COMMAND forevervalidator-gpu-compile-policy-tests
        --policy "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/gpu_compile_policy_native.tsv")

    add_executable(forevervalidator-shader-pass-archive-tests tests/shader_pass_archive_tests.cpp)
    target_include_directories(forevervalidator-shader-pass-archive-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-shader-pass-archive-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-shader-pass-archive-tests)
    add_test(NAME forevervalidator-shader-pass-archive COMMAND forevervalidator-shader-pass-archive-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_pass_archive_native.tsv")
    add_test(NAME forevervalidator-shader-pass-gpu-archive COMMAND forevervalidator-shader-pass-archive-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_pass_gpu_archive_native.tsv")

    add_executable(forevervalidator-gpu-fx-tests tests/gpu_fx_tests.cpp)
    target_include_directories(forevervalidator-gpu-fx-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-gpu-fx-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-gpu-fx-tests)
    add_test(NAME forevervalidator-gpu-fx COMMAND forevervalidator-gpu-fx-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/gpu_fx_native.tsv")

    add_executable(forevervalidator-mw-receiver-tests tests/mw_receiver_tests.cpp)
    target_include_directories(forevervalidator-mw-receiver-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-mw-receiver-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-mw-receiver-tests)
    add_test(NAME forevervalidator-mw-receiver COMMAND forevervalidator-mw-receiver-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mw_receiver_native.tsv")

    add_executable(forevervalidator-plug-file-registry-tests tests/plug_file_registry_tests.cpp)
    target_include_directories(forevervalidator-plug-file-registry-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-plug-file-registry-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-plug-file-registry-tests)
    add_test(NAME forevervalidator-plug-file-registry COMMAND forevervalidator-plug-file-registry-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/plug_file_registry_native.tsv")

    add_executable(forevervalidator-gpu-file-loading-tests tests/gpu_file_loading_tests.cpp)
    target_include_directories(forevervalidator-gpu-file-loading-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-gpu-file-loading-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-gpu-file-loading-tests)
    add_test(NAME forevervalidator-gpu-file-loading COMMAND forevervalidator-gpu-file-loading-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/gpu_file_loading_native.tsv")

    add_executable(forevervalidator-gpu-publication-tests tests/gpu_publication_tests.cpp)
    target_include_directories(forevervalidator-gpu-publication-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-gpu-publication-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-gpu-publication-tests)
    add_test(NAME forevervalidator-gpu-publication COMMAND forevervalidator-gpu-publication-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/gpu_publication_native.tsv")

    add_executable(forevervalidator-bitmap-render-archive-tests tests/bitmap_render_archive_tests.cpp)
    target_include_directories(forevervalidator-bitmap-render-archive-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-bitmap-render-archive-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-bitmap-render-archive-tests)
    add_test(NAME forevervalidator-bitmap-render-archive COMMAND forevervalidator-bitmap-render-archive-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_render_archive_native.tsv"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_render_providers_native.tsv")

    add_executable(forevervalidator-bitmap-planar-clear-tests tests/bitmap_planar_clear_tests.cpp)
    target_include_directories(forevervalidator-bitmap-planar-clear-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-bitmap-planar-clear-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-bitmap-planar-clear-tests)
    add_test(NAME forevervalidator-bitmap-planar-clear COMMAND forevervalidator-bitmap-planar-clear-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_planar_clear_native.tsv")

    add_executable(forevervalidator-bitmap-water-target-tests tests/bitmap_water_target_tests.cpp)
    target_include_directories(forevervalidator-bitmap-water-target-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-bitmap-water-target-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-bitmap-water-target-tests)
    add_test(NAME forevervalidator-bitmap-water-target COMMAND forevervalidator-bitmap-water-target-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_water_target_native.tsv")

    add_executable(forevervalidator-bitmap-water-feedback-tests tests/bitmap_water_feedback_tests.cpp)
    target_include_directories(forevervalidator-bitmap-water-feedback-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-bitmap-water-feedback-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-bitmap-water-feedback-tests)
    add_test(NAME forevervalidator-bitmap-water-feedback COMMAND forevervalidator-bitmap-water-feedback-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_water_feedback_native.tsv"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_render_archive_native.tsv")

    add_executable(forevervalidator-bitmap-external-clone-tests tests/bitmap_external_clone_tests.cpp)
    target_include_directories(forevervalidator-bitmap-external-clone-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-bitmap-external-clone-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-bitmap-external-clone-tests)
    add_test(NAME forevervalidator-bitmap-external-clone COMMAND forevervalidator-bitmap-external-clone-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_external_clone_native.tsv")

    add_executable(forevervalidator-bitmap-instance-tests tests/bitmap_instance_tests.cpp)
    target_include_directories(forevervalidator-bitmap-instance-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-bitmap-instance-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-bitmap-instance-tests)
    add_test(NAME forevervalidator-bitmap-instance COMMAND forevervalidator-bitmap-instance-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_instance_native.tsv")

    add_executable(forevervalidator-bitmap-clone-tests tests/bitmap_clone_tests.cpp)
    target_include_directories(forevervalidator-bitmap-clone-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-bitmap-clone-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-bitmap-clone-tests)
    add_test(NAME forevervalidator-bitmap-clone COMMAND forevervalidator-bitmap-clone-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_clone_native.tsv"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_generated_archive_native.tsv")

    add_executable(forevervalidator-bitmap-node-archive-tests tests/bitmap_node_archive_tests.cpp)
    target_include_directories(forevervalidator-bitmap-node-archive-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-bitmap-node-archive-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-bitmap-node-archive-tests)
    add_test(NAME forevervalidator-bitmap-node-archive COMMAND forevervalidator-bitmap-node-archive-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_node_archive_native.tsv"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_node_load_native.tsv")

    add_executable(forevervalidator-bitmap-mip-tests tests/bitmap_mip_tests.cpp)
    target_include_directories(forevervalidator-bitmap-mip-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-bitmap-mip-tests PRIVATE forevervalidator_core foreverviewer_vk)
    forevervalidator_configure_target(forevervalidator-bitmap-mip-tests)
    add_test(NAME forevervalidator-bitmap-mip COMMAND forevervalidator-bitmap-mip-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_mip_native.tsv")

    add_executable(forevervalidator-image-processing-tests tests/image_processing_tests.cpp)
    target_include_directories(forevervalidator-image-processing-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-image-processing-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-image-processing-tests)
    add_test(NAME forevervalidator-image-processing COMMAND forevervalidator-image-processing-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image_processing_native.tsv")

    add_executable(forevervalidator-bitmap-state-tests tests/bitmap_state_tests.cpp)
    target_include_directories(forevervalidator-bitmap-state-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-bitmap-state-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-bitmap-state-tests)
    add_test(NAME forevervalidator-bitmap-state COMMAND forevervalidator-bitmap-state-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_state_native.tsv")

    add_executable(forevervalidator-generated-image-runtime-tests tests/generated_image_runtime_tests.cpp)
    target_include_directories(forevervalidator-generated-image-runtime-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-generated-image-runtime-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-generated-image-runtime-tests)
    add_test(NAME forevervalidator-generated-image-runtime COMMAND forevervalidator-generated-image-runtime-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/generated_image_runtime_native.tsv"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/generated_image_extended_native.tsv")

    add_executable(forevervalidator-generated-lookup-runtime-tests tests/generated_lookup_runtime_tests.cpp)
    target_include_directories(forevervalidator-generated-lookup-runtime-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-generated-lookup-runtime-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-generated-lookup-runtime-tests)
    add_test(NAME forevervalidator-generated-lookup-runtime COMMAND forevervalidator-generated-lookup-runtime-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/generated_lookup_runtime_native.tsv")
    add_test(NAME forevervalidator-generated-volume-runtime COMMAND forevervalidator-generated-lookup-runtime-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/generated_volume_runtime_native.tsv")

    add_executable(forevervalidator-bitmap-generated-archive-tests tests/bitmap_generated_archive_tests.cpp)
    target_include_directories(forevervalidator-bitmap-generated-archive-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-bitmap-generated-archive-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-bitmap-generated-archive-tests)
    add_test(NAME forevervalidator-bitmap-generated-archive COMMAND forevervalidator-bitmap-generated-archive-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_generated_archive_native.tsv")

    add_executable(forevervalidator-bitmap-image-ownership-tests tests/bitmap_image_ownership_tests.cpp)
    target_include_directories(forevervalidator-bitmap-image-ownership-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-bitmap-image-ownership-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-bitmap-image-ownership-tests)
    add_test(NAME forevervalidator-bitmap-image-ownership COMMAND forevervalidator-bitmap-image-ownership-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_image_ownership_native.tsv")

    add_executable(forevervalidator-shader-apply-parameters-tests tests/shader_apply_parameters_tests.cpp)
    target_include_directories(forevervalidator-shader-apply-parameters-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-shader-apply-parameters-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-shader-apply-parameters-tests)
    add_test(NAME forevervalidator-shader-apply-parameters COMMAND forevervalidator-shader-apply-parameters-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_apply_parameters_native.tsv")

    if(UNIX AND NOT APPLE)
        add_executable(forevervalidator-shader-finalization-tests tests/shader_finalization_tests.cpp)
        target_include_directories(forevervalidator-shader-finalization-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-shader-finalization-tests PRIVATE forevervalidator_core)
        target_link_options(forevervalidator-shader-finalization-tests PRIVATE
            "LINKER:--wrap=_ZN17CSystemArchiveNod11LoadFromFidERP6CMwNodP10CSystemFidNS_8EArchiveE")
        forevervalidator_configure_target(forevervalidator-shader-finalization-tests)
        add_test(NAME forevervalidator-shader-finalization COMMAND forevervalidator-shader-finalization-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_finalization_native.tsv")

        add_executable(forevervalidator-function-shader-binding-tests tests/function_shader_binding_tests.cpp)
        target_include_directories(forevervalidator-function-shader-binding-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-function-shader-binding-tests PRIVATE forevervalidator_core)
        target_link_options(forevervalidator-function-shader-binding-tests PRIVATE
            "LINKER:--wrap=_ZN17CSystemArchiveNod11LoadFromFidERP6CMwNodP10CSystemFidNS_8EArchiveE")
        forevervalidator_configure_target(forevervalidator-function-shader-binding-tests)
        add_test(NAME forevervalidator-function-shader-binding COMMAND forevervalidator-function-shader-binding-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/function_shader_binding_native.tsv")

        add_executable(forevervalidator-function-shader-archive-tests tests/function_shader_archive_tests.cpp)
        target_include_directories(forevervalidator-function-shader-archive-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-function-shader-archive-tests PRIVATE forevervalidator_core)
        forevervalidator_configure_target(forevervalidator-function-shader-archive-tests)
        add_test(NAME forevervalidator-function-shader-archive COMMAND forevervalidator-function-shader-archive-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/function_shader_archive_native.tsv")

        add_executable(forevervalidator-function-shader-tests tests/function_shader_tests.cpp)
        target_include_directories(forevervalidator-function-shader-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-function-shader-tests PRIVATE forevervalidator_core)
        forevervalidator_configure_target(forevervalidator-function-shader-tests)
        add_test(NAME forevervalidator-function-shader COMMAND forevervalidator-function-shader-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/function_shader_native.tsv")

        add_executable(forevervalidator-bitmap-sampler-archive-tests tests/bitmap_sampler_archive_tests.cpp)
        target_include_directories(forevervalidator-bitmap-sampler-archive-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-bitmap-sampler-archive-tests PRIVATE forevervalidator_core)
        forevervalidator_configure_target(forevervalidator-bitmap-sampler-archive-tests)
        add_test(NAME forevervalidator-bitmap-sampler-archive COMMAND forevervalidator-bitmap-sampler-archive-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_sampler_archive_native.tsv"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bitmap_sampler_parameters_native.tsv")

        add_executable(forevervalidator-shader-sampler-graph-tests tests/shader_sampler_graph_tests.cpp)
        target_include_directories(forevervalidator-shader-sampler-graph-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-shader-sampler-graph-tests PRIVATE forevervalidator_core)
        forevervalidator_configure_target(forevervalidator-shader-sampler-graph-tests)
        add_test(NAME forevervalidator-shader-sampler-graph COMMAND forevervalidator-shader-sampler-graph-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_sampler_graph_native.tsv")

        add_executable(forevervalidator-shader-geometry-tests tests/shader_geometry_tests.cpp)
        target_include_directories(forevervalidator-shader-geometry-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-shader-geometry-tests PRIVATE forevervalidator_core)
        forevervalidator_configure_target(forevervalidator-shader-geometry-tests)
        add_test(NAME forevervalidator-shader-geometry COMMAND forevervalidator-shader-geometry-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_geometry_native.tsv")

        add_executable(forevervalidator-shader-parameter-application-tests tests/shader_parameter_application_tests.cpp)
        target_include_directories(forevervalidator-shader-parameter-application-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-shader-parameter-application-tests PRIVATE forevervalidator_core)
        forevervalidator_configure_target(forevervalidator-shader-parameter-application-tests)
        add_test(NAME forevervalidator-shader-parameter-application COMMAND forevervalidator-shader-parameter-application-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_parameter_application_native.tsv")

        add_executable(forevervalidator-shader-pass-loading-tests tests/shader_pass_loading_tests.cpp)
        target_include_directories(forevervalidator-shader-pass-loading-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-shader-pass-loading-tests PRIVATE forevervalidator_core)
        target_link_options(forevervalidator-shader-pass-loading-tests PRIVATE
            "LINKER:--wrap=_ZN17CSystemArchiveNod11LoadFromFidERP6CMwNodP10CSystemFidNS_8EArchiveE")
        forevervalidator_configure_target(forevervalidator-shader-pass-loading-tests)
        add_test(NAME forevervalidator-shader-pass-loading COMMAND forevervalidator-shader-pass-loading-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_pass_loading_native.tsv")

        add_executable(forevervalidator-shader-graph-archive-tests tests/shader_graph_archive_tests.cpp)
        target_include_directories(forevervalidator-shader-graph-archive-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-shader-graph-archive-tests PRIVATE forevervalidator_core)
        forevervalidator_configure_target(forevervalidator-shader-graph-archive-tests)
        add_test(NAME forevervalidator-shader-graph-archive COMMAND forevervalidator-shader-graph-archive-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_graph_archive_native.tsv")

        add_executable(forevervalidator-shader-custom-archive-tests tests/shader_custom_archive_tests.cpp)
        target_include_directories(forevervalidator-shader-custom-archive-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-shader-custom-archive-tests PRIVATE forevervalidator_core)
        forevervalidator_configure_target(forevervalidator-shader-custom-archive-tests)
        add_test(NAME forevervalidator-shader-custom-archive COMMAND forevervalidator-shader-custom-archive-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_custom_archive_native.tsv")

        add_executable(forevervalidator-shader-serialization-tests tests/shader_serialization_tests.cpp)
        target_include_directories(forevervalidator-shader-serialization-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-shader-serialization-tests PRIVATE forevervalidator_core)
        forevervalidator_configure_target(forevervalidator-shader-serialization-tests)
        add_test(NAME forevervalidator-shader-serialization COMMAND forevervalidator-shader-serialization-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_serialization_native.tsv"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_sampler_cache_native.tsv"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_gpu_save_native.tsv")

        add_executable(forevervalidator-world-shader-shadow-context-tests tests/world_shader_shadow_context_tests.cpp)
        target_include_directories(forevervalidator-world-shader-shadow-context-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-world-shader-shadow-context-tests PRIVATE forevervalidator_core)
        forevervalidator_configure_target(forevervalidator-world-shader-shadow-context-tests)
        add_test(NAME forevervalidator-world-shader-shadow-context COMMAND forevervalidator-world-shader-shadow-context-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/world_shader_shadow_context_native.tsv")

        add_executable(forevervalidator-render-shader-selection-tests tests/render_shader_selection_tests.cpp)
        target_include_directories(forevervalidator-render-shader-selection-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-render-shader-selection-tests PRIVATE forevervalidator_core)
        target_link_options(forevervalidator-render-shader-selection-tests PRIVATE
            "LINKER:--wrap=_ZN17CSystemArchiveNod11LoadFromFidERP6CMwNodP10CSystemFidNS_8EArchiveE")
        forevervalidator_configure_target(forevervalidator-render-shader-selection-tests)
        add_test(NAME forevervalidator-render-shader-selection COMMAND forevervalidator-render-shader-selection-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/render_shader_selection_native.tsv")

        add_executable(forevervalidator-shader-bitmap-graph-tests tests/shader_bitmap_graph_tests.cpp)
        target_include_directories(forevervalidator-shader-bitmap-graph-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-shader-bitmap-graph-tests PRIVATE forevervalidator_core)
        forevervalidator_configure_target(forevervalidator-shader-bitmap-graph-tests)
        add_test(NAME forevervalidator-shader-bitmap-graph COMMAND forevervalidator-shader-bitmap-graph-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_bitmap_graph_native.tsv")

        add_executable(forevervalidator-shader-gpu-graph-tests tests/shader_gpu_graph_tests.cpp)
        target_include_directories(forevervalidator-shader-gpu-graph-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-shader-gpu-graph-tests PRIVATE forevervalidator_core)
        forevervalidator_configure_target(forevervalidator-shader-gpu-graph-tests)
        add_test(NAME forevervalidator-shader-gpu-graph COMMAND forevervalidator-shader-gpu-graph-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_gpu_graph_native.tsv"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_source_fid_native.tsv")

        add_executable(forevervalidator-installed-pack-fid-source-tests tests/installed_pack_fid_source_tests.cpp)
        target_include_directories(forevervalidator-installed-pack-fid-source-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-installed-pack-fid-source-tests PRIVATE forevervalidator_core)
        forevervalidator_configure_target(forevervalidator-installed-pack-fid-source-tests)
        add_test(NAME forevervalidator-installed-pack-fid-source COMMAND forevervalidator-installed-pack-fid-source-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/installed_pack_fid_source_native.tsv")

        add_executable(forevervalidator-system-fid-discovery-tests tests/system_fid_discovery_tests.cpp)
        target_include_directories(forevervalidator-system-fid-discovery-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-system-fid-discovery-tests PRIVATE forevervalidator_core)
        forevervalidator_configure_target(forevervalidator-system-fid-discovery-tests)
        add_test(NAME forevervalidator-system-fid-discovery COMMAND forevervalidator-system-fid-discovery-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/system_fid_discovery_native.tsv")

        add_executable(forevervalidator-image-resource-import-tests tests/image_resource_import_tests.cpp)
        target_include_directories(forevervalidator-image-resource-import-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-image-resource-import-tests PRIVATE forevervalidator_core)
        forevervalidator_configure_target(forevervalidator-image-resource-import-tests)
        add_test(NAME forevervalidator-image-resource-import COMMAND forevervalidator-image-resource-import-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image_resource_import_native.tsv")

        add_executable(forevervalidator-shader-node-archive-tests tests/shader_node_archive_tests.cpp)
        target_include_directories(forevervalidator-shader-node-archive-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-shader-node-archive-tests PRIVATE forevervalidator_core)
        forevervalidator_configure_target(forevervalidator-shader-node-archive-tests)
        add_test(NAME forevervalidator-shader-node-archive COMMAND forevervalidator-shader-node-archive-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_node_archive_native.tsv"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_node_parameters_native.tsv")

        add_executable(forevervalidator-material-custom-node-archive-tests tests/material_custom_node_archive_tests.cpp)
        target_include_directories(forevervalidator-material-custom-node-archive-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-material-custom-node-archive-tests PRIVATE forevervalidator_core)
        target_link_options(forevervalidator-material-custom-node-archive-tests PRIVATE
            "LINKER:--wrap=_ZN17CSystemArchiveNod5DoFidERP10CSystemFid")
        forevervalidator_configure_target(forevervalidator-material-custom-node-archive-tests)
        add_test(NAME forevervalidator-material-custom-node-archive COMMAND forevervalidator-material-custom-node-archive-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/material_custom_node_archive_native.tsv")

        add_executable(forevervalidator-material-node-archive-tests tests/material_node_archive_tests.cpp)
        target_include_directories(forevervalidator-material-node-archive-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-material-node-archive-tests PRIVATE forevervalidator_core)
        target_link_options(forevervalidator-material-node-archive-tests PRIVATE
            "LINKER:--wrap=_ZN19CPlugMaterialCustom22ShaderLoadFromFidParamEP10CSystemFidPS_")
        forevervalidator_configure_target(forevervalidator-material-node-archive-tests)
        add_test(NAME forevervalidator-material-node-archive COMMAND forevervalidator-material-node-archive-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/material_node_archive_native.tsv")

        add_executable(forevervalidator-resource-body-tests tests/resource_body_tests.cpp)
        target_include_directories(forevervalidator-resource-body-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-resource-body-tests PRIVATE forevervalidator_core)
        target_link_options(forevervalidator-resource-body-tests PRIVATE
            "LINKER:--wrap=_ZN10TmnfFormat22SystemArchiveNodeCodec6CreateEj"
            "LINKER:--wrap=_ZN10TmnfFormat22SystemArchiveNodeCodec8ReadBodyER17CSystemArchiveNodR6CMwNodj"
            "LINKER:--wrap=_ZN17CSystemArchiveNod12DoLoadHeaderEv"
            "LINKER:--wrap=_ZN17CSystemArchiveNod9DoLoadRefEv"
            "LINKER:--wrap=_ZN17CSystemArchiveNod24ParametrizedFindOrAddFidEP10CSystemFidR6CMwNod"
            "LINKER:--wrap=_ZN17CSystemArchiveNod24ParametrizedFinalizationER6CMwNodRKSt8functionIFvS1_RK11CFastStringRK14CFastStringIntEE"
            "LINKER:--wrap=_ZN14CClassicBuffer23CreateUncompressedBlockEv")
        forevervalidator_configure_target(forevervalidator-resource-body-tests)
        add_test(NAME forevervalidator-resource-body COMMAND forevervalidator-resource-body-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/resource_body_native.tsv")

        add_executable(forevervalidator-resource-external-reference-tests
            tests/resource_external_reference_tests.cpp)
        target_include_directories(forevervalidator-resource-external-reference-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(forevervalidator-resource-external-reference-tests PRIVATE forevervalidator_core)
        target_link_options(forevervalidator-resource-external-reference-tests PRIVATE
            "-Wl,--wrap=_ZN17CSystemArchiveNod11LoadFromFidERP6CMwNodP10CSystemFidNS_8EArchiveE"
            "-Wl,--wrap=_ZNK20CSystemFidParameters5RemapERP10CSystemFidS2_RS_P6CMwNod")
        add_test(NAME forevervalidator-resource-external-reference
            COMMAND forevervalidator-resource-external-reference-tests
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/resource_external_reference_native.tsv")
    endif()

    add_executable(forevervalidator-asset-audience-tests
        tests/asset_audience_tests.cpp)
    target_include_directories(forevervalidator-asset-audience-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-asset-audience-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-asset-audience-tests)
    add_test(NAME forevervalidator-asset-audience
             COMMAND forevervalidator-asset-audience-tests
             "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/function_asset_ancestry_native.tsv")

    add_executable(forevervalidator-system-fid-parameter-order-tests
        tests/system_fid_parameter_order_tests.cpp)
    target_include_directories(forevervalidator-system-fid-parameter-order-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-system-fid-parameter-order-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-system-fid-parameter-order-tests)
    add_test(NAME forevervalidator-system-fid-parameter-order
             COMMAND forevervalidator-system-fid-parameter-order-tests)

    add_executable(forevervalidator-system-pack-identity-tests
        tests/system_pack_identity_tests.cpp)
    target_include_directories(forevervalidator-system-pack-identity-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-system-pack-identity-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-system-pack-identity-tests)
    add_test(NAME forevervalidator-system-pack-identity
             COMMAND forevervalidator-system-pack-identity-tests)

    add_executable(forevervalidator-system-pack-name-url-tests
        tests/system_pack_name_url_tests.cpp)
    target_include_directories(forevervalidator-system-pack-name-url-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-system-pack-name-url-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-system-pack-name-url-tests)
    add_test(NAME forevervalidator-system-pack-name-url
             COMMAND forevervalidator-system-pack-name-url-tests)

    add_executable(forevervalidator-system-pack-source-registration-tests
        tests/system_pack_source_registration_tests.cpp)
    target_include_directories(forevervalidator-system-pack-source-registration-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-system-pack-source-registration-tests PRIVATE
        forevervalidator_native)
    forevervalidator_configure_target(forevervalidator-system-pack-source-registration-tests)
    add_test(NAME forevervalidator-system-pack-source-registration
             COMMAND forevervalidator-system-pack-source-registration-tests)

    add_executable(forevervalidator-system-file-time-tests
        tests/system_file_time_tests.cpp)
    target_include_directories(forevervalidator-system-file-time-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-system-file-time-tests PRIVATE
        forevervalidator_native)
    forevervalidator_configure_target(forevervalidator-system-file-time-tests)
    add_test(NAME forevervalidator-system-file-time
             COMMAND forevervalidator-system-file-time-tests)

    add_executable(forevervalidator-replay-sprite-transport-tests
        tests/replay_sprite_transport_tests.cpp)
    target_include_directories(
        forevervalidator-replay-sprite-transport-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        forevervalidator-replay-sprite-transport-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-replay-sprite-transport-tests)
    add_test(NAME forevervalidator-replay-sprite-transport
             COMMAND forevervalidator-replay-sprite-transport-tests)

    add_executable(forevervalidator-plug-tree-pack-shader-tests
        tests/plug_tree_pack_shader_tests.cpp)
    target_include_directories(forevervalidator-plug-tree-pack-shader-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-plug-tree-pack-shader-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-plug-tree-pack-shader-tests)
    add_test(NAME forevervalidator-plug-tree-pack-shader
             COMMAND forevervalidator-plug-tree-pack-shader-tests)

    add_executable(forevervalidator-plug-visual-shader-requirements-tests
        tests/plug_visual_shader_requirements_tests.cpp)
    target_include_directories(forevervalidator-plug-visual-shader-requirements-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-plug-visual-shader-requirements-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-plug-visual-shader-requirements-tests)
    add_test(NAME forevervalidator-plug-visual-shader-requirements
             COMMAND forevervalidator-plug-visual-shader-requirements-tests)

    add_executable(forevervalidator-replay-asset-repository-tests
        tests/replay_asset_repository_tests.cpp)
    target_include_directories(forevervalidator-replay-asset-repository-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-replay-asset-repository-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-replay-asset-repository-tests)
    add_test(NAME forevervalidator-replay-asset-repository
             COMMAND forevervalidator-replay-asset-repository-tests)

    add_executable(forevervalidator-material-render-shader-uv-function-tests
        tests/material_render_shader_uv_function_tests.cpp)
    target_include_directories(forevervalidator-material-render-shader-uv-function-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-material-render-shader-uv-function-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-material-render-shader-uv-function-tests)
    add_test(NAME forevervalidator-material-render-shader-uv-function
             COMMAND forevervalidator-material-render-shader-uv-function-tests)

    add_executable(forevervalidator-material-sampler-parameter-tests
        tests/material_sampler_parameter_tests.cpp)
    target_include_directories(forevervalidator-material-sampler-parameter-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-material-sampler-parameter-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-material-sampler-parameter-tests)
    add_test(NAME forevervalidator-material-sampler-parameter
             COMMAND forevervalidator-material-sampler-parameter-tests)

    add_executable(forevervalidator-material-shader-archive-state-tests
        tests/material_shader_archive_state_tests.cpp)
    target_include_directories(forevervalidator-material-shader-archive-state-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-material-shader-archive-state-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-material-shader-archive-state-tests)
    add_test(NAME forevervalidator-material-shader-archive-state
             COMMAND forevervalidator-material-shader-archive-state-tests)

    add_executable(forevervalidator-material-shader-reference-graph-tests
        tests/material_shader_reference_graph_tests.cpp)
    target_include_directories(forevervalidator-material-shader-reference-graph-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-material-shader-reference-graph-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-material-shader-reference-graph-tests)
    add_test(NAME forevervalidator-material-shader-reference-graph
             COMMAND forevervalidator-material-shader-reference-graph-tests)

    add_executable(forevervalidator-material-inline-gpu-archive-tests
        tests/material_inline_gpu_archive_tests.cpp)
    target_include_directories(forevervalidator-material-inline-gpu-archive-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-material-inline-gpu-archive-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-material-inline-gpu-archive-tests)
    add_test(NAME forevervalidator-material-inline-gpu-archive
             COMMAND forevervalidator-material-inline-gpu-archive-tests)

    add_executable(forevervalidator-material-inline-bitmap-archive-tests
        tests/material_inline_bitmap_archive_tests.cpp)
    target_include_directories(forevervalidator-material-inline-bitmap-archive-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-material-inline-bitmap-archive-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-material-inline-bitmap-archive-tests)
    add_test(NAME forevervalidator-material-inline-bitmap-archive
             COMMAND forevervalidator-material-inline-bitmap-archive-tests)

    add_executable(forevervalidator-material-shader-loaded-visibility-tests
        tests/material_shader_loaded_visibility_tests.cpp)
    target_include_directories(forevervalidator-material-shader-loaded-visibility-tests PRIVATE
        src)
    target_link_libraries(forevervalidator-material-shader-loaded-visibility-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-material-shader-loaded-visibility-tests)
    add_test(NAME forevervalidator-material-shader-loaded-visibility
             COMMAND forevervalidator-material-shader-loaded-visibility-tests)

    add_executable(forevervalidator-material-gpu-parameter-tests
        tests/material_gpu_parameter_tests.cpp)
    target_include_directories(forevervalidator-material-gpu-parameter-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-material-gpu-parameter-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-material-gpu-parameter-tests)
    add_test(NAME forevervalidator-material-gpu-parameter
             COMMAND forevervalidator-material-gpu-parameter-tests)

    add_executable(foreverviewer-native-shader-uv-tests
        tests/viewer_native_shader_uv_tests.cpp)
    target_include_directories(foreverviewer-native-shader-uv-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(foreverviewer-native-shader-uv-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(foreverviewer-native-shader-uv-tests)
    add_test(NAME foreverviewer-native-shader-uv
             COMMAND foreverviewer-native-shader-uv-tests)

    add_executable(foreverviewer-material-mood-tests tests/material_mood_tests.cpp)
    target_include_directories(foreverviewer-material-mood-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(foreverviewer-material-mood-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(foreverviewer-material-mood-tests)
    add_test(NAME foreverviewer-material-mood COMMAND foreverviewer-material-mood-tests)

    add_executable(foreverviewer-native-directional-shadow-tests
        tests/viewer_native_directional_shadow_tests.cpp)
    target_include_directories(foreverviewer-native-directional-shadow-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-directional-shadow-tests)
    add_test(NAME foreverviewer-native-directional-shadow
        COMMAND foreverviewer-native-directional-shadow-tests)

    add_executable(foreverviewer-native-shadow-caster-cache-tests
        tests/viewer_native_shadow_caster_cache_tests.cpp)
    target_include_directories(foreverviewer-native-shadow-caster-cache-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/include")
    forevervalidator_configure_target(foreverviewer-native-shadow-caster-cache-tests)
    add_test(NAME foreverviewer-native-shadow-caster-cache
        COMMAND foreverviewer-native-shadow-caster-cache-tests)

    if(TARGET foreverviewer_authored_shaders)
        add_executable(foreverviewer-native-world-resources-tests tests/viewer_native_world_resources_tests.cpp
            src/app/assets/asset_provider.cpp)
        target_link_libraries(foreverviewer-native-world-resources-tests PRIVATE
            foreverviewer_authored_shaders forevervalidator_native)
        forevervalidator_configure_target(foreverviewer-native-world-resources-tests)
        add_test(NAME foreverviewer-native-world-resources
            COMMAND foreverviewer-native-world-resources-tests
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/world_loose_data_native.tsv")

        add_executable(foreverviewer-native-authored-bindings-tests tests/viewer_native_authored_bindings_tests.cpp)
        target_link_libraries(foreverviewer-native-authored-bindings-tests PRIVATE foreverviewer_authored_shaders)
        forevervalidator_configure_target(foreverviewer-native-authored-bindings-tests)
        add_test(NAME foreverviewer-native-authored-bindings COMMAND foreverviewer-native-authored-bindings-tests)

        add_executable(foreverviewer-native-world-shader-constants-tests
            tests/viewer_native_world_shader_constants_tests.cpp)
        target_link_libraries(foreverviewer-native-world-shader-constants-tests PRIVATE foreverviewer_authored_shaders)
        forevervalidator_configure_target(foreverviewer-native-world-shader-constants-tests)
        add_test(NAME foreverviewer-native-world-shader-constants
            COMMAND foreverviewer-native-world-shader-constants-tests
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/world_shader_constants_native.tsv")

        add_executable(foreverviewer-native-world-runtime-inputs-tests
            tests/viewer_native_world_runtime_inputs_tests.cpp)
        target_link_libraries(foreverviewer-native-world-runtime-inputs-tests PRIVATE foreverviewer_authored_shaders)
        forevervalidator_configure_target(foreverviewer-native-world-runtime-inputs-tests)
        add_test(NAME foreverviewer-native-world-runtime-inputs
            COMMAND foreverviewer-native-world-runtime-inputs-tests
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/world_runtime_inputs_native.tsv")

        add_executable(foreverviewer-native-world-projection-inputs-tests
            tests/viewer_native_world_projection_inputs_tests.cpp)
        target_link_libraries(foreverviewer-native-world-projection-inputs-tests PRIVATE foreverviewer_authored_shaders)
        forevervalidator_configure_target(foreverviewer-native-world-projection-inputs-tests)
        add_test(NAME foreverviewer-native-world-projection-inputs
            COMMAND foreverviewer-native-world-projection-inputs-tests
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/world_projection_inputs_native.tsv")

        add_executable(foreverviewer-native-world-flare-inputs-tests
            tests/viewer_native_world_flare_inputs_tests.cpp)
        target_link_libraries(foreverviewer-native-world-flare-inputs-tests PRIVATE foreverviewer_authored_shaders)
        forevervalidator_configure_target(foreverviewer-native-world-flare-inputs-tests)
        add_test(NAME foreverviewer-native-world-flare-inputs
            COMMAND foreverviewer-native-world-flare-inputs-tests
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/world_flare_inputs_native.tsv"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/weather_time_filter_native.tsv"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/weather_lifecycle_native.tsv")

        add_executable(foreverviewer-native-world-fixed-state-tests
            tests/viewer_native_world_fixed_state_tests.cpp)
        target_link_libraries(foreverviewer-native-world-fixed-state-tests PRIVATE foreverviewer_authored_shaders)
        forevervalidator_configure_target(foreverviewer-native-world-fixed-state-tests)
        add_test(NAME foreverviewer-native-world-fixed-state
            COMMAND foreverviewer-native-world-fixed-state-tests
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/world_fixed_state_native.tsv")

        add_executable(foreverviewer-native-shader-binding-state-tests
            tests/viewer_native_shader_binding_state_tests.cpp)
        target_link_libraries(foreverviewer-native-shader-binding-state-tests PRIVATE foreverviewer_authored_shaders)
        forevervalidator_configure_target(foreverviewer-native-shader-binding-state-tests)
        add_test(NAME foreverviewer-native-shader-binding-state
            COMMAND foreverviewer-native-shader-binding-state-tests
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_binding_state_native.tsv")

        add_executable(foreverviewer-native-assembly-pixel-tests tests/viewer_native_assembly_pixel_tests.cpp)
        target_link_libraries(foreverviewer-native-assembly-pixel-tests PRIVATE foreverviewer_authored_shaders)
        forevervalidator_configure_target(foreverviewer-native-assembly-pixel-tests)
        add_test(NAME foreverviewer-native-assembly-pixel COMMAND foreverviewer-native-assembly-pixel-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/assembly_pixel_native.tsv")

        add_executable(foreverviewer-authored-shader-compiler-tests
            tests/viewer_authored_shader_compiler_tests.cpp)
        target_link_libraries(foreverviewer-authored-shader-compiler-tests PRIVATE
            foreverviewer_authored_shaders)
        forevervalidator_configure_target(foreverviewer-authored-shader-compiler-tests)
        add_test(NAME foreverviewer-authored-shader-compiler
            COMMAND foreverviewer-authored-shader-compiler-tests)
        set_tests_properties(foreverviewer-authored-shader-compiler PROPERTIES
            ENVIRONMENT "VKD3D_SHADER_CONFIG=force_validation")

        add_executable(foreverviewer-native-shader-include-tests tests/viewer_native_shader_include_tests.cpp)
        target_link_libraries(foreverviewer-native-shader-include-tests PRIVATE foreverviewer_authored_shaders)
        forevervalidator_configure_target(foreverviewer-native-shader-include-tests)
        add_test(NAME foreverviewer-native-shader-include COMMAND foreverviewer-native-shader-include-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_include_native.tsv"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shader_resource_mount_native.tsv")

    endif()

    if(FOREVERVIEWER_BUILD_APP)
    endif()

    add_executable(forevervalidator-installed-user-content-tests
        tests/installed_user_content_tests.cpp
        src/app/assets/asset_provider.cpp
        src/app/assets/game_files.cpp
        src/app/viewer/block_skin_images.cpp
        src/app/viewer/installed_user_content.cpp)
    target_include_directories(
        forevervalidator-installed-user-content-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        forevervalidator-installed-user-content-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-installed-user-content-tests)
    add_test(NAME forevervalidator-installed-user-content
        COMMAND forevervalidator-installed-user-content-tests)

    add_executable(foreverviewer-standalone-lightmap-cache-tests
        tests/standalone_lightmap_cache_tests.cpp
        src/app/viewer/standalone_lightmap_cache.cpp)
    target_include_directories(
        foreverviewer-standalone-lightmap-cache-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(
        foreverviewer-standalone-lightmap-cache-tests)
    add_test(NAME foreverviewer-standalone-lightmap-cache
        COMMAND foreverviewer-standalone-lightmap-cache-tests)

    add_executable(forevervalidator-replay-block-skin-archive-tests
        tests/replay_block_skin_archive_tests.cpp)
    target_include_directories(
        forevervalidator-replay-block-skin-archive-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        forevervalidator-replay-block-skin-archive-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-replay-block-skin-archive-tests)
    add_test(NAME forevervalidator-replay-block-skin-archive
        COMMAND forevervalidator-replay-block-skin-archive-tests)

    add_executable(foreverviewer-replay-media-archive-tests
        tests/replay_media_archive_tests.cpp)
    target_include_directories(foreverviewer-replay-media-archive-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(foreverviewer-replay-media-archive-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(foreverviewer-replay-media-archive-tests)
    add_test(NAME foreverviewer-replay-media-archive
        COMMAND foreverviewer-replay-media-archive-tests)

    add_executable(foreverviewer-replay-media-presentation-tests
        tests/replay_media_presentation_tests.cpp)
    target_include_directories(foreverviewer-replay-media-presentation-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(foreverviewer-replay-media-presentation-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(foreverviewer-replay-media-presentation-tests)
    add_test(NAME foreverviewer-replay-media-presentation
        COMMAND foreverviewer-replay-media-presentation-tests)

    add_executable(foreverviewer-standalone-lightmap-baker-tests
        tests/standalone_lightmap_baker_tests.cpp
        src/app/viewer/standalone_lightmap_baker.cpp
        src/app/viewer/lightmap/bake_casters.cpp
        src/app/viewer/lightmap/bake_raster.cpp
        src/app/viewer/lightmap/bake_sampling.cpp
        src/app/viewer/lightmap/bake_scene.cpp
        src/app/viewer/lightmap/bake_shadows.cpp
        src/app/viewer/lightmap/bake_testing.cpp
        src/app/viewer/lightmap/prelight_mappings.cpp
        src/app/viewer/lightmap/vpacker_scene.cpp)
    target_include_directories(
        foreverviewer-standalone-lightmap-baker-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(
        foreverviewer-standalone-lightmap-baker-tests PRIVATE
        FOREVERVIEWER_STANDALONE_LIGHTMAP_TESTING=1)
    target_link_libraries(
        foreverviewer-standalone-lightmap-baker-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        foreverviewer-standalone-lightmap-baker-tests)
    add_test(NAME foreverviewer-standalone-lightmap-baker
        COMMAND foreverviewer-standalone-lightmap-baker-tests)

    # Pure argument/ordering tests: the encoder module's only dependency
    # is the C++ standard library.
    add_executable(foreverviewer-encoder-args-tests
        tests/encoder_args_tests.cpp
        src/app/viewer/encoder/encoder_args.cpp)
    target_include_directories(foreverviewer-encoder-args-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-encoder-args-tests)
    add_test(NAME foreverviewer-encoder-args
        COMMAND foreverviewer-encoder-args-tests)

    # Probe/fallback/determinism tests against a fake ffmpeg script; the
    # real-ffmpeg integration cases inside opt in through
    # FOREVERVIEWER_ENCODER_INTEGRATION_TESTS=1.
    if(NOT WIN32)
        add_executable(foreverviewer-encoder-backend-tests
            tests/encoder_backend_tests.cpp
            src/app/viewer/encoder/encoder_args.cpp
            src/app/viewer/encoder/ffmpeg_process.cpp
            src/app/viewer/encoder/video_encoder_backend.cpp)
        target_include_directories(foreverviewer-encoder-backend-tests
            PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        forevervalidator_configure_target(
            foreverviewer-encoder-backend-tests)
        add_test(NAME foreverviewer-encoder-backend
            COMMAND foreverviewer-encoder-backend-tests)
    endif()

    add_executable(foreverviewer-paged-history-tests tests/paged_history_tests.cpp)
    target_include_directories(foreverviewer-paged-history-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-paged-history-tests)
    add_test(NAME foreverviewer-paged-history COMMAND foreverviewer-paged-history-tests)

    add_executable(forevervalidator-presentation-state-tests
        tests/presentation_state_tests.cpp
        src/app/viewer/presentation_state.cpp)
    target_include_directories(forevervalidator-presentation-state-tests
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include"
                "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-presentation-state-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-presentation-state-tests)
    add_test(NAME forevervalidator-presentation-state
             COMMAND forevervalidator-presentation-state-tests)

    add_executable(foreverviewer-vehicle-particle-emitter-state-tests
        tests/viewer_vehicle_particle_emitter_state_tests.cpp)
    target_include_directories(
        foreverviewer-vehicle-particle-emitter-state-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(
        foreverviewer-vehicle-particle-emitter-state-tests)
    add_test(NAME foreverviewer-vehicle-particle-emitter-state
        COMMAND foreverviewer-vehicle-particle-emitter-state-tests)

    add_executable(foreverviewer-native-video-clock-tests
        tests/viewer_native_video_clock_tests.cpp)
    target_include_directories(foreverviewer-native-video-clock-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-video-clock-tests)
    add_test(NAME foreverviewer-native-video-clock-tests
        COMMAND foreverviewer-native-video-clock-tests)

    add_executable(foreverviewer-native-bink-color-tests
        tests/viewer_native_bink_color_tests.cpp)
    target_include_directories(foreverviewer-native-bink-color-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-bink-color-tests)
    add_test(NAME foreverviewer-native-bink-color
        COMMAND foreverviewer-native-bink-color-tests)

    if(NOT TARGET JPEG::JPEG)
        find_package(JPEG REQUIRED)
    endif()
    add_executable(foreverviewer-native-projector-tests
        tests/viewer_native_projector_tests.cpp)
    target_include_directories(foreverviewer-native-projector-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(foreverviewer-native-projector-tests PRIVATE JPEG::JPEG foreverviewer_vk)
    forevervalidator_configure_target(foreverviewer-native-projector-tests)
    add_test(NAME foreverviewer-native-projector COMMAND foreverviewer-native-projector-tests)

    add_executable(foreverviewer-vehicle-particle-ring-tests
        tests/viewer_vehicle_particle_ring_tests.cpp)
    target_include_directories(
        foreverviewer-vehicle-particle-ring-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(
        foreverviewer-vehicle-particle-ring-tests)
    add_test(NAME foreverviewer-vehicle-particle-ring
        COMMAND foreverviewer-vehicle-particle-ring-tests)

    add_executable(foreverviewer-vehicle-particle-random-tests
        tests/viewer_vehicle_particle_random_tests.cpp)
    target_include_directories(
        foreverviewer-vehicle-particle-random-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(
        foreverviewer-vehicle-particle-random-tests)
    add_test(NAME foreverviewer-vehicle-particle-random
        COMMAND foreverviewer-vehicle-particle-random-tests)

    add_executable(foreverviewer-vehicle-particle-timeline-tests
        tests/viewer_vehicle_particle_timeline_tests.cpp)
    target_include_directories(
        foreverviewer-vehicle-particle-timeline-tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_test(NAME foreverviewer-vehicle-particle-timeline
        COMMAND foreverviewer-vehicle-particle-timeline-tests)

    add_executable(foreverviewer-vehicle-particle-schedule-tests
        tests/viewer_vehicle_particle_schedule_tests.cpp)
    target_include_directories(
        foreverviewer-vehicle-particle-schedule-tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_test(NAME foreverviewer-vehicle-particle-schedule
        COMMAND foreverviewer-vehicle-particle-schedule-tests)

    add_executable(foreverviewer-vehicle-particle-line-tests
        tests/viewer_vehicle_particle_line_tests.cpp)
    target_include_directories(
        foreverviewer-vehicle-particle-line-tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_test(NAME foreverviewer-vehicle-particle-line
        COMMAND foreverviewer-vehicle-particle-line-tests)

    add_executable(foreverviewer-vehicle-water-curve-tests
        tests/vehicle_water_curve_tests.cpp)
    target_link_libraries(foreverviewer-vehicle-water-curve-tests PRIVATE
        forevervalidator_core)
    target_include_directories(foreverviewer-vehicle-water-curve-tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_test(NAME foreverviewer-vehicle-water-curve
        COMMAND foreverviewer-vehicle-water-curve-tests)

    add_executable(foreverviewer-vehicle-particle-birth-basis-tests
        tests/viewer_vehicle_particle_birth_basis_tests.cpp)
    target_link_libraries(foreverviewer-vehicle-particle-birth-basis-tests PRIVATE forevervalidator_core)
    target_include_directories(foreverviewer-vehicle-particle-birth-basis-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_test(NAME foreverviewer-vehicle-particle-birth-basis
        COMMAND foreverviewer-vehicle-particle-birth-basis-tests)

    add_executable(foreverviewer-vehicle-particle-sprite-tests
        tests/viewer_vehicle_particle_sprite_tests.cpp)
    target_include_directories(
        foreverviewer-vehicle-particle-sprite-tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_test(NAME foreverviewer-vehicle-particle-sprite
        COMMAND foreverviewer-vehicle-particle-sprite-tests)

    add_executable(foreverviewer-vehicle-particle-dispatch-tests
        tests/viewer_vehicle_particle_dispatch_tests.cpp)
    target_include_directories(
        foreverviewer-vehicle-particle-dispatch-tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_test(NAME foreverviewer-vehicle-particle-dispatch
        COMMAND foreverviewer-vehicle-particle-dispatch-tests)

    foreach(mechanism birth chain capture_camera)
        add_executable(foreverviewer-vehicle-particle-${mechanism}-tests
            tests/viewer_vehicle_particle_${mechanism}_tests.cpp)
        target_include_directories(foreverviewer-vehicle-particle-${mechanism}-tests PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/include)
        add_test(NAME foreverviewer-vehicle-particle-${mechanism}
            COMMAND foreverviewer-vehicle-particle-${mechanism}-tests)
    endforeach()

    add_executable(forevervalidator-viewer-hud-timer-tests
        tests/viewer_hud_timer_tests.cpp)
    target_include_directories(forevervalidator-viewer-hud-timer-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-viewer-hud-timer-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(forevervalidator-viewer-hud-timer-tests)
    add_test(NAME forevervalidator-viewer-hud-timer
             COMMAND forevervalidator-viewer-hud-timer-tests)

    add_executable(forevervalidator-viewer-hud-split-tests
        tests/viewer_hud_split_tests.cpp)
    target_include_directories(forevervalidator-viewer-hud-split-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(forevervalidator-viewer-hud-split-tests)
    add_test(NAME forevervalidator-viewer-hud-split
             COMMAND forevervalidator-viewer-hud-split-tests)

    add_executable(forevervalidator-viewer-hud-speed-distance-tests
        tests/viewer_hud_speed_distance_tests.cpp)
    target_include_directories(
        forevervalidator-viewer-hud-speed-distance-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(
        forevervalidator-viewer-hud-speed-distance-tests)
    add_test(NAME forevervalidator-viewer-hud-speed-distance
             COMMAND forevervalidator-viewer-hud-speed-distance-tests)

    add_executable(forevervalidator-viewer-camera-profile-argument-tests
        tests/viewer_camera_profile_argument_tests.cpp)
    target_include_directories(
        forevervalidator-viewer-camera-profile-argument-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        forevervalidator-viewer-camera-profile-argument-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-viewer-camera-profile-argument-tests)
    add_test(NAME forevervalidator-viewer-camera-profile-argument
        COMMAND forevervalidator-viewer-camera-profile-argument-tests)

    add_executable(forevervalidator-viewer-hud-layout-tests
        tests/viewer_hud_layout_tests.cpp)
    target_include_directories(
        forevervalidator-viewer-hud-layout-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(
        forevervalidator-viewer-hud-layout-tests)
    add_test(NAME forevervalidator-viewer-hud-layout
             COMMAND forevervalidator-viewer-hud-layout-tests)

    add_executable(forevervalidator-viewer-starting-vehicle-pose-tests
        tests/viewer_starting_vehicle_pose_tests.cpp)
    target_include_directories(
        forevervalidator-viewer-starting-vehicle-pose-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        forevervalidator-viewer-starting-vehicle-pose-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-viewer-starting-vehicle-pose-tests)
    add_test(NAME forevervalidator-viewer-starting-vehicle-pose
             COMMAND forevervalidator-viewer-starting-vehicle-pose-tests)

    add_executable(forevervalidator-viewer-replay-ghost-wheel-pose-tests
        tests/viewer_replay_ghost_wheel_pose_tests.cpp)
    target_include_directories(
        forevervalidator-viewer-replay-ghost-wheel-pose-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        forevervalidator-viewer-replay-ghost-wheel-pose-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-viewer-replay-ghost-wheel-pose-tests)
    add_test(NAME forevervalidator-viewer-replay-ghost-wheel-pose
             COMMAND forevervalidator-viewer-replay-ghost-wheel-pose-tests)

    add_executable(forevervalidator-viewer-vehicle-light-from-map-tests
        tests/viewer_vehicle_light_from_map_tests.cpp)
    target_include_directories(
        forevervalidator-viewer-vehicle-light-from-map-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(
        forevervalidator-viewer-vehicle-light-from-map-tests)
    add_test(NAME forevervalidator-viewer-vehicle-light-from-map
             COMMAND forevervalidator-viewer-vehicle-light-from-map-tests)

    add_executable(forevervalidator-vehicle-water-surface-query-tests
        tests/vehicle_water_surface_query_tests.cpp)
    target_include_directories(
        forevervalidator-vehicle-water-surface-query-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        forevervalidator-vehicle-water-surface-query-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-vehicle-water-surface-query-tests)
    add_test(NAME forevervalidator-vehicle-water-surface-query
             COMMAND forevervalidator-vehicle-water-surface-query-tests)

    add_executable(forevervalidator-viewer-world-light-binding-tests
        tests/viewer_world_light_binding_tests.cpp
        src/app/assets/asset_provider.cpp
        src/app/assets/game_files.cpp)
    target_include_directories(
        forevervalidator-viewer-world-light-binding-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        forevervalidator-viewer-world-light-binding-tests PRIVATE ZLIB::ZLIB)
    forevervalidator_configure_target(
        forevervalidator-viewer-world-light-binding-tests)
    add_test(NAME forevervalidator-viewer-world-light-binding
             COMMAND forevervalidator-viewer-world-light-binding-tests)

    add_executable(foreverviewer-native-deferred-occlusion-tests
        tests/viewer_native_deferred_occlusion_tests.cpp)
    target_include_directories(foreverviewer-native-deferred-occlusion-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-deferred-occlusion-tests)
    add_test(NAME foreverviewer-native-deferred-occlusion
             COMMAND foreverviewer-native-deferred-occlusion-tests)

    add_executable(foreverviewer-native-deferred-shadow-tests
        tests/viewer_native_deferred_shadow_tests.cpp)
    target_include_directories(foreverviewer-native-deferred-shadow-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-deferred-shadow-tests)
    add_test(NAME foreverviewer-native-deferred-shadow
             COMMAND foreverviewer-native-deferred-shadow-tests)

    add_executable(foreverviewer-native-deferred-prepass-tests
        tests/viewer_native_deferred_prepass_tests.cpp)
    target_include_directories(foreverviewer-native-deferred-prepass-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-deferred-prepass-tests)
    add_test(NAME foreverviewer-native-deferred-prepass
             COMMAND foreverviewer-native-deferred-prepass-tests)

    add_executable(foreverviewer-native-plug-sampler-tests
        tests/viewer_native_plug_sampler_tests.cpp)
    target_include_directories(foreverviewer-native-plug-sampler-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-plug-sampler-tests)
    add_test(NAME foreverviewer-native-plug-sampler
             COMMAND foreverviewer-native-plug-sampler-tests)

    add_executable(foreverviewer-native-deferred-scene-tests
        tests/viewer_native_deferred_scene_tests.cpp)
    target_include_directories(foreverviewer-native-deferred-scene-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-deferred-scene-tests)
    add_test(NAME foreverviewer-native-deferred-scene
             COMMAND foreverviewer-native-deferred-scene-tests)

    add_executable(foreverviewer-native-deferred-lifecycle-tests
        tests/viewer_native_deferred_lifecycle_tests.cpp)
    target_include_directories(foreverviewer-native-deferred-lifecycle-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-deferred-lifecycle-tests)
    add_test(NAME foreverviewer-native-deferred-lifecycle
             COMMAND foreverviewer-native-deferred-lifecycle-tests)

    add_executable(foreverviewer-native-shadow-scene-tests
        tests/viewer_native_shadow_scene_tests.cpp)
    target_include_directories(foreverviewer-native-shadow-scene-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-shadow-scene-tests)
    add_test(NAME foreverviewer-native-shadow-scene
             COMMAND foreverviewer-native-shadow-scene-tests)

    add_executable(foreverviewer-native-shadow-submission-tests
        tests/viewer_native_shadow_submission_tests.cpp)
    target_include_directories(foreverviewer-native-shadow-submission-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-shadow-submission-tests)
    add_test(NAME foreverviewer-native-shadow-submission
             COMMAND foreverviewer-native-shadow-submission-tests)

    add_executable(foreverviewer-native-shadow-transport-tests
        tests/viewer_native_shadow_transport_tests.cpp)
    target_include_directories(foreverviewer-native-shadow-transport-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(foreverviewer-native-shadow-transport-tests PRIVATE forevervalidator_core)
    forevervalidator_configure_target(foreverviewer-native-shadow-transport-tests)
    add_test(NAME foreverviewer-native-shadow-transport
             COMMAND foreverviewer-native-shadow-transport-tests)

    add_executable(foreverviewer-native-shadow-vertex-tests
        tests/viewer_native_shadow_vertex_tests.cpp)
    target_include_directories(foreverviewer-native-shadow-vertex-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-shadow-vertex-tests)
    add_test(NAME foreverviewer-native-shadow-vertex
             COMMAND foreverviewer-native-shadow-vertex-tests)

    add_executable(foreverviewer-native-shadow-texture-tests
        tests/viewer_native_shadow_texture_tests.cpp)
    target_include_directories(foreverviewer-native-shadow-texture-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-shadow-texture-tests)
    add_test(NAME foreverviewer-native-shadow-texture
             COMMAND foreverviewer-native-shadow-texture-tests)

    add_executable(foreverviewer-native-shadow-texture-pool-tests
        tests/viewer_native_shadow_texture_pool_tests.cpp)
    target_include_directories(foreverviewer-native-shadow-texture-pool-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-shadow-texture-pool-tests)
    add_test(NAME foreverviewer-native-shadow-texture-pool
             COMMAND foreverviewer-native-shadow-texture-pool-tests)

    add_executable(foreverviewer-native-shadow-volume-lifetime-tests
        tests/viewer_native_shadow_volume_lifetime_tests.cpp)
    target_include_directories(foreverviewer-native-shadow-volume-lifetime-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-shadow-volume-lifetime-tests)
    add_test(NAME foreverviewer-native-shadow-volume-lifetime
             COMMAND foreverviewer-native-shadow-volume-lifetime-tests)

    add_executable(foreverviewer-native-shadow-group-tests
        tests/viewer_native_shadow_group_tests.cpp)
    target_include_directories(foreverviewer-native-shadow-group-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-shadow-group-tests)
    add_test(NAME foreverviewer-native-shadow-group
             COMMAND foreverviewer-native-shadow-group-tests)

    add_executable(foreverviewer-native-world-shadow-schedule-tests
        tests/viewer_native_world_shadow_schedule_tests.cpp)
    target_include_directories(foreverviewer-native-world-shadow-schedule-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-world-shadow-schedule-tests)
    add_test(NAME foreverviewer-native-world-shadow-schedule
             COMMAND foreverviewer-native-world-shadow-schedule-tests)

    add_executable(foreverviewer-native-shadow-location-tests
        tests/viewer_native_shadow_location_tests.cpp)
    target_include_directories(foreverviewer-native-shadow-location-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-shadow-location-tests)
    add_test(NAME foreverviewer-native-shadow-location
             COMMAND foreverviewer-native-shadow-location-tests)

    add_executable(foreverviewer-native-world-shadow-projection-tests
        tests/viewer_native_world_shadow_projection_tests.cpp)
    target_include_directories(foreverviewer-native-world-shadow-projection-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-world-shadow-projection-tests)
    add_test(NAME foreverviewer-native-world-shadow-projection
             COMMAND foreverviewer-native-world-shadow-projection-tests)

    add_executable(foreverviewer-native-render-target-stack-tests
        tests/viewer_native_render_target_stack_tests.cpp)
    target_include_directories(foreverviewer-native-render-target-stack-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-render-target-stack-tests)
    add_test(NAME foreverviewer-native-render-target-stack
             COMMAND foreverviewer-native-render-target-stack-tests)

    add_executable(foreverviewer-native-world-visibility-tests
        tests/viewer_native_world_visibility_tests.cpp)
    target_include_directories(foreverviewer-native-world-visibility-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-world-visibility-tests)
    add_test(NAME foreverviewer-native-world-visibility
             COMMAND foreverviewer-native-world-visibility-tests)

    add_executable(foreverviewer-native-main-shader-visibility-tests
        tests/viewer_native_main_shader_visibility_tests.cpp)
    target_include_directories(foreverviewer-native-main-shader-visibility-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-main-shader-visibility-tests)
    add_test(NAME foreverviewer-native-main-shader-visibility
             COMMAND foreverviewer-native-main-shader-visibility-tests)

    add_executable(foreverviewer-native-world-clipping-tests
        tests/viewer_native_world_clipping_tests.cpp)
    target_include_directories(foreverviewer-native-world-clipping-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-world-clipping-tests)
    add_test(NAME foreverviewer-native-world-clipping
             COMMAND foreverviewer-native-world-clipping-tests)

    add_executable(foreverviewer-native-camera-projection-tests
        tests/viewer_native_camera_projection_tests.cpp)
    target_include_directories(foreverviewer-native-camera-projection-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-camera-projection-tests)
    add_test(NAME foreverviewer-native-camera-projection
             COMMAND foreverviewer-native-camera-projection-tests)

    add_executable(foreverviewer-native-shader-projection-tests
        tests/viewer_native_shader_projection_tests.cpp)
    target_include_directories(foreverviewer-native-shader-projection-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-shader-projection-tests)
    add_test(NAME foreverviewer-native-shader-projection
             COMMAND foreverviewer-native-shader-projection-tests)

    add_executable(foreverviewer-native-camera-view-tests
        tests/viewer_native_camera_view_tests.cpp)
    target_include_directories(foreverviewer-native-camera-view-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(foreverviewer-native-camera-view-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(foreverviewer-native-camera-view-tests)
    add_test(NAME foreverviewer-native-camera-view
             COMMAND foreverviewer-native-camera-view-tests)

    add_executable(foreverviewer-native-visual-projection-tests
        tests/viewer_native_visual_projection_tests.cpp)
    target_include_directories(foreverviewer-native-visual-projection-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-visual-projection-tests)
    add_test(NAME foreverviewer-native-visual-projection
             COMMAND foreverviewer-native-visual-projection-tests)

    add_executable(foreverviewer-native-water-eye-tests
        tests/viewer_native_water_eye_tests.cpp)
    target_include_directories(foreverviewer-native-water-eye-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-water-eye-tests)
    add_test(NAME foreverviewer-native-water-eye
             COMMAND foreverviewer-native-water-eye-tests)

    add_executable(foreverviewer-native-water-camera-tests
        tests/viewer_native_water_camera_tests.cpp)
    target_include_directories(foreverviewer-native-water-camera-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-water-camera-tests)
    add_test(NAME foreverviewer-native-water-camera
             COMMAND foreverviewer-native-water-camera-tests
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/water_camera_native.tsv")

    add_executable(foreverviewer-native-water-parameters-tests
        tests/viewer_native_water_parameters_tests.cpp)
    target_include_directories(foreverviewer-native-water-parameters-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-water-parameters-tests)
    add_test(NAME foreverviewer-native-water-parameters
             COMMAND foreverviewer-native-water-parameters-tests)

    add_executable(foreverviewer-native-water-coordinates-tests
        tests/viewer_native_water_coordinates_tests.cpp)
    target_include_directories(foreverviewer-native-water-coordinates-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-water-coordinates-tests)
    add_test(NAME foreverviewer-native-water-coordinates
             COMMAND foreverviewer-native-water-coordinates-tests
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/water_coordinates_native.tsv")

    add_executable(foreverviewer-native-screen-texture-tests
        tests/viewer_native_screen_texture_tests.cpp)
    target_include_directories(foreverviewer-native-screen-texture-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-screen-texture-tests)
    add_test(NAME foreverviewer-native-screen-texture
             COMMAND foreverviewer-native-screen-texture-tests
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/screen_texture_native.tsv")

    add_executable(foreverviewer-native-sprite-geometry-tests
        tests/viewer_native_sprite_geometry_tests.cpp)
    target_include_directories(foreverviewer-native-sprite-geometry-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-sprite-geometry-tests)
    add_test(NAME foreverviewer-native-sprite-geometry
             COMMAND foreverviewer-native-sprite-geometry-tests)

    add_executable(foreverviewer-native-sprite-order-tests
        tests/viewer_native_sprite_order_tests.cpp)
    target_include_directories(foreverviewer-native-sprite-order-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-sprite-order-tests)
    add_test(NAME foreverviewer-native-sprite-order
             COMMAND foreverviewer-native-sprite-order-tests)

    add_executable(foreverviewer-native-cloud-light-occ-tests
        tests/viewer_native_cloud_light_occ_tests.cpp)
    target_include_directories(foreverviewer-native-cloud-light-occ-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-cloud-light-occ-tests)
    add_test(NAME foreverviewer-native-cloud-light-occ
             COMMAND foreverviewer-native-cloud-light-occ-tests)

    add_executable(foreverviewer-native-cloud-motion-tests
        tests/viewer_native_cloud_motion_tests.cpp)
    target_include_directories(foreverviewer-native-cloud-motion-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(foreverviewer-native-cloud-motion-tests PRIVATE ForeverValidator::core)
    forevervalidator_configure_target(foreverviewer-native-cloud-motion-tests)
    add_test(NAME foreverviewer-native-cloud-motion
             COMMAND foreverviewer-native-cloud-motion-tests)

    add_executable(foreverviewer-native-cloud-visibility-tests
        tests/viewer_native_cloud_visibility_tests.cpp)
    target_include_directories(foreverviewer-native-cloud-visibility-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(foreverviewer-native-cloud-visibility-tests PRIVATE ForeverValidator::core)
    forevervalidator_configure_target(foreverviewer-native-cloud-visibility-tests)
    add_test(NAME foreverviewer-native-cloud-visibility
             COMMAND foreverviewer-native-cloud-visibility-tests)

    add_executable(foreverviewer-native-world-object-culling-tests
        tests/viewer_native_world_object_culling_tests.cpp)
    target_include_directories(foreverviewer-native-world-object-culling-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-world-object-culling-tests)
    add_test(NAME foreverviewer-native-world-object-culling
             COMMAND foreverviewer-native-world-object-culling-tests)

    add_executable(foreverviewer-native-world-water-tests
        tests/viewer_native_world_water_tests.cpp)
    target_include_directories(foreverviewer-native-world-water-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-world-water-tests)
    add_test(NAME foreverviewer-native-world-water
             COMMAND foreverviewer-native-world-water-tests)

    add_executable(foreverviewer-native-world-mip-refresh-tests
        tests/viewer_native_world_mip_refresh_tests.cpp)
    target_include_directories(foreverviewer-native-world-mip-refresh-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-world-mip-refresh-tests)
    add_test(NAME foreverviewer-native-world-mip-refresh
             COMMAND foreverviewer-native-world-mip-refresh-tests)

    add_executable(foreverviewer-native-world-render-state-tests
        tests/viewer_native_world_render_state_tests.cpp)
    target_include_directories(foreverviewer-native-world-render-state-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-world-render-state-tests)
    add_test(NAME foreverviewer-native-world-render-state
             COMMAND foreverviewer-native-world-render-state-tests)

    add_executable(foreverviewer-native-render-radix-sort-tests
        tests/viewer_native_render_radix_sort_tests.cpp)
    target_include_directories(foreverviewer-native-render-radix-sort-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-render-radix-sort-tests)
    add_test(NAME foreverviewer-native-render-radix-sort
             COMMAND foreverviewer-native-render-radix-sort-tests)

    add_executable(foreverviewer-native-visual-draw-range-tests
        tests/viewer_native_visual_draw_range_tests.cpp)
    target_include_directories(foreverviewer-native-visual-draw-range-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-visual-draw-range-tests)
    add_test(NAME foreverviewer-native-visual-draw-range
             COMMAND foreverviewer-native-visual-draw-range-tests)

    add_executable(foreverviewer-native-packed-deferred-mesh-tests
        tests/viewer_native_packed_deferred_mesh_tests.cpp)
    target_include_directories(foreverviewer-native-packed-deferred-mesh-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/include")
    forevervalidator_configure_target(foreverviewer-native-packed-deferred-mesh-tests)
    add_test(NAME foreverviewer-native-packed-deferred-mesh
             COMMAND foreverviewer-native-packed-deferred-mesh-tests)

    add_executable(forevervalidator-viewer-native-world-prelight-tests
        tests/viewer_native_world_prelight_tests.cpp)
    target_include_directories(
        forevervalidator-viewer-native-world-prelight-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/include")
    forevervalidator_configure_target(
        forevervalidator-viewer-native-world-prelight-tests)
    add_test(NAME forevervalidator-viewer-native-world-prelight
             COMMAND forevervalidator-viewer-native-world-prelight-tests)

    add_executable(forevervalidator-viewer-lightmap-cache-identity-tests
        tests/viewer_lightmap_cache_identity_tests.cpp)
    target_include_directories(
        forevervalidator-viewer-lightmap-cache-identity-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(
        forevervalidator-viewer-lightmap-cache-identity-tests)
    add_test(NAME forevervalidator-viewer-lightmap-cache-identity
             COMMAND forevervalidator-viewer-lightmap-cache-identity-tests)

    add_executable(foreverviewer-native-normalization-cube-tests
        tests/viewer_native_normalization_cube_tests.cpp)
    target_include_directories(foreverviewer-native-normalization-cube-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(foreverviewer-native-normalization-cube-tests)
    add_test(NAME foreverviewer-native-normalization-cube
        COMMAND foreverviewer-native-normalization-cube-tests)

    if(FOREVERVIEWER_BUILD_APP)

        add_executable(foreverviewer-native-colors-arithmetic-tests
            tests/viewer_native_colors_arithmetic_tests.cpp)
        target_include_directories(
            foreverviewer-native-colors-arithmetic-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        forevervalidator_configure_target(
            foreverviewer-native-colors-arithmetic-tests)
        add_test(NAME foreverviewer-native-colors-arithmetic
            COMMAND foreverviewer-native-colors-arithmetic-tests)

        add_executable(foreverviewer-native-colors-tile-tests
            tests/viewer_native_colors_tile_tests.cpp)
        target_include_directories(foreverviewer-native-colors-tile-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        forevervalidator_configure_target(foreverviewer-native-colors-tile-tests)
        add_test(NAME foreverviewer-native-colors-tile
            COMMAND foreverviewer-native-colors-tile-tests)

        add_executable(foreverviewer-native-gpu-time-tests
            tests/viewer_native_gpu_time_tests.cpp)
        target_include_directories(foreverviewer-native-gpu-time-tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        forevervalidator_configure_target(foreverviewer-native-gpu-time-tests)
        add_test(NAME foreverviewer-native-gpu-time
            COMMAND foreverviewer-native-gpu-time-tests)

    endif()

    add_executable(forevervalidator-viewer-world-fog-tests
        tests/viewer_world_fog_tests.cpp)
    target_include_directories(forevervalidator-viewer-world-fog-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(forevervalidator-viewer-world-fog-tests)
    add_test(NAME forevervalidator-viewer-world-fog
             COMMAND forevervalidator-viewer-world-fog-tests)

    add_executable(forevervalidator-viewer-vehicle-flare-composition-tests
        tests/viewer_vehicle_flare_composition_tests.cpp)
    target_include_directories(
        forevervalidator-viewer-vehicle-flare-composition-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(
        forevervalidator-viewer-vehicle-flare-composition-tests)
    add_test(NAME forevervalidator-viewer-vehicle-flare-composition
             COMMAND forevervalidator-viewer-vehicle-flare-composition-tests)

    add_executable(forevervalidator-viewer-vehicle-flare-occlusion-tests
        tests/viewer_vehicle_flare_occlusion_tests.cpp)
    target_include_directories(
        forevervalidator-viewer-vehicle-flare-occlusion-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(
        forevervalidator-viewer-vehicle-flare-occlusion-tests)
    add_test(NAME forevervalidator-viewer-vehicle-flare-occlusion
             COMMAND forevervalidator-viewer-vehicle-flare-occlusion-tests)

    add_executable(forevervalidator-viewer-native-flare-draw-tests
        tests/viewer_native_flare_draw_tests.cpp)
    target_include_directories(forevervalidator-viewer-native-flare-draw-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(forevervalidator-viewer-native-flare-draw-tests)
    add_test(NAME forevervalidator-viewer-native-flare-draw
        COMMAND forevervalidator-viewer-native-flare-draw-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/directional_flare_draw_native.tsv"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/point_flare_draw_native.tsv")

    add_executable(forevervalidator-viewer-native-vehicle-shadow-tests
        tests/viewer_native_vehicle_shadow_tests.cpp)
    target_include_directories(
        forevervalidator-viewer-native-vehicle-shadow-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(
        forevervalidator-viewer-native-vehicle-shadow-tests)
    add_test(NAME forevervalidator-viewer-native-vehicle-shadow
             COMMAND forevervalidator-viewer-native-vehicle-shadow-tests)

    add_executable(forevervalidator-viewer-stadium-grass-mapping-tests
        tests/viewer_stadium_grass_mapping_tests.cpp)
    target_include_directories(
        forevervalidator-viewer-stadium-grass-mapping-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    forevervalidator_configure_target(
        forevervalidator-viewer-stadium-grass-mapping-tests)
    add_test(NAME forevervalidator-viewer-stadium-grass-mapping
             COMMAND forevervalidator-viewer-stadium-grass-mapping-tests)

    add_executable(forevervalidator-replay-control-plan-tests
        tests/replay_control_plan_tests.cpp)
    target_include_directories(
        forevervalidator-replay-control-plan-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        forevervalidator-replay-control-plan-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-replay-control-plan-tests)
    add_test(NAME forevervalidator-replay-control-plan
        COMMAND forevervalidator-replay-control-plan-tests)

    add_executable(forevervalidator-replay-input-clock-tests
        tests/replay_input_clock_tests.cpp)
    target_include_directories(
        forevervalidator-replay-input-clock-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        forevervalidator-replay-input-clock-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-replay-input-clock-tests)
    add_test(NAME forevervalidator-replay-input-clock
        COMMAND forevervalidator-replay-input-clock-tests)

    add_executable(forevervalidator-checkpoint-freewheel-tests
        tests/checkpoint_freewheel_tests.cpp)
    target_include_directories(
        forevervalidator-checkpoint-freewheel-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        forevervalidator-checkpoint-freewheel-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-checkpoint-freewheel-tests)
    add_test(NAME forevervalidator-checkpoint-freewheel
        COMMAND forevervalidator-checkpoint-freewheel-tests)

    add_executable(forevervalidator-replay-decoration-size-tests
        tests/replay_decoration_size_tests.cpp)
    target_include_directories(
        forevervalidator-replay-decoration-size-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(
        forevervalidator-replay-decoration-size-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-replay-decoration-size-tests)
    add_test(NAME forevervalidator-replay-decoration-size
        COMMAND forevervalidator-replay-decoration-size-tests)

    add_executable(forevervalidator-replay-scene-unresolved-blocks-tests
        tests/replay_scene_unresolved_blocks_tests.cpp)
    target_include_directories(forevervalidator-replay-scene-unresolved-blocks-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(forevervalidator-replay-scene-unresolved-blocks-tests PRIVATE
        forevervalidator_core)
    forevervalidator_configure_target(
        forevervalidator-replay-scene-unresolved-blocks-tests)
    add_test(NAME forevervalidator-replay-scene-unresolved-blocks
        COMMAND forevervalidator-replay-scene-unresolved-blocks-tests)
endif()
