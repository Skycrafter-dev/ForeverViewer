# The installed package, as another project consumes it (label "package";
# FOREVERVIEWER_SHARED builds only, the others skip). No game files needed.
#   fvr-package-install    cmake --install of this build into a scratch
#                          prefix (build/package-test/prefix, emptied first)
#   fvr-package-cmake      tests/package_consumer built against it with
#                          find_package(ForeverViewer COMPONENTS render), run
#   fvr-package-pkgconfig  a C99 program built with cc and
#                          pkg-config foreverviewer-render (and -race), run
# Both check that the program loads libforeverviewer_*.so from the prefix.
# ctest runs the install first (fixture) whenever either of the others runs:
#   ctest --test-dir build -L package

set(fv_package_args
    "-DFV_BUILD_DIR=${PROJECT_BINARY_DIR}"
    "-DFV_WORK_DIR=${PROJECT_BINARY_DIR}/package-test"
    "-DFV_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
    "-DFV_VERSION=${PROJECT_VERSION}"
    "-DFV_SHARED=${FOREVERVIEWER_SHARED}"
    "-DFV_INSTALL=${FOREVERVIEWER_INSTALL}"
    "-DFV_LIBDIR=${CMAKE_INSTALL_LIBDIR}"
    "-DFV_GENERATOR=${CMAKE_GENERATOR}"
    "-DFV_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
    "-DFV_CONFIG=$<CONFIG>")
if(FOREVERVIEWER_SHARED)
    set(fv_package_libraries "$<TARGET_FILE:foreverviewer_render_shared>")
    if(TARGET foreverviewer_race_shared)
        string(APPEND fv_package_libraries "|$<TARGET_FILE:foreverviewer_race_shared>")
        list(APPEND fv_package_args "-DFV_EXPECT_RACE=ON")
    endif()
    list(APPEND fv_package_args "-DFV_LIBRARIES=${fv_package_libraries}")
endif()

foreach(fv_step install cmake pkgconfig)
    add_test(NAME fvr-package-${fv_step}
        COMMAND "${CMAKE_COMMAND}" -DFV_STEP=${fv_step} ${fv_package_args}
            -P "${CMAKE_CURRENT_LIST_DIR}/package_check.cmake")
    set_tests_properties(fvr-package-${fv_step} PROPERTIES
        LABELS package TIMEOUT 60 SKIP_RETURN_CODE 77
        SKIP_REGULAR_EXPRESSION "FVR-PACKAGE-SKIP: ")
endforeach()
set_tests_properties(fvr-package-install PROPERTIES FIXTURES_SETUP fvr_package)
set_tests_properties(fvr-package-cmake fvr-package-pkgconfig PROPERTIES
    FIXTURES_REQUIRED fvr_package)
