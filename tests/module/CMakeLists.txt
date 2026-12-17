# The render module's test suite (FOREVERVIEWER_BUILD_TESTS): the C API's
# targets, the race layer, corpus maps, lavapipe image references, device
# loss and the installed package. Every test runs in well under 60 s.
#
# Tests that need game files skip (exit 77) until these are set:
#   FOREVERVIEWER_TEST_PACKS      an installed TMUF: Packs (or its folder)
#   FOREVERVIEWER_TEST_GAME_DATA  its GameData (optional: next to Packs)
#   FOREVERVIEWER_TEST_CORPUS     the map corpus (maps/<stem>.Challenge.Gbx,
#                                 downloads/, bakecache/)
# Labels: api, race, maps, images, device-loss, package; gpu (the default
# Vulkan device), lavapipe (forced to lavapipe), validation (runs with the
# validation layer and fails on its errors).
#
#   ctest --test-dir build -L api
#   ctest --test-dir build -L images
#   build/foreverviewer-module-tests image tmuf-2787 --update ...  (references)

set(FOREVERVIEWER_TEST_PACKS "" CACHE PATH "Installed TMUF (Packs) for the module tests")
set(FOREVERVIEWER_TEST_GAME_DATA "" CACHE PATH "Its GameData folder (optional)")
set(FOREVERVIEWER_TEST_CORPUS "" CACHE PATH "Map corpus for the module tests (maps/, downloads/, bakecache/)")
set(FOREVERVIEWER_TEST_CACHE "" CACHE PATH
    "Light-map cache for the tests (default: the corpus's bakecache, else one in the build tree)")
set(FOREVERVIEWER_TEST_LAVAPIPE "/usr/share/vulkan/icd.d/lvp_icd.json" CACHE FILEPATH
    "Lavapipe's ICD file (the image references are lavapipe frames)")
set(FOREVERVIEWER_TEST_GPU_LAUNCHER "" CACHE STRING
    "Command list run before each GPU test, e.g. a GPU lock wrapper;timeout;60 on a shared machine")
set(FOREVERVIEWER_TEST_CPU_LAUNCHER "" CACHE STRING
    "Command list run before each lavapipe test, e.g. a CPU slot wrapper;timeout;60")
# The validation layer: tests labelled validation run with it where it is
# installed, and without it (labelled novalidation) elsewhere.
find_file(FOREVERVIEWER_TEST_VALIDATION_LAYER VkLayer_khronos_validation.json
    PATHS /usr/share/vulkan/explicit_layer.d /usr/local/share/vulkan/explicit_layer.d
          /etc/vulkan/explicit_layer.d "$ENV{VULKAN_SDK}/share/vulkan/explicit_layer.d"
    NO_DEFAULT_PATH)
if(FOREVERVIEWER_TEST_VALIDATION_LAYER)
    set(fv_validation_default ON)
else()
    set(fv_validation_default OFF)
endif()
option(FOREVERVIEWER_TEST_VALIDATION "Run the API and map tests with the Vulkan validation layer"
    ${fv_validation_default})

# Corpus maps loaded by the map tests and the scenes compared with stored
# references (showroom: the Stadium block scene). One map per environment
# except Stadium: every Stadium map bakes a light map (a minute or more cold,
# and its cache key changes with the bake), so Stadium is the showroom's.
# -D either to choose others.
if(NOT DEFINED FOREVERVIEWER_TEST_MAPS)
    set(FOREVERVIEWER_TEST_MAPS tmuf-269608 tmuf-63957 tmuf-247021 tmuf-143303 tmuf-123440 tmuf-2787)
endif()
if(NOT DEFINED FOREVERVIEWER_TEST_IMAGE_MAPS)
    set(FOREVERVIEWER_TEST_IMAGE_MAPS showroom tmuf-269608 tmuf-2787 tmuf-143303)
endif()

set(fv_test_cache "${FOREVERVIEWER_TEST_CACHE}")
if(NOT fv_test_cache)
    if(FOREVERVIEWER_TEST_CORPUS AND IS_DIRECTORY "${FOREVERVIEWER_TEST_CORPUS}/bakecache")
        set(fv_test_cache "${FOREVERVIEWER_TEST_CORPUS}/bakecache")
    else()
        set(fv_test_cache "${CMAKE_BINARY_DIR}/module-test-cache")
    endif()
endif()

add_executable(foreverviewer-module-tests
    module_test.cpp
    api_tests.cpp
    race_tests.cpp
    map_tests.cpp
    image_tests.cpp
    device_loss_tests.cpp)
target_link_libraries(foreverviewer-module-tests PRIVATE foreverviewer_race)
forevervalidator_configure_target(foreverviewer-module-tests)
if(NOT MSVC)
    # Vulkan structs initialised by sType alone.
    target_compile_options(foreverviewer-module-tests PRIVATE -Wno-missing-field-initializers)
