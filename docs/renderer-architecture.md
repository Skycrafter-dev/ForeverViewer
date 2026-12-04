# Renderer architecture

The renderer (`src/app/viewer`) draws a TrackMania Forever scene with Vulkan.
`Renderer` (`renderer.h`) owns the GPU resources and the scene; its methods
are spread over one file per subsystem, and two methods drive everything:

- `Renderer::UploadScene` (`scene/scene_upload.cpp`) turns a
  `PhysicsSandboxRenderScene` into GPU meshes, textures, programs and light
  maps.
- `Renderer::Draw` (`renderer.cpp`) draws one frame of that scene for a
  camera and a simulation state.

`renderer_internals.h` makes Renderer's nested types complete; every file
that implements Renderer methods includes it.

Renderer's state is grouped by what owns it:

- Each GPU program and the uniform slots and bindings its draws set is one
  struct of `draw/programs.h` (`WorldProgram`, `SkyProgram`,
  `ShadowPrograms`, `PostProgram`...), held as `worldProgram_`,
  `skyProgram_` and so on.
- Each subsystem's state is a nested struct of Renderer: `shadow_`,
  `vehicleParticle_`, `lightFromMap_`, `hud_`, `water_`, `vdep_`,
  `deferred_`, `resident_`, `materials_` (per material tables, with
  `TexturesOf` for a material's textures), `mood_` (the mood's lighting),
  `options_` (the display settings from the system config), `geometry_`,
  `lists_` (the classified scene lists), `targets_` (the frame's render
  targets), `clock_` (the race and presentation clocks), `host_` (window
  or headless target) and others beside them in `renderer.h`.

## A frame

`Draw` builds the frame's state, then runs the stages in order (each name is
also the stage's mark in the draw profile, `FOREVERVIEWER_DRAW_PROFILE`):

| Stage | Where | What |
| --- | --- | --- |
| mip-select | `frame/mip_selection.cpp` | levels of detail of the scene's mip selectors |
| instance-transforms | `frame/instance_poses.*`, `vehicle/vehicle_frame.cpp` | instance and vehicle poses |
| lightfrommap-setup | `vehicle/light_from_map_camera.cpp` | the vehicle's light-from-map camera |
| shadow-setup | `shadows/shadow_cascades.cpp` | the directional shadow cascades (`ShadowCascades`) |
| off-scene | `passes/off_scene.cpp` | light from map, particle presentations, shadow cascades and vehicle shadow maps, recorded on a side thread (`OffSceneRun`) |
| hemisphere | `vehicle/vehicle_hemisphere.cpp`, `draw/world_frame_uniforms.cpp` | the vehicle's hemisphere specular and the world program's frame values |
| classify-instances | `draw/instance_classification.cpp`, `clouds/` | the frame's draw lists, cloud culling and light occlusion |
| vdep+water-setup | `water/vdep_capture.cpp` | the VDep depth capture |
| water-captures | `water/water_captures.cpp`, `renderer_water_capture.cpp` | the water reflection and refraction captures |
| background+opaque | `passes/main_pass.cpp` (`DrawOpaqueWorld`) | background, deferred occlusion, occluders, the main opaque window |
| vehicle-shadows … transparent+additive | `passes/main_pass.cpp` (`DrawQueuesAndTranslucents`) | vehicle shadows, the main queue, vehicles, clouds, transparent and additive lists |
| flares | `renderer_flares.cpp` | vehicle and directional flares |
| particles+fog | `passes/particles_fog.cpp` | particles, vehicle marks, fog |
| scenefx | `post/scene_fx.cpp` | depth of field, bloom, Colors |
| composite+hud | `post/composite.cpp`, `hud/race_hud.cpp` | the final composite, race overlays and HUD |

### Frame state

- `FrameContext` (`frame/frame_context.h`) is what every stage reads: the
  camera (`FrameCamera`), the vehicle camera, times, poses, mip selection,
  visibility, the vehicle, lights, fog, the frame's scheduler and its
  instance recording. Its `pass` (`PassState`) and `fog` change while
  passes draw (a water capture sets its own).
