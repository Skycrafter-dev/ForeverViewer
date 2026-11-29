# The installed package, used the way another project uses it (the
# package-labelled module tests; see package_tests.cmake):
#   cmake -DFV_STEP=install|cmake|pkgconfig -DFV_BUILD_DIR=... -DFV_WORK_DIR=... \
#         [-D...] -P package_check.cmake
# install    cmake --install of the build tree into FV_WORK_DIR/prefix
#            (emptied first)
# cmake      tests/package_consumer configured and built against the prefix
#            with find_package(ForeverViewer COMPONENTS render), then run
#            without game files
# pkgconfig  package_check.c compiled with cc and the foreverviewer-render
#            (and foreverviewer-race) .pc files of the prefix, then run
# A step that cannot run here prints "FVR-PACKAGE-SKIP: why" and exits 77.

cmake_minimum_required(VERSION 3.21)

foreach(fv_var FV_STEP FV_BUILD_DIR FV_WORK_DIR)
    if(NOT DEFINED ${fv_var} OR "${${fv_var}}" STREQUAL "")
        message(FATAL_ERROR "package_check.cmake: ${fv_var} is required")
    endif()
endforeach()
set(fv_prefix "${FV_WORK_DIR}/prefix")

function(fv_skip why)
    message("FVR-PACKAGE-SKIP: ${why}")
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.29)
        cmake_language(EXIT 77)
    endif()
    # Older CMake: the test's SKIP_REGULAR_EXPRESSION matches the line above.
    set(fv_skipped TRUE PARENT_SCOPE)
endfunction()

function(fv_fail)
    string(JOIN "" fv_text ${ARGN})
    message(FATAL_ERROR "FAILED: ${fv_text}")
endfunction()

# Runs a command; fails the test (with its output) unless it exits 0.
function(fv_run what)
    cmake_parse_arguments(PARSE_ARGV 1 fv "" "OUTPUT;WORKING_DIRECTORY" "COMMAND")
    if(NOT fv_WORKING_DIRECTORY)
        set(fv_WORKING_DIRECTORY "${FV_WORK_DIR}")
    endif()
    string(TIMESTAMP fv_start "%s")
    execute_process(COMMAND ${fv_COMMAND}
        WORKING_DIRECTORY "${fv_WORKING_DIRECTORY}"
        RESULT_VARIABLE fv_result
        OUTPUT_VARIABLE fv_out
        ERROR_VARIABLE fv_out)
    string(TIMESTAMP fv_end "%s")
    math(EXPR fv_seconds "${fv_end} - ${fv_start}")
    string(STRIP "${fv_out}" fv_out)
    list(JOIN fv_COMMAND " " fv_line)
    if(NOT fv_result STREQUAL "0")
        fv_fail("${what} (exit ${fv_result}):\n  ${fv_line}\n${fv_out}")
    endif()
    message("-- ${what} (${fv_seconds} s)")
    if(fv_OUTPUT)
        set(${fv_OUTPUT} "${fv_out}" PARENT_SCOPE)
    endif()
endfunction()

