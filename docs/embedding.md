# Embedding ForeverViewer

Games, editors, and tools can draw TMUF scenes with ForeverViewer's renderer
while owning their own window, input, and frame loop. Hosts outside this
repository use the stable C interface, `include/foreverviewer/render.h`
([library.md](library.md), [render-api.md](render-api.md)), which is built on
the C++ API described here.

`include/foreverviewer/embed.h` is that C++ API. It draws on a device of
ForeverViewer's own Vulkan layer (`vk::Gpu`, `vk::Image` from `src/app/vk`),
so its hosts build against the repository's sources: the viewer, the race
benchmark, the tests and the examples in `examples/interop/`.

## Build

Add the repository as a subdirectory and link the render library:

```cmake
set(FOREVERVIEWER_BUILD_APP OFF CACHE BOOL "" FORCE)
add_subdirectory(external/ForeverViewer foreverviewer EXCLUDE_FROM_ALL)
target_link_libraries(game PRIVATE ForeverViewer::render)
```

Libraries (static archives in a source build):

- `ForeverViewer::render` (`foreverviewer_render`): scenes from installed
  maps or caller-authored blocks, drawn through Vulkan. It links no
  simulation or validation code: scenes come from
  `src/scene/map_scene_loader.h`, which builds the same render scene the
  physics sandbox builds, without stepping anything.
- `ForeverViewer::race` (`foreverviewer_race`): `Race`, `RacePredictor`,
  `RaceSimulation` and the race half of `Renderer` (`LoadRace`,
  `RenderRace`, ghosts, HUD), on top of the renderer and the simulation.
  Built when `FOREVERVIEWER_BUILD_RACE` is on (default); the viewer
  application and the race benchmark need it.

Internal layers: `foreverviewer_scene` (`src/engine`, `src/format`,
`src/scene`: installed packs, maps, render scenes), `foreverviewer_core`
(`src/simulation`, `src/validation`), `foreverviewer_vk`.

Options:

- `FOREVERVIEWER_BUILD_RENDER_LIBRARY` (default `ON`) builds the render
  library even when the viewer application is off.
- `FOREVERVIEWER_BUILD_RACE` (default `ON`): race playback.
- `FOREVERVIEWER_WITH_FFMPEG` (default `ON`): Bink videos (adverts, screens)
  play through FFmpeg; off drops FFmpeg and its dependencies, and video
  textures keep their still image.
- `FOREVERVIEWER_WITH_WINDOW` (default `ON`): the renderer's own window
  (GLFW). Off drops GLFW; hosts present into their own targets and opening
  the renderer's window fails.
- `FOREVERVIEWER_BUILD_EXAMPLES` (default on when top level): the example
  programs, `examples/library/` (public headers only) and
  `examples/interop/` (with race playback).
- `FOREVERVIEWER_SHARED` (default `OFF`): also builds
  `libforeverviewer_render.so` (render only) and, with race playback,
  `libforeverviewer_race.so` (renderer plus race playback). Link exactly
  one: each holds the renderer, and both in one program would load two
  copies of its state. The CMake package refuses a target linking both;
  the pkg-config files conflict. Each holds everything statically and exports only the C ABI
  (`fvr_*`) and `foreverviewer::embed`; the version is the project's
  (`SOVERSION` major.minor while 0.x).
- `FOREVERVIEWER_INSTALL` (default on when top level): with
  `FOREVERVIEWER_SHARED`, `cmake --install` puts the libraries, the shader
  compiler they load (`libvkd3d-shader`), `include/foreverviewer`, a CMake
  package and pkg-config files under the prefix:

```cmake
find_package(ForeverViewer 0.1 REQUIRED COMPONENTS render)
target_link_libraries(game PRIVATE ForeverViewer::render)
```

```sh
c++ game.cpp $(pkg-config --cflags --libs foreverviewer-render)
```

`tests/package_consumer` is a project that builds against either form.

Hosts should prefer the shared libraries: they keep ForeverViewer's code and
its third-party copies (glslang, VMA, SPIRV-Cross) out of the host's link,
export only the API, and need no matching compiler flags. The static
archives are for source builds (`add_subdirectory`); they are built without
IPO/LTO, because LTO bytecode in archives linked into a host breaks under
some host flags (Qt 6 adds `-mno-direct-extern-access` to its translation
units, and a host built so failed at load against LTO archives).

## Display Profile

Embedding uses the fixed [parity target](parity-target.md), not the installed
profile's rendering quality: PC3 High (ShaderQuality 4, native material key
`0x00030003`), highest textures, shadows, filtering, water, vehicle and particle
quality, and post effects/bloom. Anti-aliasing and motion blur remain OFF;
the optional artistic color effect is OFF, as in the native highest preset.
The same device is scoped around scene construction, including asynchronous
`PrepareScene`, and used during upload for both scenes and races. An installed
PC2 profile therefore cannot select unsupported PC2 materials for the host.
Different threads retain independent device scopes.

