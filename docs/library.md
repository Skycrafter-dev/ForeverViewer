# Using ForeverViewer as a library

ForeverViewer's renderer draws TrackMania Nations/United Forever maps the
way the game shows them (materials, baked light maps, shadows, water, sky,
particles, post effects) with Vulkan, for any program: a game, an editor, a
TAS tool, a replay viewer. The host describes each frame (camera, car pose,
wheels, time) and gets the picture in an image of its own, in a window, or
in memory. Nothing is simulated unless the host asks for the optional race
layer, which drives TMUF's own physics from controls or replays.

| Header | Library | What |
|---|---|---|
| `foreverviewer/render.h` | `ForeverViewer::render` | the stable C interface: contexts, scenes, targets, frames |
| `foreverviewer/render.hpp` | (header only) | C++ owners over `render.h` |
| `foreverviewer/render_race.h`, `render_race.hpp` | `ForeverViewer::race` | race layer: TMUF physics, race cameras, HUD, replays, overlays |
| `foreverviewer/embed.h`, `assets.h` | either | the C++ API the C interface is built on; it takes ForeverViewer's own `vk::Gpu`, so it is for code built inside this repository |

New hosts use `render.h` (or its C++ wrapper): it is the interface that
keeps working across library versions. The reference for every call is
[render-api.md](render-api.md); this page is the way in.

## Requirements

At run time:

- A GPU with Vulkan 1.2 and the features `fvr_vulkan_requirements_get`
  lists (current NVIDIA and AMD drivers; Mesa's lavapipe works too, on the
  CPU, and draws the same frame every run, which suits tests).
