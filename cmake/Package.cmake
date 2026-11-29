# Shared libraries, install, CMake package and pkg-config files.
#
# In-tree and add_subdirectory() users link the static targets
# (ForeverViewer::render, ForeverViewer::race). FOREVERVIEWER_SHARED builds
# self-contained shared libraries instead: libforeverviewer_render (no
# simulation) and libforeverviewer_race (the renderer plus race playback, a
# superset: link one or the other). Each links everything else statically
# and exports only the C ABI (fvr_*) and the C++ embed API. Only the shared
# libraries are installed.

if(FOREVERVIEWER_SHARED AND CMAKE_VERSION VERSION_LESS 3.24)
    message(FATAL_ERROR "FOREVERVIEWER_SHARED needs CMake 3.24 or newer")
endif()

# The C ABI states its version in render.h; it must be the project's.
set(fv_render_header "${CMAKE_CURRENT_SOURCE_DIR}/include/foreverviewer/render.h")
if(EXISTS "${fv_render_header}")
    file(STRINGS "${fv_render_header}" fv_version_lines
        REGEX "^#define FVR_VERSION_(MAJOR|MINOR|PATCH) [0-9]+")
    set(fv_header_version "")
    foreach(part MAJOR MINOR PATCH)
        set(fv_value "")
        foreach(line IN LISTS fv_version_lines)
            if(line MATCHES "^#define FVR_VERSION_${part} ([0-9]+)")
                set(fv_value "${CMAKE_MATCH_1}")
            endif()
        endforeach()
        list(APPEND fv_header_version "${fv_value}")
    endforeach()
    list(JOIN fv_header_version "." fv_header_version)
    if(NOT fv_header_version STREQUAL PROJECT_VERSION)
        message(FATAL_ERROR "include/foreverviewer/render.h says version "
            "${fv_header_version}, the project ${PROJECT_VERSION}")
    endif()
endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# Builds a shared library holding the given static archives whole.
function(foreverviewer_add_shared_library target output archive)
    add_library(${target} SHARED "${CMAKE_CURRENT_SOURCE_DIR}/cmake/package/shared.cpp")
    set_target_properties(${target} PROPERTIES
        OUTPUT_NAME ${output}
        VERSION ${PROJECT_VERSION}
        SOVERSION ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        BUILD_RPATH "$ORIGIN"
        INSTALL_RPATH "$ORIGIN")
    if(MSVC)
        # Its import library (<output>.lib) would collide with the static
        # archive of the same name.
        set_target_properties(${target} PROPERTIES
            ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/import")
    endif()
    target_compile_definitions(${target}
        PRIVATE FOREVERVIEWER_RENDER_BUILD_SHARED
        INTERFACE FOREVERVIEWER_RENDER_SHARED)
    target_include_directories(${target} INTERFACE
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
    target_compile_features(${target} INTERFACE cxx_std_17)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT WIN32 AND NOT APPLE)
        target_link_libraries(${target} PRIVATE
            "$<LINK_LIBRARY:WHOLE_ARCHIVE,${archive}>")
        target_link_options(${target} PRIVATE
            "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/cmake/package/exports.map"
            "LINKER:--gc-sections" "LINKER:--no-undefined")
        set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/package/exports.map")
    else()
        target_link_libraries(${target} PRIVATE
            "$<LINK_LIBRARY:WHOLE_ARCHIVE,${archive}>")
    endif()
endfunction()

if(FOREVERVIEWER_SHARED)
    # FVR_API: dllexport for the C ABI on Windows (ELF exports go by the
    # version script).
    foreach(fv_archive foreverviewer_render foreverviewer_race)
        if(TARGET ${fv_archive})
            target_compile_definitions(${fv_archive} PRIVATE
                FOREVERVIEWER_RENDER_BUILD_SHARED)
        endif()
    endforeach()
    foreverviewer_add_shared_library(foreverviewer_render_shared
        foreverviewer_render foreverviewer_render)
    add_library(ForeverViewer::render_shared ALIAS foreverviewer_render_shared)
    set_target_properties(foreverviewer_render_shared PROPERTIES EXPORT_NAME render)
    set(FOREVERVIEWER_INSTALL_TARGETS foreverviewer_render_shared)
    if(FOREVERVIEWER_BUILD_RACE)
        foreverviewer_add_shared_library(foreverviewer_race_shared
            foreverviewer_race foreverviewer_race)
        target_link_libraries(foreverviewer_race_shared PRIVATE
            "$<LINK_LIBRARY:WHOLE_ARCHIVE,foreverviewer_render>")
        add_library(ForeverViewer::race_shared ALIAS foreverviewer_race_shared)
        set_target_properties(foreverviewer_race_shared PROPERTIES EXPORT_NAME race)
        list(APPEND FOREVERVIEWER_INSTALL_TARGETS foreverviewer_race_shared)
    endif()
    # The race library holds the renderer too (race code reaches the
    # renderer's internals), so a program links exactly one of the two:
    # both would load two copies of the renderer's state. CMake refuses a
    # target linking both (their FOREVERVIEWER_LIBRARY values differ); the
    # package config sets the same on the imported targets.
    foreach(fv_shared foreverviewer_render_shared foreverviewer_race_shared)
        if(TARGET ${fv_shared})
            get_target_property(fv_flavor ${fv_shared} EXPORT_NAME)
            set_target_properties(${fv_shared} PROPERTIES
                INTERFACE_FOREVERVIEWER_LIBRARY ${fv_flavor}
                COMPATIBLE_INTERFACE_STRING FOREVERVIEWER_LIBRARY)
        endif()
    endforeach()
endif()

if(FOREVERVIEWER_SHARED AND FOREVERVIEWER_INSTALL)
    install(TARGETS ${FOREVERVIEWER_INSTALL_TARGETS}
        EXPORT ForeverViewerTargets
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/foreverviewer"
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
        FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp")
    # The shader compiler the renderer loads, beside the libraries.
    if(TARGET foreverviewer_vkd3d)
        get_target_property(fv_vkd3d_library foreverviewer_vkd3d IMPORTED_LOCATION)
        if(WIN32)
            install(FILES "${fv_vkd3d_library}" DESTINATION ${CMAKE_INSTALL_BINDIR})
        else()
            get_filename_component(fv_vkd3d_dir "${fv_vkd3d_library}" DIRECTORY)
            install(DIRECTORY "${fv_vkd3d_dir}/" DESTINATION ${CMAKE_INSTALL_LIBDIR}
                FILES_MATCHING PATTERN "libvkd3d-shader.so*")
        endif()
    endif()
    set(fv_cmake_dir "${CMAKE_INSTALL_LIBDIR}/cmake/ForeverViewer")
    install(EXPORT ForeverViewerTargets
        NAMESPACE ForeverViewer::
        DESTINATION "${fv_cmake_dir}")
    configure_package_config_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/package/ForeverViewerConfig.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/ForeverViewerConfig.cmake"
        INSTALL_DESTINATION "${fv_cmake_dir}")
    # 0.x: minor versions break compatibility.
    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/ForeverViewerConfigVersion.cmake"
        COMPATIBILITY SameMinorVersion)
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/ForeverViewerConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/ForeverViewerConfigVersion.cmake"
        DESTINATION "${fv_cmake_dir}")

    # Relocatable: the prefix is found from the .pc file's own place
    # (lib/pkgconfig or lib64/pkgconfig under it).
    if(IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}" OR
       IS_ABSOLUTE "${CMAKE_INSTALL_INCLUDEDIR}")
        message(FATAL_ERROR "pkg-config files need relative install directories")
    endif()
    file(RELATIVE_PATH FOREVERVIEWER_PC_UP
        "/prefix/${CMAKE_INSTALL_LIBDIR}/pkgconfig" "/prefix")
    set(FOREVERVIEWER_PC_LIBDIR "\${prefix}/${CMAKE_INSTALL_LIBDIR}")
    set(FOREVERVIEWER_PC_INCLUDEDIR "\${prefix}/${CMAKE_INSTALL_INCLUDEDIR}")
    set(FOREVERVIEWER_PC_NAME foreverviewer-render)
    set(FOREVERVIEWER_PC_DESCRIPTION "TMUF renderer (Vulkan), no simulation")
    set(FOREVERVIEWER_PC_LIB foreverviewer_render)
    set(FOREVERVIEWER_PC_CONFLICTS foreverviewer-race)
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/package/foreverviewer.pc.in"
        "${CMAKE_CURRENT_BINARY_DIR}/foreverviewer-render.pc" @ONLY)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/foreverviewer-render.pc"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/pkgconfig")
    if(TARGET foreverviewer_race_shared)
        set(FOREVERVIEWER_PC_NAME foreverviewer-race)
        set(FOREVERVIEWER_PC_DESCRIPTION "TMUF renderer (Vulkan) with race playback")
        set(FOREVERVIEWER_PC_LIB foreverviewer_race)
        set(FOREVERVIEWER_PC_CONFLICTS foreverviewer-render)
        configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/package/foreverviewer.pc.in"
            "${CMAKE_CURRENT_BINARY_DIR}/foreverviewer-race.pc" @ONLY)
        install(FILES "${CMAKE_CURRENT_BINARY_DIR}/foreverviewer-race.pc"
            DESTINATION "${CMAKE_INSTALL_LIBDIR}/pkgconfig")
    endif()
endif()