endif()

set(fv_test_data --cache "${fv_test_cache}" --references "${CMAKE_CURRENT_SOURCE_DIR}/references")
if(FOREVERVIEWER_TEST_PACKS)
    list(APPEND fv_test_data --packs "${FOREVERVIEWER_TEST_PACKS}")
endif()
if(FOREVERVIEWER_TEST_GAME_DATA)
    list(APPEND fv_test_data --game-data "${FOREVERVIEWER_TEST_GAME_DATA}")
endif()
if(FOREVERVIEWER_TEST_CORPUS)
    list(APPEND fv_test_data --corpus "${FOREVERVIEWER_TEST_CORPUS}")
endif()

# foreverviewer_module_test(NAME CASE [ARGS...] LABELS ... [LAVAPIPE] [VALIDATION])
function(foreverviewer_module_test name test_case)
    cmake_parse_arguments(PARSE_ARGV 2 fv "LAVAPIPE;VALIDATION" "" "ARGS;LABELS")
    set(environment "")
    set(labels ${fv_LABELS})
    if(fv_LAVAPIPE)
        set(launcher ${FOREVERVIEWER_TEST_CPU_LAUNCHER})
        list(APPEND environment "VK_DRIVER_FILES=${FOREVERVIEWER_TEST_LAVAPIPE}"
            "VK_ICD_FILENAMES=${FOREVERVIEWER_TEST_LAVAPIPE}")
        list(APPEND labels lavapipe)
    else()
        set(launcher ${FOREVERVIEWER_TEST_GPU_LAUNCHER})
        list(APPEND labels gpu)
    endif()
    add_test(NAME ${name}
        COMMAND ${launcher} $<TARGET_FILE:foreverviewer-module-tests> ${test_case} ${fv_ARGS} ${fv_test_data})
    if(fv_VALIDATION AND NOT FOREVERVIEWER_TEST_VALIDATION)
        list(APPEND labels novalidation)
    elseif(fv_VALIDATION)
        list(APPEND environment FOREVERVIEWER_VULKAN_VALIDATION=1)
        list(APPEND labels validation)
        # The layer's messages reach stderr as "vulkan: ..."; errors fail.
        set_tests_properties(${name} PROPERTIES
            FAIL_REGULAR_EXPRESSION "vulkan: Validation Error;SYNC-HAZARD")
    endif()
    # A launcher may wait for a shared lock first: it then bounds the run
    # itself (flock;LOCK;timeout;60).
    set(timeout 60)
    if(launcher)
        set(timeout 1800)
    endif()
    set_tests_properties(${name} PROPERTIES
        LABELS "${labels}" TIMEOUT ${timeout} SKIP_RETURN_CODE 77 ENVIRONMENT "${environment}")
endfunction()

# The C API (needs no corpus).
foreverviewer_module_test(fvr-api-errors api-errors LABELS api)
foreach(test_case api-offscreen api-host-image api-host-device api-shared api-files)
    foreverviewer_module_test(fvr-${test_case} ${test_case} LABELS api VALIDATION)
endforeach()

# The race layer: same controls, same states and frames.
foreverviewer_module_test(fvr-race-determinism race-determinism ARGS tmuf-2787 LABELS race)
foreverviewer_module_test(fvr-game-window game-window ARGS tmnf-67906 LABELS race VALIDATION)
set_property(TEST fvr-game-window APPEND PROPERTY ENVIRONMENT
    FOREVERVIEWER_TRACE_GAME_WINDOWS=1 FOREVERVIEWER_VK_KICK_US=1
    FOREVERVIEWER_LIGHTMAP_CONSTANT=neutral FOREVERVIEWER_LIGHTMAP_NO_BAKE=1)
foreverviewer_module_test(fvr-tracker-view tracker-view ARGS tmnf-67906 LABELS race VALIDATION)
set_property(TEST fvr-tracker-view APPEND PROPERTY ENVIRONMENT
    FOREVERVIEWER_LIGHTMAP_CONSTANT=neutral FOREVERVIEWER_LIGHTMAP_NO_BAKE=1)

# Corpus maps: load, one frame, no validation error.
foreach(map ${FOREVERVIEWER_TEST_MAPS})
    foreverviewer_module_test(fvr-map-${map} map-load ARGS ${map} LABELS maps VALIDATION)
endforeach()

# Lavapipe frames against the stored references (320x180).
foreach(map ${FOREVERVIEWER_TEST_IMAGE_MAPS})
    foreverviewer_module_test(fvr-image-${map} image ARGS ${map} LABELS images LAVAPIPE)
endforeach()

# A lost device: calls fail with FVR_ERROR_DEVICE, teardown is clean, a new
# context works.
foreverviewer_module_test(fvr-device-loss device-loss LABELS device-loss)

include("${CMAKE_CURRENT_LIST_DIR}/package_tests.cmake" OPTIONAL)