- The game's files: an installed TMNF (Stadium only) or TMUF, given by its
  folder, its `Packs` folder or its `GameData` folder, or served by the host
  (see [Game files](#game-files)). Maps and replays are the game's
  `.Challenge.Gbx` and `.Replay.Gbx` files.

To build (Linux; see `build-windows.bat` for Windows):

- CMake 3.21 or newer (3.24 for the shared libraries), Ninja or Make, a C++17
  compiler (GCC or Clang), Perl.
- Development packages: Vulkan headers and loader, OpenSSL (libcrypto), zlib,
  libjpeg, GLFW 3 (3.4 for Wayland windows) unless
  `FOREVERVIEWER_WITH_WINDOW=OFF`, and FFmpeg (libavformat,
  libavcodec, libswscale, libavutil) unless `FOREVERVIEWER_WITH_FFMPEG=OFF`
  (then videos in maps show their still image).
- Network access the first time CMake configures: it fetches glslang,
  Vulkan Memory Allocator, SPIRV-Cross, SPIRV-Headers and MojoShader at
  pinned versions.

## Build and install

The shared libraries are the simplest to use from another project: they
hold everything (the renderer and its third-party code), export only the
API, and need no matching compiler flags.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DFOREVERVIEWER_BUILD_APP=OFF \
  -DFOREVERVIEWER_SHARED=ON \
  -DCMAKE_INSTALL_PREFIX="$HOME/.local"
cmake --build build
cmake --install build
```

This installs `libforeverviewer_render.so` (render only) and
`libforeverviewer_race.so` (the renderer plus the race layer: link one or
the other), the shader compiler they load (`libvkd3d-shader`, beside them),
`include/foreverviewer/`, a CMake package and pkg-config files.

Options:

| Option | Default | |
|---|---|---|
| `FOREVERVIEWER_SHARED` | `OFF` | also build the shared libraries |
| `FOREVERVIEWER_INSTALL` | on when top level | install them with headers and package files |
| `FOREVERVIEWER_BUILD_RACE` | `ON` | the race layer (links the simulation) |
| `FOREVERVIEWER_WITH_FFMPEG` | `ON` | play Bink videos (adverts, screens) through FFmpeg |
| `FOREVERVIEWER_WITH_WINDOW` | `ON` | the module's own window (GLFW); off drops GLFW, hosts present themselves |
| `FOREVERVIEWER_BUILD_APP` | on when top level | the standalone replay viewer |
| `FOREVERVIEWER_BUILD_EXAMPLES` | on when top level | `examples/` |

### In a CMake project

Against an installed library:

```cmake
find_package(ForeverViewer 0.3 REQUIRED COMPONENTS render)   # or: race
target_link_libraries(game PRIVATE ForeverViewer::render)    # or: ForeverViewer::race
```

Or from the sources, as part of the host's build (static libraries):

```cmake
set(FOREVERVIEWER_BUILD_APP OFF CACHE BOOL "" FORCE)
add_subdirectory(external/ForeverViewer foreverviewer EXCLUDE_FROM_ALL)
target_link_libraries(game PRIVATE ForeverViewer::render)
```

While the version is 0.x, a minor version may break compatibility, so the
package matches the same minor version (`find_package(ForeverViewer 0.3)`
takes 0.3.x only).

### With pkg-config

```sh
export PKG_CONFIG_PATH="$HOME/.local/lib/pkgconfig"
cc  game.c   $(pkg-config --cflags --libs foreverviewer-render) -o game
c++ tas.cpp  $(pkg-config --cflags --libs foreverviewer-race)   -o tas
```

The program must find the library when it runs: install to a prefix the
loader searches, or link with `-Wl,-rpath,$HOME/.local/lib`.

## A first program

Load a map and save a frame, in C (`examples/library/map_frame.c` is the
complete program):

```c
#include <foreverviewer/render.h>

fvr_context_desc desc = FVR_INIT(fvr_context_desc);
desc.packs_directory = "/games/TmUnitedForever";      /* folder, Packs or GameData */
desc.cache_directory = "/home/me/.cache/foreverviewer"; /* baked light maps */
fvr_context context;
if (fvr_context_create(&desc, &context) != FVR_OK) puts(fvr_last_error());

fvr_map_desc map = FVR_INIT(fvr_map_desc);
map.path = "A01-Race.Challenge.Gbx";
fvr_scene scene;
fvr_scene_load_map(context, &map, &scene);

fvr_target_desc size = FVR_INIT(fvr_target_desc);
size.width = 1280;
size.height = 720;
fvr_target target;
fvr_target_create(context, &size, &target);

fvr_scene_info info = FVR_INIT(fvr_scene_info);
fvr_scene_get_info(scene, &info);
fvr_vehicle car = FVR_INIT(fvr_vehicle);       /* the car at the start */
memcpy(car.position, info.start_position, sizeof car.position);
memcpy(car.rotation, info.start_rotation, sizeof car.rotation);

fvr_camera camera = FVR_INIT(fvr_camera);
/* camera.position, .target: where the camera is and what it looks at */
fvr_view view = FVR_INIT(fvr_view);
view.camera = &camera;
view.time_seconds = 1.0;
view.vehicles = &car;
view.vehicle_count = 1;
fvr_render(scene, target, &view, NULL);

unsigned char *rgb = malloc(1280 * 720 * 3);   /* top-down RGB rows */
fvr_target_read_pixels(target, FVR_FORMAT_RGB8, rgb, 1280 * 720 * 3, 0);

fvr_context_destroy(context);   /* frees its scenes and targets too */
```

Things every host should know:

- Check the library at startup: `fvr_version_compatible(FVR_VERSION)`
  returns 0 when the library loaded is not one the host's headers describe
  (the library cannot tell by itself).
- Every struct starts with `size`; `FVR_INIT(type)` makes one with its
  size set and every field at its default (zero, unless the comment says
  otherwise). Arrays are read with their first element's `size` as the
  stride (`fvr_block`, `fvr_route_point`, ...: give each element its
  size), and structs are passed by pointer, never embedded (`fvr_view`
  takes its `fvr_camera` by pointer).
- Calls that can fail return `FVR_OK` (0) or a negative error;
  `fvr_last_error()` says why, for the calling thread. The C++ wrappers return empty objects
  or `false` instead, and throw nothing.
- Calls on one context, and on the scenes and targets made from it, must
  not overlap. Different contexts are independent.
- The first load of a map may bake its light map on the GPU: about 0.5 to
  5 s for a Stadium map on an RTX 5060. Give `cache_directory` so later loads
  skip it.
  With `FVR_SCENE_LIGHTING_IN_BACKGROUND` the load returns at once and the
  light map fills in while frames are drawn (`fvr_scene_lighting_pending`
  says when it is complete).
- Frames keep OpenGL's row order (row 0 at the bottom) in every target.
  `fvr_target_read_pixels` returns rows top-down; a Vulkan or D3D host that
  samples the image flips v; an OpenGL host samples it upright.
- Positions are TMUF world coordinates in metres, +Y up; rotations are
  quaternions (x, y, z, w). A car faces +Z of its rotation.

## Where frames go

A context draws into targets. Pick the one that fits the host:

| Host | Target | Copies |
|---|---|---|
| Wants a picture in memory (thumbnails, tests, video) | `fvr_target_create` + `fvr_target_read_pixels` | GPU to CPU |
| Has a window, no renderer of its own | its window: `fvr_context_desc.window` + `fvr_target_create_window` | none |
| Renders with Vulkan | its `VkImage`: `fvr_target_wrap_vulkan`, on the context's device or the host's own | none |
| Renders with OpenGL, or lives in another process | shared frames: `fvr_target_create_shared` | none |
| Renders with Direct3D 11/12 (Windows) | its textures: `fvr_target_import_d3d` | none |

### Its own window

The host makes a window without a graphics API of its own (GLFW:
`GLFW_CLIENT_API` = `GLFW_NO_API`) and hands over its native handles; the
context then makes a device that can present to it, and a window target
presents each frame:

```cpp
#include <foreverviewer/render.hpp>

fvr_window_desc window = FVR_INIT(fvr_window_desc);
window.platform = FVR_WINDOW_XLIB;          // or XCB, WAYLAND, WIN32
window.display = glfwGetX11Display();
window.window = glfwGetX11Window(glfwWindow);

fvr_context_desc desc = FVR_INIT(fvr_context_desc);
desc.packs_directory = packs;
desc.window = &window;
fvr::Context context = fvr::Context::Create(desc);
fvr::Scene scene = fvr::Scene::LoadMap(context, "A01-Race.Challenge.Gbx");
fvr::Target target = fvr::Target::ForWindow(context, width, height, /*vsync=*/true);

while (running) {
    // after the window changed size: target.Resize(width, height);
    scene.Render(target, view);   // draws and presents
}
```

`examples/library/glfw_window.cpp` is the complete program (X11, Wayland
and Win32). A frame drawn while the swapchain is remade after a resize is
dropped.

### A Vulkan host

Two ways, both drawing straight into the host's image:

- The host makes its images on the context's device:
  `fvr_context_get_vulkan` gives the instance, physical device, device,
  queue and queue family. It creates a 2D `R8G8B8A8_UNORM` or
  `B8G8R8A8_UNORM` image with COLOR_ATTACHMENT, SAMPLED, TRANSFER_SRC and
  TRANSFER_DST usage and wraps it with `fvr_target_wrap_vulkan`, saying the
  layout it is in when a frame starts (`layout_before`, UNDEFINED to discard)
  and the one frames leave it in (`layout_after`).
- The library draws on the host's device: the host enables
  `req.instance_extensions` on its instance and, after
  `fvr_vulkan_requirements_get(physical_device, &req)`,
  `req.device_extensions` and the feature chain `req.features_chain`
  (as `VkDeviceCreateInfo::pNext`) on its device, then passes the
  device in `fvr_context_desc.host_vulkan` (instance, physical device,
  device, queue family and index, and optional lock/unlock callbacks if
  other threads submit on that queue).

Order the host's use of the image with the frame through `fvr_submit`: a
semaphore the frame waits on and one it signals (binary, or timeline
values). On the same queue, submission order is enough when the host's
first barrier on the image waits on all commands.

### Shared frames: OpenGL hosts and other processes

`fvr_target_create_shared` makes a ring of images (2 by default) on
exportable memory, each with a `ready` semaphore the frame signals and a
`released` one the host signals. `fvr_target_export_shared` gives a slot's
memory and semaphores as fds (Linux) or NT handles (Windows) that OpenGL
imports with `GL_EXT_memory_object` and `GL_EXT_semaphore`. Per frame:

```c
fvr_render(scene, shared, &view, NULL);   /* FVR_ERROR_NOT_READY: the next slot is still the host's */
uint32_t slot;
fvr_target_last_slot(shared, &slot);
/* GL: glWaitSemaphoreEXT(ready[slot]), draw with texture[slot],
       glSignalSemaphoreEXT(released[slot]), glFlush() */
fvr_target_release_slot(shared, slot);
```

The OpenGL context must be on the same GPU (compare
`fvr_vulkan_handles.device_uuid` and `driver_uuid` with
`GL_DEVICE_UUID_EXT` and `GL_DRIVER_UUID_EXT`).

Direct3D 11 and 12 hosts (Windows) share textures the other way:
`fvr_target_import_d3d` imports the host's shareable textures and one
shared fence, and frames are ordered on fence values
(`fvr_submit.wait_value`, `signal_value`). [render-api.md](render-api.md)
has the details; [interop.md](interop.md) has the measured costs of each
path and complete host programs (`examples/interop/`).

## Game files

A context reads every game file through one stack, first match wins:

1. files added in memory with `fvr_context_add_file` (a skin, a map's
   custom sign);
2. the host's provider, `fvr_context_desc.files`: callbacks to read, list
   and stat files (and optionally give a local path), called from several
   threads;
3. `downloads_directory`: files that maps fetch by URL (custom signs, skins,
   mods), stored by their game path;
4. the installation found from `packs_directory`, its user folder (profile,
   skins, mods) and the game's own download cache.

Files are named by area (`FVR_AREA_PACKS`, `GAMEDATA`, `USER`,
`DOWNLOADS`) and game path (`Stadium\Media\Texture\Image\Road.dds`): `\` or
`/`, any letter case. Without `packs_directory`, the host's files are all
there is: a provider that serves `Packs/packlist.dat`, the `.pak` archives
and the GameData files renders as well as an install. Videos (`.bik`) play
only from files with a local path. A map with a mod shows the mod's
textures, as the game does. [assets.md](assets.md) describes how
installations are found and read.

## The race layer

`render_race.h` (library `ForeverViewer::race`) adds TMUF's physics for
hosts that drive or replay runs, and shows the race as the game does: the
simulated car with its wheels, suspension, skid marks and smoke, the race
cameras (keys 1-3), the countdown and the HUD.

```cpp
#include <foreverviewer/render_race.hpp>

fvr::Replay replay = fvr::Replay::Read(context, bytes.data(), bytes.size());
fvr_replay_info run = replay.Info();          // track, player, finish, controls

fvr::Race race = fvr::Race::Create(context, "A01-Race.Challenge.Gbx");
race.SetControls({run.controls, run.controls + run.control_count});

for (uint32_t ms = 0; ms <= run.finish_ms + 1000; ms += 10) {
    fvr_race_view view = FVR_INIT(fvr_race_view);
    view.flags = FVR_RACE_VIEW_HUD;
    view.clock_ms = 2600.0 + ms;              // the countdown takes 2.6 s
    race.Render(target, view);
    race.Step(1);                             // one 10 ms tick
}
```

- The race stands at race time 0 after `fvr_race_create`;
  `fvr_race_step` advances whole 10 ms ticks and `fvr_race_get_state`
  gives the car's pose, speed, checkpoints and finish.
- Controls are TMUF's: accelerate, brake, steer left/right, analog steer
  and gas (-65536 to 65536), respawn, at race times that are multiples of
  10 ms. `fvr_replay_read` gives a `.Replay.Gbx`'s controls in that form.
- `fvr_race_view.clock_ms` is the presentation clock from the start of the
  countdown; the race begins at 2600 ms. `tick_blend` (0 to 1) shows the car
  between ticks. For recordings, also give `interface_time_ms` with
  `FVR_RACE_VIEW_INTERFACE_TIME` so countdown cues fade the same every run.
- `fvr_race_save` and `fvr_race_restore` keep and return to exact states
  (cheap: one per tick is fine). After a jump, render with
  `FVR_RACE_VIEW_RESET`; when showing an earlier moment, with
  `FVR_RACE_VIEW_REWINDING`.
- Over the race: a ghost car, routes on the road, holograms, and picking
  from the last frame (`fvr_race_project`, `fvr_race_ray`).

`examples/library/replay_playback.cpp` plays a replay this way, saves
frames, and checks that the simulation finishes at the replay's time.

A host that only renders never needs the race layer: `fvr_view.vehicles`
takes any car pose, wheel state and effects the host computes itself.

## Examples

Built with the project (`FOREVERVIEWER_BUILD_EXAMPLES`, on when
ForeverViewer is the top-level project), or on their own against an
installed library:
`cmake -S examples/library -B build-examples -DCMAKE_PREFIX_PATH=<prefix>`.
They include only `include/foreverviewer/`.

| Program | Source | Shows |
|---|---|---|
| `foreverviewer-example-map-frame` | `examples/library/map_frame.c` | C: load a map, draw the car at the start, save a PPM |
| `foreverviewer-example-glfw-window` | `examples/library/glfw_window.cpp` | C++: a map in a GLFW window, camera circling the start |
| `foreverviewer-example-replay` | `examples/library/replay_playback.cpp` | race layer: replay playback, frames, finish check |

```sh
P="/games/TmUnitedForever/Packs"; C="$HOME/.cache/foreverviewer"
build/foreverviewer-example-map-frame --packs "$P" --cache "$C" A01.Challenge.Gbx a01.ppm
build/foreverviewer-example-glfw-window --packs "$P" --cache "$C" A01.Challenge.Gbx
build/foreverviewer-example-replay --packs "$P" --cache "$C" --out frames run.Replay.Gbx A01.Challenge.Gbx
```

`examples/interop/` holds hosts that use ForeverViewer's internal Vulkan
classes (OpenGL through shared frames, a Vulkan host's device, Qt QRhi,
Direct3D); see [interop.md](interop.md).
