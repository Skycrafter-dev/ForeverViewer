# Render module tests

`-DFOREVERVIEWER_BUILD_TESTS=ON` builds `foreverviewer-module-tests` (one
program, one case per run, public headers only) and registers its cases
with ctest (`tests/module/CMakeLists.txt`). Each test runs in well under
60 s; none needs the old `tests/fixtures`.

| ctest name | labels | what it checks |
|---|---|---|
| `fvr-api-errors` | api | argument checks: null/unsized descs, missing installs, bad formats, unreadable maps, short buffers fail with their documented `FVR_ERROR_*` and a message |
| `fvr-api-offscreen` | api, validation | owned RGBA/BGRA targets; RGB8/RGBA8/BGRA8/padded readbacks agree; a view draws the same pixels twice and in either format |
| `fvr-api-host-image` | api, validation | frames drawn into a host's VkImage (RGBA, BGRA) equal the owned target's, rows bottom-up in the host's image |
| `fvr-api-host-device` | api, validation | the library on a device the host made from `fvr_vulkan_requirements_get` draws the same frame; the host's queue lock is used |
| `fvr-api-shared` | api, validation | the shared ring driven as a host would (import ready/released semaphores, wait, signal, release); a held slot is refused |
| `fvr-api-files` | api, validation | game files through the provider callbacks only (no packs directory) give the installation's frame; the provider is released |
| `fvr-race-determinism` | race | the race layer: the same controls give bit-identical states and frames; a snapshot restored and replayed reaches the same state |
| `fvr-map-<stem>` | maps, validation | a corpus map loads, its info is sane and a frame from its start is lit (one map per environment) |
| `fvr-image-<scene>` | images, lavapipe | a 320x180 lavapipe frame equals `tests/module/references/<scene>.ppm.gz` (the block showroom and corpus maps loaded from bytes) |
| `fvr-device-loss` | device-loss | `FOREVERVIEWER_VULKAN_LOSE_DEVICE=N` at several N: calls fail with `FVR_ERROR_DEVICE` and keep failing, nothing hangs, teardown is clean, a new context draws |
| `fvr-package-*` | package | the installed shared library from another project: `find_package(ForeverViewer)` and pkg-config |

Tests skip (ctest "Not Run", exit 77) when their data is missing:

    -DFOREVERVIEWER_TEST_PACKS=<TMUF>/Packs
    -DFOREVERVIEWER_TEST_GAME_DATA=<TMUF>/GameData    (optional)
    -DFOREVERVIEWER_TEST_CORPUS=<corpus>              (maps/<stem>.Challenge.Gbx, downloads/, bakecache/)

The light-map cache is the corpus's `bakecache` (or
`FOREVERVIEWER_TEST_CACHE`). The `gpu` tests use the default device,
`lavapipe` tests force lavapipe through `VK_DRIVER_FILES`
(`FOREVERVIEWER_TEST_LAVAPIPE`), and `validation` tests run with
`FOREVERVIEWER_VULKAN_VALIDATION=1` and fail on any `Validation Error` or
`SYNC-HAZARD` message.

On a shared machine, give each test a lock and its own time limit:

    -DFOREVERVIEWER_TEST_GPU_LAUNCHER="flock;/tmp/gpu.lock;timeout;60"
    -DFOREVERVIEWER_TEST_CPU_LAUNCHER="flock;/tmp/cpu.lock;timeout;60"

Running:

    ctest --test-dir build -L api --output-on-failure
    ctest --test-dir build -L images
    build/foreverviewer-module-tests list
    build/foreverviewer-module-tests map-load tmuf-2787 --packs ... --corpus ... --dump /tmp/frames

## Image references

Lavapipe draws the same bytes every run, so an image test passes only on
an exact match. When a change is meant to alter images, look at the
frames (`--dump DIR` writes the frame and its reference), then rewrite the
references on lavapipe:

    VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json \
      build/foreverviewer-module-tests image tmuf-2787 --update \
      --references tests/module/references --packs ... --corpus ...

and commit them with the change that explains them.