# Checks with readelf/ldd (ELF hosts) that `binary` needs the library
# `needed` (a soname stem such as libforeverviewer_render.so) and loads it,
# and every other library it needs, from the prefix or the system.
function(fv_check_links binary needed)
    find_program(fv_readelf NAMES readelf)
    if(NOT fv_readelf)
        message("-- no readelf: the binary's libraries are not checked")
        return()
    endif()
    fv_run("readelf -d ${binary}" COMMAND "${fv_readelf}" -d "${binary}" OUTPUT fv_dynamic)
    string(REGEX MATCHALL "Shared library: \\[[^]]*\\]" fv_needed "${fv_dynamic}")
    string(REGEX REPLACE "Shared library: \\[([^]]*)\\]" "\\1" fv_needed "${fv_needed}")
    message("-- NEEDED: ${fv_needed}")
    string(REPLACE "." "\\." fv_needed_regex "${needed}")
    if(NOT fv_needed MATCHES "(^|;)${fv_needed_regex}(\\.[0-9.]+)?(;|$)")
        fv_fail("${binary} does not need ${needed} (NEEDED: ${fv_needed})")
    endif()
    find_program(fv_ldd NAMES ldd)
    if(NOT fv_ldd)
        message("-- no ldd: library resolution not checked")
        return()
    endif()
    fv_run("ldd ${binary}" COMMAND "${fv_ldd}" "${binary}" OUTPUT fv_resolved)
    if(fv_resolved MATCHES "not found")
        fv_fail("${binary} has unresolved libraries:\n${fv_resolved}")
    endif()
    file(REAL_PATH "${fv_prefix}" fv_real_prefix)
    string(REGEX MATCH "${fv_needed_regex}[^ \t]* => ([^ \t\n]+)" fv_line "${fv_resolved}")
    if(NOT fv_line)
        fv_fail("ldd does not list ${needed} for ${binary}:\n${fv_resolved}")
    endif()
    file(REAL_PATH "${CMAKE_MATCH_1}" fv_loaded)
    string(FIND "${fv_loaded}" "${fv_real_prefix}/" fv_at)
    if(NOT fv_at EQUAL 0)
        fv_fail("${binary} loads ${needed} from ${fv_loaded}, not from the prefix ${fv_real_prefix}")
    endif()
    message("-- ${needed} loads from ${fv_loaded}")
    # The library's own dependencies (the shader compiler beside it).
    fv_run("ldd ${fv_loaded}" COMMAND "${fv_ldd}" "${fv_loaded}" OUTPUT fv_library_deps)
    if(fv_library_deps MATCHES "not found")
        fv_fail("${fv_loaded} has unresolved libraries:\n${fv_library_deps}")
    endif()
    if(fv_library_deps MATCHES "libvkd3d-shader[^ \t]* => ([^ \t\n]+)")
        file(REAL_PATH "${CMAKE_MATCH_1}" fv_vkd3d)
        string(FIND "${fv_vkd3d}" "${fv_real_prefix}/" fv_at)
        if(NOT fv_at EQUAL 0)
            fv_fail("${fv_loaded} loads the shader compiler from ${fv_vkd3d}, not from the prefix")
        endif()
        message("-- libvkd3d-shader loads from ${fv_vkd3d}")
    endif()
endfunction()

# The prefix's library directory (lib, lib64, lib/<multiarch>).
function(fv_find_libdir out)
    if(DEFINED FV_LIBDIR AND IS_DIRECTORY "${fv_prefix}/${FV_LIBDIR}/pkgconfig")
        set(${out} "${fv_prefix}/${FV_LIBDIR}" PARENT_SCOPE)
        return()
    endif()
    file(GLOB fv_pc LIST_DIRECTORIES true "${fv_prefix}/lib*/pkgconfig" "${fv_prefix}/lib/*/pkgconfig")
    if(NOT fv_pc)
        fv_fail("no lib*/pkgconfig in ${fv_prefix}: did fvr-package-install run?")
    endif()
    list(GET fv_pc 0 fv_pc)
    get_filename_component(fv_dir "${fv_pc}" DIRECTORY)
    set(${out} "${fv_dir}" PARENT_SCOPE)
endfunction()

# What every step needs.
if(NOT FV_SHARED)
    fv_skip("FOREVERVIEWER_SHARED is OFF: no shared library to install")
    if(fv_skipped)
        return()
    endif()
endif()
if(NOT FV_INSTALL)
    fv_skip("FOREVERVIEWER_INSTALL is OFF: nothing is installed")
    if(fv_skipped)
        return()
    endif()
endif()
if(NOT FV_STEP STREQUAL "install" AND NOT EXISTS "${fv_prefix}/include/foreverviewer/render.h")
    fv_fail("${fv_prefix} holds no installed package: run with fvr-package-install "
        "(ctest -L package)")
endif()

