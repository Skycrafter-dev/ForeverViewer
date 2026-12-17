# Render API (C)

`include/foreverviewer/render.h` is the renderer's stable interface for any
host: a game, an editor, a TAS tool, written in any language with a C FFI.
It renders only. The host loads a map or a block scene, then each frame
says where the camera and the car are and gets the frame in an image. No race
is simulated and none of the race API (`embed.h`'s `Race`) is needed.
`include/foreverviewer/render.hpp` wraps it for C++ (header only, move-only
owners, no exceptions), and `render_race.hpp` wraps the race layer.

[library.md](library.md) is the way in: requirements, build and install,
the integration modes, and example programs. This page describes every
call.

`embed.h` keeps working as before; the two draw with the same code, and
`foreverviewer-render-api-test` checks that a frame drawn through one is the
same pixels as through the other.

## Objects

| handle | what | made by |
|---|---|---|
| `fvr_context` | a Vulkan device and a TMUF installation | `fvr_context_create` |
| `fvr_scene` | a map or block scene, uploaded and lit | `fvr_scene_load_map`, `fvr_scene_load_blocks` |
| `fvr_target` | an image frames are drawn into | `fvr_target_create` (owned), `fvr_target_wrap_vulkan` (the host's `VkImage`) |

Destroying a context destroys its scenes and targets. Calls on one context
and its objects must not overlap; separate contexts are independent.

## Example

```c
#include <foreverviewer/render.h>

fvr_context_desc desc = FVR_INIT(fvr_context_desc);
desc.packs_directory = "/games/TmUnitedForever/Packs";
desc.cache_directory = "/home/me/.cache/foreverviewer";  /* optional */
fvr_context context;
if (fvr_context_create(&desc, &context) != FVR_OK) puts(fvr_last_error());

fvr_map_desc map = FVR_INIT(fvr_map_desc);
map.path = "A01-Race.Challenge.Gbx";
fvr_scene scene;
fvr_scene_load_map(context, &map, &scene);

fvr_target_desc size = FVR_INIT(fvr_target_desc);
size.width = 1920;
size.height = 1080;
fvr_target target;
fvr_target_create(context, &size, &target);

fvr_scene_info info = FVR_INIT(fvr_scene_info);
fvr_scene_get_info(scene, &info);

fvr_vehicle car = FVR_INIT(fvr_vehicle);
memcpy(car.position, info.start_position, sizeof car.position);
memcpy(car.rotation, info.start_rotation, sizeof car.rotation);

fvr_camera camera = FVR_INIT(fvr_camera);
/* camera.position, camera.target ... */
fvr_view view = FVR_INIT(fvr_view);
view.camera = &camera;
view.time_seconds = seconds;
view.vehicles = &car;
view.vehicle_count = 1;
fvr_render(scene, target, &view, NULL);

fvr_target_read_pixels(target, FVR_FORMAT_RGBA8, pixels, 1920 * 1080 * 4, 0);
fvr_context_destroy(context);
```

The same in C++:

```cpp
#include <foreverviewer/render.hpp>

auto context = fvr::Context::Create("/games/TmUnitedForever/Packs");
auto scene = fvr::Scene::LoadMap(context, "A01-Race.Challenge.Gbx");
auto target = fvr::Target::Create(context, 1920, 1080);
scene.Render(target, view);
```

## Compatibility rules

- Every struct passed in starts with `uint32_t size` = `sizeof` the struct
  the host was compiled with (`FVR_INIT(type)` does it). The library reads
  only that many bytes, so a host built against an older header keeps
  working; fields it does not send take their defaults. Zero is every
  field's default unless its comment says otherwise.
- Structs the library fills (`fvr_scene_info`, `fvr_vulkan_handles`,
  `fvr_vulkan_requirements`, `fvr_shared_slot_handles`, and the race
  layer's `fvr_race_state`, `fvr_replay_info`) also carry the caller's
  `size`; the library writes at most that much.
- Every struct has `size`, array elements too: an array is read with its
  first element's `size` as the stride. Structs are never embedded in other
  structs (they are passed by pointer), so each can grow on its own.
- Fields are only appended; functions are only added. `fvr_version()`
  returns the library version; a host built against major M runs with any
  library of major M and the same or a newer minor.
- The library cannot see which header a host was built with: a host checks
  at startup with `fvr_version_compatible(FVR_VERSION)` (0: refuse to run). While the major is 0
  the minor takes its place: a host built against 0.N needs a 0.N.x library
  (the shared libraries' SONAME and the CMake package say the same).
- Vulkan handles are `void *` (instance, physical device, device, queue) or
  `uint64_t` (image, semaphore), Vulkan enums and flags `uint32_t` holding
  the Vk value, so the header needs no `vulkan.h`.
- Errors: every call returns `fvr_result` (`FVR_OK` = 0, negative errors);
  `fvr_last_error()` gives the message of the thread's last failure. A
  frame that fails while drawing is ended cleanly (its semaphores wait and
  signal once, a shared slot is handed back) and the next frame draws as
  usual. If even ending it failed (the device out of memory or lost), its
  commands are dropped; the context then returns `FVR_ERROR_DEVICE` from
  every frame and must be recreated.

## Game files

A context reads every game file through one stack: files the host added
with `fvr_context_add_file` (in memory), the host's `fvr_file_provider`
(`fvr_context_desc.files`: read, list, stat, and optionally a local path
and a release callback, called from several threads), the downloads
folder, then the installed game found from `packs_directory` (its folder,
Packs or GameData). Without `packs_directory` the host's files are all
there is. Providers match game paths ignoring case and separators. Videos
play only from files with a local path. A map with a mod shows the mod's
textures (from user content or downloads), as the game does.

## Scenes

- `fvr_scene_load_map`: a `.Challenge.Gbx` by path or bytes. The map is
  built from the installation (blocks, decoration, mood), uploaded, and its
  light map baked unless the cache directory or TMUF's own cache has it.
  The light-map cache is shared with `embed.h` (same keys).
- `fvr_scene_load_blocks`: blocks on the environment grid, as
  `embed::Scene` takes them (name, cell, direction, variant, ground), with
  `FVR_SCENE_NO_DECORATION` for a showroom without stands and terrain, and
  the bake detail knobs (`light_map_atlas_limit`, `light_map_shadow_scale`).
- Both take optional skins for the car and the ghost car (`vehicle_skin`,
  `ghost_skin`): game paths of skin zips as replays name them, found in the
  player's folder, GameData or downloads (or added with
  `fvr_context_add_file`).
- `FVR_SCENE_LIGHTING_IN_BACKGROUND` (also for `fvr_race_create`): the load
  returns before the light-map bake; frames show a neutral light map, then
  a coarse bake, then the full one. `fvr_scene_lighting_pending` /
  `fvr_race_lighting_pending` are 1 until the full one shows, which happens
  on a drawn frame, so keep rendering while waiting.
- `fvr_scene_get_info`: environment, car, mood, name, author, uid, and the
  car's start pose on a map.

## Car skins

- `fvr_scene_set_vehicle_skin` / `fvr_race_set_vehicle_skin`: the car's
  skin from the next frame on, without reloading: a skin zip by game path
  (as `vehicle_skin` takes it), a zip file on the local disk, or `NULL` for
  the car's own material. The `_bytes` forms take a zip in memory. Only the
  skin's car image (its `Diffuse.dds`) applies.
- `fvr_context_profile_vehicle_skin`: the skin the player's TrackMania
  profile picks for a car (`FVR_VEHICLE_*`), as a game path ("" when none or
  the game never ran).
- `fvr_context_vehicle_skins`: the skins installed for a car in GameData,
  the player's folder and the downloads, as game paths, for a host's picker.

## Frames

`fvr_render(scene, target, view, submit)` draws one frame and submits it.

- `fvr_view.camera` (a pointer to an `fvr_camera`): position, a point looked at, up (default +Y),
  vertical field of view (default 60), near and far clip.
- `fvr_view.time_seconds`: the host's scene clock; it animates materials,
  water, clouds and flares, and should increase.
- `fvr_view.vehicles`: the car (none: no car drawn). Pose (position,
  quaternion x, y, z, w), velocity, forward and side speed (taken from the
  velocity when 0), steer, gas, brake (brake lights), turbo, dirt; with
  `FVR_VEHICLE_WHEEL_STATE`, per wheel: spin, suspension, steering angle,
  contact, slip, ground point and surface (otherwise the wheels rest). Skid
  marks, smoke and dust follow these, as they follow the simulation's in
  the race layer. `FVR_VIEW_RESET_EFFECTS` starts effects afresh after a
  jump. On a scene loaded with
  `FVR_SCENE_GHOST_CAR`, the second vehicle is the ghost car (pose and
  brake lights). Further vehicles are not drawn yet.
- `fvr_submit` (optional): a semaphore the frame waits on and one it
  signals, for hosts that use the image on the GPU.

What frames draw: everything the game draws, water reflections included.
`FVR_CONTEXT_FULL_QUALITY` (or FOREVERVIEWER_QUALITY=full) adds the
occluder depth pre-pass, which leaves the image as it is.

Rows are in OpenGL order (row 0 at the bottom) in every target;
`fvr_target_read_pixels` returns top-down rows in RGBA8, BGRA8 or RGB8.

## Targets

- `fvr_target_create`: an image the context owns (RGBA8 or BGRA8).
- `fvr_target_wrap_vulkan`: a `VkImage` the host made on the context's
  device (`fvr_context_get_vulkan` gives it), 2D, R8G8B8A8 or B8G8R8A8
  UNORM, with COLOR_ATTACHMENT, SAMPLED, TRANSFER_SRC and TRANSFER_DST
  usage. Frames draw straight into it. The host says which layout it is in
  when a frame starts (`layout_before`, UNDEFINED to discard) and which
  layout frames leave it in (`layout_after`); `fvr_submit` semaphores
  (binary, or timeline values) order the frame with the host's work.

## Direct3D textures (Windows)

`fvr_target_import_d3d` makes one target per shareable D3D11 texture or
D3D12 resource (NT handles, plus the D3D12 allocation sizes), all ordered
by one shared fence. Per frame the host picks the texture's target and the
fence values: `fvr_submit.wait_value` (what the host signals after its
last use of that texture, 0 for none) and `signal_value` (signalled when
the frame is drawn); the submit's semaphores stay 0. The host then waits
for `signal_value` on its queue and uses the texture, in GENERAL layout,
rows bottom-up. The context's device must be on the host's adapter
(`fvr_vulkan_handles.device_luid`). Untested on real Direct3D here.

## A window of the module's own

A host that just wants frames on screen passes its native window in
`fvr_context_desc.window` (Xlib, XCB, Wayland or Win32 handles; the device
is made for it) and makes one `fvr_target_create_window` target of the
window's size (`FVR_PRESENT_NO_VSYNC` to present uncapped). `fvr_render`
on it draws and presents, upright. After the window changes size the host
calls `fvr_target_resize`; the frame drawn while the swapchain is remade is
dropped. The target reads back like an owned one.

## Shared frames (OpenGL, other processes)

`fvr_target_create_shared` makes a ring of images on exported memory (2 by
default), each with a `ready` semaphore the frame signals and a `released`
one the host signals. `fvr_target_export_shared(target, slot, &handles)`
gives new fds (Linux) or NT handles (Windows) for a slot's memory (size,
dedicated, optimal tiling, as `glImportMemoryFdEXT` takes them) and both
semaphores. Each frame: `fvr_render` draws into the next slot,
`fvr_target_last_slot` says which; the host waits on its `ready`, uses the
image, signals `released`, flushes, and calls `fvr_target_release_slot`.
`fvr_render` returns `FVR_ERROR_NOT_READY` while the next slot is still the
host's. Rows are in OpenGL order, so a GL host samples them upright.

GL hosts on NVIDIA: create the context (`fvr_context_create`, which makes
the device) before the GL context that imports the frames, or keep any
`VkDevice` alive from before it. With NVIDIA's driver 615.71.09 (Linux,
EGL), a GL context created while no `VkDevice` exists in the process never
delivers its `glSignalSemaphoreEXT` to Vulkan, so the first reuse of a slot
waits forever (a `VkInstance` alone does not help).

## The host's own device

A host with its own `VkDevice` lets the library draw on it: it asks
`fvr_vulkan_requirements_get(physical_device, &req)` (with `req.api_version`
set to its instance's version) for the device extensions and the features
chain to enable (`VkDeviceCreateInfo::pNext = req.features_chain`), creates
the device, and passes it in `fvr_context_desc.host_vulkan` (instance,
physical device, device, queue family and index, its instance's version,
and optional lock/unlock callbacks around the library's queue use when the
host submits on that queue from other threads).

## Race layer (optional)

`include/foreverviewer/render_race.h` adds TMUF's physics for hosts that
drive or replay runs: `fvr_race_create` loads a map on a context,
`fvr_race_set_controls` gives the control timeline (TMUF's switches and
analog steer/gas at race times, multiples of 10 ms), `fvr_race_step`
advances ticks, `fvr_race_save`/`fvr_race_restore` keep and return to exact
states, and `fvr_race_render` draws the race as the game shows it: the car
with its simulated wheels, suspension, skid marks, smoke and splashes, TMUF's
race cameras (keys 1-3) or the host's camera, the countdown and the HUD
(`FVR_RACE_VIEW_HUD`). `FVR_RACE_VIEW_REWINDING` retraces the cameras when
showing an earlier moment; `FVR_RACE_VIEW_RESET` starts cameras and effects
afresh after a jump.

Over the race: a ghost car (`fvr_race_set_ghost` with poses every 10 ms, or
`fvr_race_hold_ghost` at one pose), a crowd of ghost cars
(`fvr_race_set_crowd`: runs of poses every `step_ms`, cars that follow them
from a start time, skins; see [crowds.md](crowds.md)), live crowds (`fvr_race_move_crowd`: one pose per car each frame),
simulations of more cars on the same track (`fvr_sim_*`), coloured triangles in the world or on
the screen (`fvr_race_set_triangles`), which HUD parts show (`fvr_race_set_hud_parts`), text and pictures over the frame
(`fvr_race_set_overlays`, `fvr_race_add_image`: TrackMania formatting codes in
the game's font, pictures sized as the game sizes them, placed, scaled and turned
as MediaTracker text and image blocks), MediaTracker scene effects
(`fvr_race_set_media_effects`: the game's bloom, colours, depth of field and light
trails turned on and set as its clip player does), routes drawn on the road
(`fvr_race_set_routes`: points per tick colored by motion, gates, rings;
live, best, faint or thin styles), holograms (`fvr_race_create_hologram_mesh`
+ `fvr_race_set_holograms`: shell, solid, panel, car or glow looks), and
picking from the last frame (`fvr_race_project`, `fvr_race_ray`,
`fvr_race_last_camera`). Overlays animate on the interface clock when the
view gives one (`FVR_RACE_VIEW_INTERFACE_TIME`), on wall time otherwise.
`fvr_replay_read` reads a `.Replay.Gbx`: track, driver, finish and its
controls on the race timeline, ready for `fvr_race_set_controls`.
`fvr_race_load_ghost` + `fvr_race_follow_ghost` drive the race's car from a
replay's recorded samples instead of the physics (replays without inputs
play too; `fvr_race_ghost_duration` gives its length); stepping must not be
mixed in.

It is in the race library, which carries the simulation; a host that only
renders links the render library and never loads it.

## Not yet

- More than one ghost; lights.

## Test

`foreverviewer-render-api-test --packs DIR [--game-data DIR] [--cache DIR]
[--width W] [--height H] [--frames N] [--dump DIR] ...`

- default: renders a one-block Stadium scene through `embed.h` and through
  the C API and compares the frames byte for byte (identical on lavapipe);
  `--atlas N`, `--shadow-scale S`, `--decoration` set its bake.
- `--host-image`: also renders into a `VkImage` made by the test on the
  context's device and checks the image holds the frame.
- `--shared`: renders into a shared ring, exports its handles, and checks
  that a slot the host holds is refused.
- `--provider`: the C API runs without `packs_directory`, every file
  served through `fvr_file_provider` callbacks.
- `--window`: draws into a window (GLFW) the module presents to.
- `--host-device`: the C API draws on a device the test creates from
  `fvr_vulkan_requirements_get`; frames must still match `embed.h`'s.
- `--map MAP`: loads a map through the C++ wrapper and draws it from behind
  the start.
- `--background`: bakes the scene's light map in the background (no cache),
  drawing until it is complete; the frames after must still match.
- `--skin PATH`: loads the scene with a car skin (frames then differ from
  `embed.h`'s on the car).
- `--race MAP`: drives the map with the same controls through `embed.h`'s
  race and through `render_race.h` and compares the frames.

Use `--cache ~/fvw-corpus/bakecache` and maps that are already baked.
`foreverviewer-render-api-c-check` compiles the headers as C99 with
`-Wall -Wextra -pedantic -Werror` and links from C.
