# ForeverTAS render module: a shared library with a C interface
# (render_module_api.h) that ForeverTAS release builds ship next to the
# executable. Everything else stays inside it.
add_library(forevertas-render-module SHARED render_module.cpp video_writer.cpp)
set_target_properties(forevertas-render-module PROPERTIES
    PREFIX ""
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
target_include_directories(forevertas-render-module PRIVATE
    "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(forevertas-render-module PRIVATE foreverviewer_race)
# Video export: SVT-AV1 encodes AV1 (static, BSD; the module writes its MP4),
# OpenH264 encodes H.264 (static, BSD), minimp4 muxes it (public domain).
find_path(FTRM_SVTAV1_INCLUDE_DIR EbSvtAv1Enc.h PATH_SUFFIXES svt-av1 REQUIRED)
find_library(FTRM_SVTAV1_LIBRARY NAMES libSvtAv1Enc.a SvtAv1Enc REQUIRED)
find_path(FTRM_OPENH264_INCLUDE_DIR wels/codec_api.h REQUIRED)
find_path(FTRM_MINIMP4_INCLUDE_DIR minimp4.h REQUIRED)
find_library(FTRM_OPENH264_LIBRARY NAMES libopenh264.a openh264 REQUIRED)
find_package(Threads REQUIRED)
target_include_directories(forevertas-render-module PRIVATE
    "${FTRM_SVTAV1_INCLUDE_DIR}" "${FTRM_OPENH264_INCLUDE_DIR}" "${FTRM_MINIMP4_INCLUDE_DIR}")
target_link_libraries(forevertas-render-module PRIVATE
    "${FTRM_SVTAV1_LIBRARY}" "${FTRM_OPENH264_LIBRARY}" Threads::Threads)
if(NOT WIN32)
    target_link_libraries(forevertas-render-module PRIVATE m)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # The host links its own copy of the simulation code: keep this
    # library's symbols to itself, and bind its calls to its own code.
    target_link_options(forevertas-render-module PRIVATE
        -Wl,--exclude-libs,ALL -Wl,-Bsymbolic -Wl,--no-undefined
        -Wl,--as-needed)
elseif(MINGW)
    # No MinGW runtime DLLs next to an MSVC-built host.
    target_link_options(forevertas-render-module PRIVATE
        -static -static-libgcc -static-libstdc++)
endif()
forevervalidator_configure_target(forevertas-render-module)

# The video writer alone, on synthetic frames (no GPU): checks the encoders
# on a platform. Never shipped.
add_executable(forevertas-video-writer-check video_writer_check.cpp video_writer.cpp)
target_include_directories(forevertas-video-writer-check PRIVATE
    "${FTRM_SVTAV1_INCLUDE_DIR}" "${FTRM_OPENH264_INCLUDE_DIR}" "${FTRM_MINIMP4_INCLUDE_DIR}")
target_link_libraries(forevertas-video-writer-check PRIVATE
    "${FTRM_SVTAV1_LIBRARY}" "${FTRM_OPENH264_LIBRARY}" Threads::Threads)
if(NOT WIN32)
    target_link_libraries(forevertas-video-writer-check PRIVATE m)
endif()
if(MINGW)
    target_link_options(forevertas-video-writer-check PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# Loads the module through its C interface: draws frames into a headless
# OpenGL host (Linux, EGL), or exports a video.
add_executable(forevertas-render-module-probe render_module_probe.cpp)
target_link_libraries(forevertas-render-module-probe PRIVATE ${CMAKE_DL_LIBS})
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_library(FTRM_EGL_LIBRARY EGL REQUIRED)
    target_link_libraries(forevertas-render-module-probe PRIVATE "${FTRM_EGL_LIBRARY}")
endif()
if(MINGW)
    target_link_options(forevertas-render-module-probe PRIVATE
        -static -static-libgcc -static-libstdc++)
endif()
forevervalidator_configure_target(forevertas-render-module-probe)