if(FV_STEP STREQUAL "install")
    string(REPLACE "|" ";" fv_libraries "${FV_LIBRARIES}")
    foreach(fv_library IN LISTS fv_libraries)
        if(NOT EXISTS "${fv_library}")
            fv_fail("${fv_library} is not built: build the project (or the "
                "foreverviewer_render_shared/foreverviewer_race_shared targets) before ctest")
        endif()
    endforeach()
    file(REMOVE_RECURSE "${FV_WORK_DIR}")
    file(MAKE_DIRECTORY "${FV_WORK_DIR}")
    set(fv_config_args)
    if(FV_CONFIG)
        set(fv_config_args --config "${FV_CONFIG}")
    endif()
    fv_run("cmake --install into ${fv_prefix}"
        COMMAND "${CMAKE_COMMAND}" --install "${FV_BUILD_DIR}" --prefix "${fv_prefix}" ${fv_config_args})
    file(GLOB_RECURSE fv_files LIST_DIRECTORIES false RELATIVE "${fv_prefix}" "${fv_prefix}/*")
    list(SORT fv_files)
    list(JOIN fv_files "\n   " fv_listing)
    message("-- installed:\n   ${fv_listing}")
    foreach(fv_expected
            include/foreverviewer/render.h
            include/foreverviewer/embed.h
            "cmake/ForeverViewer/ForeverViewerConfig.cmake"
            "cmake/ForeverViewer/ForeverViewerConfigVersion.cmake"
            "cmake/ForeverViewer/ForeverViewerTargets.cmake"
            "pkgconfig/foreverviewer-render.pc")
        if(NOT fv_files MATCHES "(^|;)([^;]*/)?${fv_expected}(;|$)")
            fv_fail("the install has no ${fv_expected}")
        endif()
    endforeach()
    if(NOT fv_files MATCHES "(^|;)[^;]*/libforeverviewer_render\\.so")
        fv_fail("the install has no libforeverviewer_render.so")
    endif()
    # Only the shared libraries: no archive of the renderer's internals.
    if(fv_files MATCHES "\\.a(;|$)")
        fv_fail("the install holds a static archive:\n   ${fv_listing}")
    endif()

elseif(FV_STEP STREQUAL "cmake")
    set(fv_consumer_build "${FV_WORK_DIR}/consumer")
    file(REMOVE_RECURSE "${fv_consumer_build}")
    set(fv_generator)
    if(FV_GENERATOR)
        set(fv_generator -G "${FV_GENERATOR}")
    endif()
    set(fv_compiler)
    if(FV_CXX_COMPILER)
        set(fv_compiler "-DCMAKE_CXX_COMPILER=${FV_CXX_COMPILER}")
    endif()
    # Only the prefix: no package registry, no ForeverViewer elsewhere.
    fv_run("configure tests/package_consumer against the prefix"
        COMMAND "${CMAKE_COMMAND}" -S "${FV_SOURCE_DIR}/tests/package_consumer" -B "${fv_consumer_build}"
            ${fv_generator} ${fv_compiler}
            "-DCMAKE_PREFIX_PATH=${fv_prefix}"
            -DCMAKE_BUILD_TYPE=Release
            -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF
            -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF
        OUTPUT fv_configure)
    file(STRINGS "${fv_consumer_build}/CMakeCache.txt" fv_found REGEX "^ForeverViewer_DIR:")
    string(REGEX REPLACE "^[^=]*=" "" fv_found "${fv_found}")
    file(REAL_PATH "${fv_found}" fv_found)
    file(REAL_PATH "${fv_prefix}" fv_real_prefix)
    string(FIND "${fv_found}" "${fv_real_prefix}/" fv_at)
    if(NOT fv_at EQUAL 0)
        fv_fail("find_package found ForeverViewer in ${fv_found}, not in ${fv_real_prefix}")
    endif()
    message("-- ForeverViewer_DIR: ${fv_found}")
    fv_run("build the consumer"
        COMMAND "${CMAKE_COMMAND}" --build "${fv_consumer_build}" --config Release
        OUTPUT fv_build)
    file(GLOB_RECURSE fv_program LIST_DIRECTORIES false
        "${fv_consumer_build}/foreverviewer-package-consumer"
        "${fv_consumer_build}/foreverviewer-package-consumer.exe")
    if(NOT fv_program)
        fv_fail("the consumer build made no foreverviewer-package-consumer")
    endif()
    list(GET fv_program 0 fv_program)
    fv_check_links("${fv_program}" libforeverviewer_render.so)
    fv_run("run the consumer without game files" COMMAND "${fv_program}" OUTPUT fv_output)
    message("${fv_output}")
    if(NOT fv_output MATCHES "package ok")
        fv_fail("the consumer did not report \"package ok\"")
    endif()
    if(FV_VERSION AND NOT fv_output MATCHES "foreverviewer ${FV_VERSION} ")
        fv_fail("the library is not version ${FV_VERSION}")
    endif()

