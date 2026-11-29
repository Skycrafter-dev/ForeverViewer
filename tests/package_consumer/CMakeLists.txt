# A program built against an installed ForeverViewer, the way another
# project would use it:
#   cmake -S tests/package_consumer -B build-consumer \
#         -DCMAKE_PREFIX_PATH=<ForeverViewer install prefix>
# or, with -DFOREVERVIEWER_SOURCE_DIR=<checkout>, from the source tree
# through add_subdirectory(). Run without arguments it needs no game files
# (version and clean-failure check; the module tests' fvr-package-cmake).
cmake_minimum_required(VERSION 3.21)
project(foreverviewer_package_consumer CXX)

set(FOREVERVIEWER_SOURCE_DIR "" CACHE PATH
    "Build ForeverViewer from this checkout instead of finding it")
if(FOREVERVIEWER_SOURCE_DIR)
    add_subdirectory("${FOREVERVIEWER_SOURCE_DIR}" foreverviewer EXCLUDE_FROM_ALL)
else()
    find_package(ForeverViewer 0.1 REQUIRED COMPONENTS render)
endif()

add_executable(foreverviewer-package-consumer main.cpp)
target_link_libraries(foreverviewer-package-consumer PRIVATE ForeverViewer::render)
