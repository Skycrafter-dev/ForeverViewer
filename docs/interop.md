# Host integration (interop)

How a host application shows ForeverViewer's frames without copying them
through the CPU. Code: `src/app/vk/interop.{h,cpp}` (shared images and
semaphores), `src/app/vk/device.h` (host devices), `vk::Context` (frame
semaphores), `tools/interop/gl_shared_frames.h` (OpenGL side, header only),
examples in `examples/interop/`.

This page describes the mechanisms with the internal C++ classes that the
examples in `examples/interop/` use. Hosts on the C interface
([render-api.md](render-api.md)) reach the same paths through:

| Path | C interface |
|---|---|
| share the host's `VkDevice` | `fvr_vulkan_requirements_get`, `fvr_context_desc.host_vulkan` |
| draw into a host `VkImage` | `fvr_target_wrap_vulkan` |
| semaphores on a frame | `fvr_submit` (binary, or timeline values) |
| OpenGL shared frames | `fvr_target_create_shared`, `fvr_target_export_shared`, `fvr_target_release_slot` |
| Direct3D 11 / 12 | `fvr_target_import_d3d` |
| CPU readback | `fvr_target_read_pixels` |

Frames keep GL's row order everywhere: row 0 is the bottom of the picture.
An OpenGL host samples them upright; a Vulkan, D3D or Qt host flips v (or
blits with a flipped source rectangle).

## Which path

| Host | Path | Copies | Sync |
|---|---|---|---|
| Vulkan, same process | share the `VkDevice` (`vk::HostDevice`) | none | queue order, or semaphores |
| Qt (QRhi, Vulkan backend) | share the `VkDevice`; QRhi imports it, `QRhiTexture::createFrom` | none | queue order |
| OpenGL | `vk::SharedFrames`: exported memory + binary semaphores, `GlSharedFrames` imports | none | GPU semaphores |
| Direct3D 11 / 12 | `vk::TimelineFrames`: host's shared textures + shared fence imported | none | GPU timeline (fence) |
| Anything else | `Renderer::ReadPixels` (CPU readback) | 2 | CPU wait |

## Vulkan hosts: sharing the device

The host makes the instance and device, enabling at least what
`vk::Requirements(physical, instanceApiVersion, swapchain)` lists: device
extensions plus a `VkPhysicalDeviceFeatures2` chain (`required->features2`,
pass it as `VkDeviceCreateInfo::pNext` with `pEnabledFeatures` null; add the
host's own feature bits to those structs rather than chaining duplicates).
Then:

```cpp
vk::DeviceOptions options;
options.host = vk::HostDevice{instance, physical, device, apiVersion, queueFamily, queueIndex};
vk::Device device(options);          // destroys nothing of the host's
vk::Context context(device, foreverviewer::Renderer::RecordingThreads());
vk::Gpu gpu(context);
```

The renderer submits to the host's queue. When the host submits to that
queue from other threads, it gives `HostDevice::lockQueue`/`unlockQueue`,
which the renderer holds around each submit and present.

Targets: the renderer draws into any `vk::Image`. A host image is wrapped
without taking ownership: `vk::Image(device, vkImage, desc, currentLayout)`
(`desc.usage` = the usage it was created with; it needs at least
COLOR_ATTACHMENT, TRANSFER_SRC and TRANSFER_DST). The wrapper tracks the
layout: after the renderer's frame, `Layout()` says where the image is; when
the host changes it, it tells the wrapper with `AssumeLayout`.

Ordering on one queue needs no semaphores: a barrier is ordered against all
earlier submissions. Either the host's first barrier on the image uses
`srcStageMask = ALL_COMMANDS` (examples/interop/vulkan_host.cpp), or the
renderer's frame ends with `image.Transition(gpu.Outside(), layout)` to the
layout the host reads in, whose barrier already covers the host's later
reads (examples/interop/qt/qt_rhi_host.cpp). On another queue or device,
use semaphores (below).

## Semaphores on a frame

`gpu.Vulkan().WaitOnNextSubmit(semaphore, stage, value)` makes the frame's
first submission wait (also a mid-frame flush), `SignalAtFrameEnd(semaphore,
value)` signals when `EndFrame` submits. `value` is a timeline value, 0 for a
binary semaphore. Call both between `BeginFrame` and `EndFrame`.

## OpenGL hosts: shared frames

`vk::SharedFrames ring(gpu, slots, width, height)` makes `slots` images on
exportable dedicated memory (opaque fd on Linux, NT handle on Windows) and
two binary semaphores per slot: `ready` (the renderer signals) and
`released` (the host signals). The GL side (`GlSharedFrames`) imports them
once through GL_EXT_memory_object(_fd|_win32) and GL_EXT_semaphore(_fd|_win32);
it needs a GL 4.5 context on the same GPU (`SameDevice` compares the UUIDs).

```cpp
gpu.BeginFrame();
vk::Image &target = ring.Begin();       // GPU waits for the host's release
renderer->RenderRace(frame, {&target, width, height});
std::uint32_t slot = ring.End();        // release to the host, signal ready
gpu.EndFrame();
GLuint texture = gl.Acquire(slot);      // glWaitSemaphoreEXT
... draw with texture ...
gl.Release(slot);                       // glSignalSemaphoreEXT + glFlush
ring.Released(slot);
```

Each `ready` must be waited on by GL once per frame drawn, and each slot
released before the renderer draws it again (two or three slots let the
renderer draw the next frame while GL shows the last). The images go to GL
in SHADER_READ_ONLY layout (`GL_LAYOUT_SHADER_READ_ONLY_EXT`) with a
queue-family release to `VK_QUEUE_FAMILY_EXTERNAL`, and come back the same
way. On resize, make a new ring after both sides finished with the old one.

GL hosts on NVIDIA: create the renderer's device (or any `VkDevice`, kept
alive) before the GL context that imports the frames. With NVIDIA's driver
615.71.09 (Linux, EGL), a GL context created while no `VkDevice` exists in
the process never delivers its `glSignalSemaphoreEXT` to Vulkan: the first
reuse of a slot waits on its `released` forever. A `VkInstance` alone is
not enough. Mesa (radeonsi with RADV, Mesa 26.2) works in either order
(`foreverviewer-interop-gl-benchmark --gl-first`).

