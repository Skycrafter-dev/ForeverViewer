# Example programs using ForeverViewer as a library, through its public
# headers (include/foreverviewer) only.
#
# Built with the project when FOREVERVIEWER_BUILD_EXAMPLES is on, or on their
# own against an installed ForeverViewer (FOREVERVIEWER_SHARED + install):
#   cmake -S examples/library -B build-examples -DCMAKE_PREFIX_PATH=<prefix>
#   cmake --build build-examples
cmake_minimum_required(VERSION 3.21)
project(foreverviewer_examples LANGUAGES C CXX)

if(NOT TARGET ForeverViewer::render)
    find_package(ForeverViewer 0.3 REQUIRED COMPONENTS render OPTIONAL_COMPONENTS race)
endif()
if(NOT TARGET glfw)
    find_package(glfw3 3.3 QUIET)
endif()

# C: load a map, save one frame.
add_executable(foreverviewer-example-map-frame map_frame.c)
set_target_properties(foreverviewer-example-map-frame PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON
    # The static libraries of a source build are C++.
    LINKER_LANGUAGE CXX)
target_link_libraries(foreverviewer-example-map-frame PRIVATE ForeverViewer::render)

# C++: a map in a GLFW window the module presents to (not in a source build
# without the renderer's window).
if(TARGET glfw AND NOT (DEFINED FOREVERVIEWER_WITH_WINDOW AND NOT FOREVERVIEWER_WITH_WINDOW))
    add_executable(foreverviewer-example-glfw-window glfw_window.cpp)
    target_compile_features(foreverviewer-example-glfw-window PRIVATE cxx_std_17)
    target_link_libraries(foreverviewer-example-glfw-window PRIVATE ForeverViewer::render glfw)
endif()

# C++: replay playback on the race layer.
if(TARGET ForeverViewer::race)
    add_executable(foreverviewer-example-replay replay_playback.cpp)
    target_compile_features(foreverviewer-example-replay PRIVATE cxx_std_17)
    target_link_libraries(foreverviewer-example-replay PRIVATE ForeverViewer::race)
endif()
