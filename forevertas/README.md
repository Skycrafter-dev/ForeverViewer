# ForeverTAS render module

ForeverTAS's "In-game" render mode: a shared library with a C interface
(`render_module_api.h`, the same file as ForeverTAS's
`src/viewer/render_module_api.h`) that ForeverTAS release builds ship next
to the executable. Built with `-DFOREVERVIEWER_BUILD_FOREVERTAS_MODULE=ON`
(OpenH264 and minimp4 for video export, found through `CMAKE_PREFIX_PATH`).

Version 3 (this tree) is built on ForeverViewer's C interface:
`render.h` (a context on the device ForeverTAS's OpenGL runs on, picked by
the context's GL_DEVICE_UUID_EXT / GL_DRIVER_UUID_EXT in
`ftrm_select_device`; a shared-frame target) and `render_race.h` (the race,
simulated from the selected run's controls and drawn as the game shows it:
its car and effects, no HUD, ForeverTAS's camera). Frames reach ForeverTAS's
OpenGL context without copies through the CPU: a ring of exported images
with ready/released semaphores, which ForeverTAS imports with
GL_EXT_memory_object and GL_EXT_semaphore.

The car's skin (optional calls): `ftrm_set_vehicle_skin` takes a skin zip
by game path or on disk (kept for maps prepared later);
`ftrm_profile_vehicle_skin` gives the player's profile choice and
`ftrm_vehicle_skins` the installed skins of a car, once a map is prepared.
Without a skin the car shows its own material.

`forevertas-render-module-probe` loads the module as ForeverTAS does:
`frame` draws frames into a headless OpenGL 4.5 host (EGL) and writes the
last one as the host sees it; `video` exports a video.

- Nothing is pushed anywhere; the remotes have push disabled.
- Releases build it with `forevertas/build-module.sh linux|windows`.