elseif(FV_STEP STREQUAL "pkgconfig")
    find_program(fv_pkg_config NAMES pkg-config pkgconf)
    if(NOT fv_pkg_config)
        fv_skip("no pkg-config")
        if(fv_skipped)
            return()
        endif()
    endif()
    find_program(fv_cc NAMES cc gcc clang)
    if(NOT fv_cc)
        fv_skip("no C compiler (cc)")
        if(fv_skipped)
            return()
        endif()
    endif()
    fv_find_libdir(fv_libdir)
    set(fv_pc_path "${fv_libdir}/pkgconfig")
    # The prefix's .pc files only.
    set(fv_pkg "${CMAKE_COMMAND}" -E env "PKG_CONFIG_PATH=${fv_pc_path}" "PKG_CONFIG_LIBDIR=${fv_pc_path}"
        "${fv_pkg_config}")
    set(fv_variants render)
    if(EXISTS "${fv_pc_path}/foreverviewer-race.pc")
        list(APPEND fv_variants race)
    elseif(FV_EXPECT_RACE)
        fv_fail("the race library is built but ${fv_pc_path} has no foreverviewer-race.pc")
    endif()
    file(REAL_PATH "${fv_prefix}" fv_real_prefix)
    foreach(fv_variant IN LISTS fv_variants)
        set(fv_module foreverviewer-${fv_variant})
        fv_run("pkg-config --modversion ${fv_module}" COMMAND ${fv_pkg} --modversion ${fv_module}
            OUTPUT fv_modversion)
        message("-- ${fv_module} version ${fv_modversion}")
        if(FV_VERSION AND NOT fv_modversion STREQUAL FV_VERSION)
            fv_fail("${fv_module}.pc says version ${fv_modversion}, the project ${FV_VERSION}")
        endif()
        # Relocatable: the .pc file finds the prefix from its own place.
        fv_run("pkg-config --variable=prefix ${fv_module}" COMMAND ${fv_pkg} --variable=prefix ${fv_module}
            OUTPUT fv_pc_prefix)
        file(REAL_PATH "${fv_pc_prefix}" fv_pc_prefix)
        if(NOT fv_pc_prefix STREQUAL fv_real_prefix)
            fv_fail("${fv_module}.pc puts the prefix at ${fv_pc_prefix}, not ${fv_real_prefix}")
        endif()
        fv_run("pkg-config --cflags --libs ${fv_module}" COMMAND ${fv_pkg} --cflags --libs ${fv_module}
            OUTPUT fv_flags)
        message("-- flags: ${fv_flags}")
        separate_arguments(fv_flags UNIX_COMMAND "${fv_flags}")
        set(fv_program "${FV_WORK_DIR}/pkgconfig-${fv_variant}")
        set(fv_defines)
        if(fv_variant STREQUAL "race")
            set(fv_defines -DFV_PACKAGE_RACE)
        endif()
        # As a C99 program: no C++ runtime on the command line, the library
        # brings its own. The rpath stands in for the host's install layout.
        fv_run("cc ${fv_module}"
            COMMAND "${fv_cc}" -std=c99 -Wall -Wextra -pedantic -Werror ${fv_defines}
                "${CMAKE_CURRENT_LIST_DIR}/package_check.c" ${fv_flags}
                "-Wl,-rpath,${fv_libdir}" -o "${fv_program}"
            OUTPUT fv_compile)
        if(fv_compile)
            message("${fv_compile}")
        endif()
        fv_check_links("${fv_program}" libforeverviewer_${fv_variant}.so)
        fv_run("run the ${fv_module} program" COMMAND "${fv_program}" OUTPUT fv_output)
        message("${fv_output}")
        if(NOT fv_output MATCHES "package ok")
            fv_fail("the ${fv_module} program did not report \"package ok\"")
        endif()
        if(FV_VERSION AND NOT fv_output MATCHES "fvr_version ${FV_VERSION}\n")
            fv_fail("the library is not version ${FV_VERSION}")
        endif()
    endforeach()

else()
    message(FATAL_ERROR "package_check.cmake: unknown FV_STEP ${FV_STEP}")
endif()
