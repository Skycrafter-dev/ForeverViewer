# ForeverViewer

ForeverViewer draws TrackMania Nations/United Forever the way the game does,
with Vulkan. It plays a replay in a window, renders it to an image or a video,
and is a library that games, editors and TAS tools use to draw maps and races.

Races are rerun from the replay's recorded inputs through ForeverValidator's
reference physics. Maps, cars and effects come from the installed game files.

## Supported content

All seven United environments and vehicles, and their 49 combinations.
Installed and downloaded vehicle skins, map mods and Bink advertising videos.
The game's race cameras, the active player profile's camera and display
settings, and the race HUD (time, speed, distance, track, author).

The race view reproduces the game's geometry, materials, light maps,
shadows, headlights, sky, water, particles, skid marks, post effects,
vehicle animation and stunt messages. MediaTracker clips are not played.

## Game files

ForeverViewer needs an installed TrackMania United Forever, or Nations
Forever for Stadium only. It looks in `$FOREVERVIEWER_GAME_DIR`, Program
Files, Wine prefixes (`~/.wine`, `~/Games/*`) and Steam libraries.
`--pak-dir` names any other install folder, `Packs` or `GameData` folder.
Downloaded files (skins, mods, videos) are read from the game's
`ProgramData/TrackMania/Cache`, or the folder given by `--downloads`.

## Linux build

Requirements:

- CMake 3.21 or newer, a C++17 compiler (GCC or Clang), Perl
- Vulkan headers and loader, OpenSSL, zlib, libjpeg, GLFW 3 and FFmpeg
  development packages
- Network access on the first configure (pinned glslang, Vulkan Memory
  Allocator, SPIRV-Cross, SPIRV-Headers and MojoShader)
- At run time: a GPU with Vulkan 1.2

```sh
cmake -S . -B build-product \
  -DCMAKE_BUILD_TYPE=Release \
  -DFOREVERVALIDATOR_BUILD_CLI=OFF \
  -DFOREVERVALIDATOR_BUILD_TESTS=OFF \
  -DFOREVERVALIDATOR_BUILD_BENCHMARKS=OFF \
  -DFOREVERVALIDATOR_ENABLE_CUDA=OFF
cmake --build build-product --target foreverviewer
```

This creates `build-product/foreverviewer`. Clang Release builds use ThinLTO
and need an LTO-capable linker such as lld (`-fuse-ld=lld`); without one,
LTO is skipped.

## Command line

```sh
build-product/foreverviewer "/path/to/run.Replay.Gbx"
```

The window plays the countdown, the race and the finish, then closes. Keys:
`1` `2` `3` switch race cameras, `F3` cycles the timing overlay, `V` toggles
vsync.

| Option | |
| --- | --- |
| `--pak-dir PATH` | game install to use |
| `--downloads PATH` | folder with downloaded skins, mods and videos |
| `--camera 1\|2\|3` | starting race camera (default: the player profile's) |
| `--width N --height N` | resolution (default: the game's display settings) |
| `--no-hud` | hide the race HUD |
| `--overlay` | start with the timing overlay |
| `--no-vsync` | start without vsync |
| `--capture PATH --capture-ms TIME` | render one frame at race time `TIME` (negative during the countdown) to a PPM file |
| `--video PATH` | render the whole run offline to MP4 or WebM ([options](docs/video-capture.md)) |
| `--diagnostics` | print decoded replay, scene, material and camera details |

## Library

The renderer is a library with a stable C interface
(`include/foreverviewer/render.h`, C++ wrappers in `render.hpp`). It loads
maps and draws frames into memory, the host's window, the host's Vulkan
images, or images shared with OpenGL and Direct3D hosts without copies. The
optional race layer (`render_race.h`) drives TMUF's physics from controls or
replays and shows the race as the game does.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DFOREVERVIEWER_BUILD_APP=OFF \
  -DFOREVERVIEWER_SHARED=ON -DCMAKE_INSTALL_PREFIX="$HOME/.local"
cmake --build build && cmake --install build
```

```cmake
find_package(ForeverViewer 0.3 REQUIRED COMPONENTS render)
target_link_libraries(game PRIVATE ForeverViewer::render)
```

Guide: [docs/library.md](docs/library.md). Reference:
[docs/render-api.md](docs/render-api.md). Examples: `examples/library/`,
`examples/interop/`.

## Browser

`web/` builds the viewer to WebAssembly with WebGPU, from the same engine and
renderer sources. See [web/README.md](web/README.md).

## Repository layout

```text
include/foreverviewer     renderer and race-layer API
include/forevervalidator  simulation and validation API
src/app/viewer            renderer and the foreverviewer program
src/app/render_api        C interface
src/app/vk                Vulkan layer
src/app/assets            game install and file access
src/engine                game scene, materials and physics runtime
src/format                replay, GBX, pack and solid decoding
src/simulation            deterministic simulation runtime
web                       WebAssembly/WebGPU build
forevertas                ForeverTAS render module
examples                  library and interop host programs
```

## Acknowledgements

Development was accelerated with LLM assistance.