- `InstanceRecording` (`draw/instance_recording.h`) records instance
  windows on the draw workers through world packets (`world_packets.h`):
  `DrawInstancesAfter` and `DrawInstances` (`draw/instance_recorder.cpp`).
- `MainViewCulling` (`frame/main_view_culling.h`) holds the main view's
  branch, plane and geometry tests.
- The pass-specific frames (`ResidentWindowFrame`, `WaterCaptureFrame`,
  `VehicleShadowsFrame`, `TransparentFrame`, `FlareFrame`, `OffSceneFrame`)
  add what their pass needs to the `FrameContext`.

### Drawing an instance

`DrawInstance` (`draw/instance_draw.cpp`) sets an instance's material
program, textures and dynamic values and draws its mesh. Its local lights
are `SetInstanceLights`, its samplers `SetInstanceSamplers`; the texture
units it binds are a `TextureUnitBindings` (`draw/texture_unit_bindings.h`).
Instances draw in windows: `DrawInstancesAfter` cuts a list into chunks the
draw workers record, replaying each instance's captured packet with this
frame's values where it can.

The main opaque list draws from resident windows
(`renderer_resident_window.cpp`): recorded once, drawn each frame with GPU
visibility tests. `DrawResidentWindow` runs its steps over a
`ResidentWindowRun` (`renderer_resident_window.h`: what the window draws and
what its steps share): start, reset recordings, check verification, record
ranges, verify, prepare range commands, draw bundles, draw ranges, profile.

## Scene upload

`UploadScene` runs its stages over a `SceneUpload` (`scene/scene_upload.h`),
which carries the request and what the stages share:

1. `LoadSceneConfigMoodAndSky`, `LoadSceneEnvironmentAndHud`
   (`scene/mood_upload.cpp`): SystemConfig, mood, weather, sky, lights,
   environment cubes, HUD textures.
2. `UploadSceneMeshes` (`scene/scene_upload.cpp`): the shared vertex and
   index buffers.
3. `UploadSceneMaterials` (`scene/material_upload.cpp`): each material
   (`UploadMaterial`) over a `MaterialUpload`, its textures through
   `scene/material_textures.cpp`.
4. `UploadSceneLightMap` (`scene/lightmap_upload.cpp`): the installed light
   map, else one baked by the standalone baker (`standalone_lightmap_baker.cpp`
   and `lightmap/`). `BakeStandaloneLightMap` runs its stages over a
   `BakeRun`: cull the VPacker scene, bound the shadow volume, build the
   casters, raster the receivers, prepare the light samples and local
   lights, trace the texels (on the GPU through `LightMapBakePasses`).
5. Texture filtering, static light interactions, vertex prelight
   (`scene/prelight.cpp`) and pipeline prewarm.

## Shaders

The GLSL programs are files in `shaders/`, embedded at build time (the
`fv_embedded_shaders` list in `CMakeLists.txt`, one generated header each).
`world.vert`/`world.frag` draw the world, vehicles and clouds; the others
are single-purpose passes. `world.frag` lists its pieces
(`shaders/world/*.glsl`, by material family) as `#pragma fv_include` lines
that the embedding replaces by their text. Programs are built in
`draw/programs.cpp`.

## Making changes

- A new pass: a Renderer method in the directory of its subsystem, reading
  the `FrameContext`, called from `Draw` (or from the stage it belongs to)
  between the profile marks.
- A new per-frame value: a field of `FrameContext`, set where `Draw` builds
  it.
- A new uploaded resource: a step of `UploadScene` reading and extending
  `SceneUpload`.
- Diagnostics are environment switches (`FOREVERVIEWER_*`) read once
  (`CACHED_GETENV`, `RenderDiagnostics`); scene diagnostics are in
  `scene/scene_diagnostics.cpp`.

Every change to the renderer can be checked frame by frame: the module
probe renders a map at a time and writes its frame
(`forevertas-render-module-probe`, see `module-tests.md`). A change to the
baker can be checked by baking a map into an empty light-map cache and
comparing the entry with the one made before.