## Direct3D 11 / 12 hosts

The host makes shareable textures (D3D11: `MISC_SHARED | MISC_SHARED_NTHANDLE`;
D3D12: committed resources on `HEAP_FLAG_SHARED`) and one shared fence
(D3D11.4 `ID3D11Fence` or `ID3D12Fence`), and hands their NT handles over:
`vk::SharedImage(device, w, h, format, ExternalHandle::D3D11Texture or
D3D12Resource, handle, -1)` and `vk::SharedSemaphore(device,
ExternalHandle::D3D12Fence, handle, -1)` (a timeline semaphore). The device
must be the same adapter: compare `DeviceCapabilities::deviceLuid` with the
DXGI adapter's LUID. `vk::TimelineFrames` orders the frames on the fence:

```cpp
gpu.BeginFrame();
vk::Image &target = frames.Begin(slot, hostReleasedValue);  // 0: no wait
renderer->RenderRace(frame, {&target, w, h});
frames.End(readyValue);
gpu.EndFrame();
context->Wait(fence, readyValue);  ... draw ...  context->Signal(fence, next);
```

Images are handed over in GENERAL layout. Examples:
`examples/interop/d3d11_host.cpp`, `examples/interop/d3d12_host.cpp`
(Windows builds only).

## Qt hosts

QRhi (Vulkan backend) imports the shared device: make the device with
`vk::Requirements` plus `QRhiVulkanInitParams::preferredExtensionsForImportedDevice()`,
pass it to `QRhi::create` as `QRhiVulkanNativeHandles`, and wrap the
renderer's image with `QRhiTexture::createFrom`. Include the ForeverViewer
headers before Qt's (Qt includes vulkan.h with `VK_NO_PROTOTYPES`).

Qt adds `-mno-direct-extern-access` to the code that uses it. Linked against
the Release-IPO (LTO) static libraries, such a host fails while loading a
race (a misleading "no device" error, or a stack-smashing abort); build the
libraries with `-DFOREVERVALIDATOR_ENABLE_RELEASE_IPO=OFF` for Qt hosts.

## Examples and measurements

- `foreverviewer-example-glfw-gl-host`: GLFW window, GL 4.5, shared frames.
- `foreverviewer-example-vulkan-host`: the host's own device and swapchain;
  `--headless OUT.ppm` without a window.
- `foreverviewer-example-qt-rhi`: Qt 6.6+ QRhi on the shared device;
  `--offscreen OUT.png` without a window (built when Qt6 Gui and
  ShaderTools are found).
- `foreverviewer-example-d3d11-host`, `foreverviewer-example-d3d12-host`:
  Windows.
- `foreverviewer-interop-gl-benchmark`: a headless EGL host on the renderer's
  GPU measuring, per mode (renderer alone, shared, Vulkan readback, embed
  ReadPixels), frames per second, the host's CPU time per frame and the
  latency to the frame being in the host's back buffer; it ends by checking
  that a shared frame reads in GL byte for byte as Vulkan wrote it.

Measured on the RTX 5060 (tmuf-2787, 1920x1080, headless EGL host blitting
each frame into its back buffer, 3 s per mode):

| mode | fps | host CPU ms/frame | latency ms |
|---|---|---|---|
| renderer alone | 290-353 | - | 4.2-6.6 |
| shared frames (zero copy) | 310-343 | 0.05 | 5.2-5.5 |
| Vulkan readback + glTextureSubImage2D | 143 | 2.8 | 8.2 |
| `Renderer::ReadPixels` + upload | 114 | 4.7 | 9.0 |

Latency runs from `BeginFrame` to the frame being in the host's back buffer
(each frame waited for). Shared frames read in GL byte for byte as Vulkan
wrote them, on NVIDIA and on AMD (RADV + radeonsi).