Light-map size is deliberately unchanged: it still comes from the installed
profile (`LightMapQuality=1`: 2048 square), subject to
`Scene::lightMapAtlasLimit`. The native maximum is 8192. User content,
profile identity, resolution and gamma are not replaced by a quality preset.

Standalone playback uses the same defaults, but accepts an explicit
`FOREVERVIEWER_SYSTEM_CONFIG=/path/to/SystemConfig.Gbx` without applying the
preset, preserving pinned oracle comparisons. Embedded rendering ignores that
standalone-only override. No installed file is modified. Embedded light-map
cache keys include the preset revision as well as the source profile bytes,
so caches baked under inherited PC2 settings cannot be reused accidentally.

## Scenes

A scene is a list of installed TMUF blocks on the environment grid, using
the values a `Challenge.Gbx` archives: block name, cell coordinate,
direction, variant, and ground placement. No map or replay file is
involved. `PhysicsSandbox::LoadAuthoredScene` builds the scene through the
same challenge construction, decoration, automatic base, and vehicle visual
path as a replay's map; the renderer then bakes its light map and uploads it.

```cpp
namespace fe = foreverviewer::embed;

fe::Options options;
options.packDirectory = "/path/to/TmUnitedForever/Packs";
options.cacheDirectory = "/path/to/cache";   // optional
options.gpu = &gpu;                           // a foreverviewer::vk::Gpu
auto renderer = fe::Renderer::Create(options, &error);

fe::Scene scene;
scene.environment = fe::Environment::Stadium;
scene.mood = "Sunset";
scene.blocks = {{"StadiumPlatformRoad", 16, 1, 16, 0, 0, true}};
renderer->LoadScene(scene, &error);

renderer->SetVehiclePose({528.0f, 9.0f, 528.0f}, {1.0f, 0.0f, 0.0f, 0.0f});
gpu.BeginFrame();
renderer->Render(camera, {&colorImage, width, height}, seconds);
gpu.EndFrame();
```

`Render` draws into any 8-bit RGBA or BGRA `vk::Image` of the device, inside
a frame the host began, and leaves the device's draw state modified.

`Create` and `PrepareScene` need no device; every other call draws on
`Options::gpu` (or the one given later with `SetGpu`). `PrepareScene` does
the CPU half of a load (decoding archives, materials, and textures), so a
host can start it before its window and device exist and call `LoadScene`
with the same scene once they are ready; `LoadScene` then only uploads.

## Race Clocks

`RaceFrame::clockMs` drives the race adapter and scene animation. The start
countdown selects 3, 2, 1 and Go! from this clock, but fades them on native
interface time, independently of a paused race. Live hosts need not supply
another clock: `RenderRace` uses monotonic wall time for those UI effects.
For deterministic recording, set `RaceFrame::interfaceTimeMs` to an
independently advancing UI clock. Repeated frames do not restart a cue, nor
does a restart while the same digit remains selected.

## Crowds

`Renderer::SetRaceCrowd` adds a crowd of ghost cars following packed runs:
see [crowds.md](crowds.md). No crowd is drawn until a host supplies one.

The ordinary ghost keeps selecting local lights around the player by
default. After loading a race, call `Renderer::SetRaceGhostOwnLighting(true)`
to select lights around the ghost instead. The option only affects a posed
ghost, not the player or track. Use `false` to restore the default.

## Light-map cache

Baking a full Stadium light map takes several seconds. With
`Options::cacheDirectory`, a bake is stored under a key derived from the
scene's blocks, the installed packs, and the active display profile, and
reused by later loads. Bump `StandaloneLightMapCacheVersion` in
`src/app/viewer/standalone_lightmap_cache.h` whenever the baker's output
changes for identical inputs.

A showroom-style scene rarely needs the stadium around it. With
`Scene::decoration = false` only the listed blocks are built: no stands,
terrain, or clouds, so the load skips the decoration's archives and its
800 MB of decoded textures. The mood's sun, sky, and light-map settings
still apply.

A bake renders 2048-square shadow maps framed on the scene into an atlas
sized by the display settings, which spends centimetre texels on a scene of
a few blocks. `Scene::lightMapAtlasLimit` and `Scene::lightMapShadowScale`
trade that detail for time; for a one-block showroom, 1024 and 8 are
indistinguishable from the defaults and about six times faster. The
defaults match the game's own bake.

`Renderer::HasCachedLighting` tells whether a scene would load without a
bake, so a host can prefer cached scenes or bake an upcoming one ahead of
time. `Options::lightingThreads` limits a bake's threads, for bakes that run
beside the host's frame loop.
