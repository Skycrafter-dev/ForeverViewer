# ForeverViewer

ForeverViewer plays a TrackMania United Forever replay in a native window and
closes when the run finishes. It is a reference-backend specialization of
ForeverValidator: the shipped executable contains no batched, CUDA,
optimized-CPU, speculative-ticking, validation CLI, or search backend.

The viewer reconstructs the race from the replay's recorded inputs and loads
the original installed TMUF assets. It supports all seven United environments,
all seven vehicle models, their cross-environment combinations, installed
vehicle skins, the active player camera selection, and the active TMUF display
profile. The race view includes the native camera, geometry, materials,
lighting, shadows, sky, water, particles, post effects, vehicle animation, and
the requested race HUD: time, speed and distance, track, and author.

## Requirements

- A TrackMania United Forever (or Nations Forever, Stadium only)
  installation
- A GPU with Vulkan 1.2
- CMake 3.21 or newer, a C++17 compiler, and Perl
- Vulkan (headers and loader), OpenSSL, zlib, libjpeg, GLFW, and FFmpeg
  development packages

ForeverViewer finds the installation in the usual places
(`$FOREVERVIEWER_GAME_DIR`, Program Files, Wine prefixes under `~/Games`
and `~/.wine`, Steam libraries). Pass `--pak-dir` when it is elsewhere.

## Build

Build the release product without inherited tools or tests:

```sh
cmake -S . -B build-product \
  -DCMAKE_BUILD_TYPE=Release \
  -DFOREVERVALIDATOR_BUILD_CLI=OFF \
  -DFOREVERVALIDATOR_BUILD_TESTS=OFF \
  -DFOREVERVALIDATOR_BUILD_BENCHMARKS=OFF \
  -DFOREVERVALIDATOR_ENABLE_CUDA=OFF
cmake --build build-product --target foreverviewer -j2
```

The product executable is `build-product/foreverviewer`.

GCC and Clang both build it. The Release targets that use link-time
optimisation (the simulation's tools and benchmarks; not the renderer's
libraries) get LTO with GCC and ThinLTO with Clang, which needs a linker
that understands it, such as lld:

```sh
CC=clang CXX=clang++ cmake -S . -B build-clang \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld \
  -DCMAKE_SHARED_LINKER_FLAGS=-fuse-ld=lld \
  -DCMAKE_MODULE_LINKER_FLAGS=-fuse-ld=lld
```

Without a linker that can do LTO, configuration warns and builds without it.

## Run

```sh
build-product/foreverviewer "/path/to/run.Replay.Gbx"
```

Use a different TMUF installation:

```sh
build-product/foreverviewer \
  --pak-dir "/path/to/TmUnitedForever/Packs" \
  "/path/to/run.Replay.Gbx"
```

`--camera 1|2|3` selects the corresponding in-race camera from the vehicle's
installed camera collector. Without that option, ForeverViewer uses the camera
selected by the active TMUF player profile. The legacy class aliases
`race|race2|race3|internal` remain available; `race2` is Stadium camera 1 and
`race3` is Stadium camera 2, not their displayed camera numbers.

The camera controllers and their retained update lifecycle are reconstructed
from ordinary in-race execution, not MediaTracker. Native trace provenance,
coverage, and measured numerical error are in [the camera fixtures](tests/data/camera/README.md).

For deterministic visual inspection, render one frame to a PPM file:

```sh
build-product/foreverviewer \
  --capture /tmp/frame.ppm \
  --capture-ms 5000 \
  "/path/to/run.Replay.Gbx"
```

`--capture-ms` also accepts negative countdown times. Add `--diagnostics` to
print decoded camera, scene, material, vehicle, and replay state details.

## Using ForeverViewer as a library

The renderer is also a library any game, editor or TAS tool can use: a
stable C interface (`include/foreverviewer/render.h`, C++ wrappers in
`render.hpp`) loads maps and draws frames into an image in memory, the
host's own window, the host's Vulkan images, or frames shared with OpenGL
and Direct3D hosts without copies. An optional race layer
(`render_race.h`) drives TMUF's physics from controls or replays and shows
the race as the game does.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DFOREVERVIEWER_BUILD_APP=OFF \
  -DFOREVERVIEWER_SHARED=ON -DCMAKE_INSTALL_PREFIX="$HOME/.local"
cmake --build build && cmake --install build
```

```cmake
find_package(ForeverViewer 0.1 REQUIRED COMPONENTS render)
target_link_libraries(game PRIVATE ForeverViewer::render)
```

Start with [docs/library.md](docs/library.md) (requirements, build and
install, integration modes, game files, race layer) and the programs in
`examples/library/`; every call is described in
[docs/render-api.md](docs/render-api.md).
