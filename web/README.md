# ForeverViewer for the browser

The viewer compiled to WebAssembly, drawing with WebGPU. The engine and the
renderer are the same sources as the native build; this folder only adds:

- `vk/`: a Vulkan subset implemented on WebGPU (the renderer's `src/app/vk`
  layer compiles unchanged on top of it). SPIR-V programs are rewritten for
  WebGPU's limits and translated to WGSL with Tint (`vk/spirv_web.cpp`).
- `viewer/`: the page side (`viewer.cpp`, `viewer.js`, `store.js`): game files
  read from the visitor's own install kept in the browser (OPFS), replay
  playback, cameras, shader and pipeline caches.
- `platform/`, `compat/`: the few platform pieces that differ on the web.
- `tools/`: probes and converters used to check the web build against the
  native one (`fv-scene-probe`, `fv-webgpu-smoke`, `fv-spirv-to-wgsl`).

## Dependencies

- Emscripten (emsdk).
- A Dawn checkout (`FV_DAWN_DIR`): its `emdawnwebgpu` port provides the
  WebGPU bindings.
- Tint and SPIRV-Tools built for WebAssembly from that checkout
  (`FV_TINT_BUILD_DIR`, `FV_SPIRV_TOOLS_BUILD_DIR`).
- libcrypto (OpenSSL) built for WebAssembly with `-pthread` (`FV_WEB_DEPS`:
  a prefix with `lib/libcrypto.a` and `include/openssl`), and GLM headers
  (`FV_GLM_INCLUDE_DIR`).

## Build

```sh
source <emsdk>/emsdk_env.sh
cmake -S web -B build-web -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=<emsdk>/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake \
  -DFV_DAWN_DIR=<dawn> -DFV_TINT_BUILD_DIR=<tint-wasm-build> \
  -DFV_SPIRV_TOOLS_BUILD_DIR=<tint-wasm-build>/spirv-tools \
  -DFV_WEB_DEPS=<prefix> -DFV_GLM_INCLUDE_DIR=<prefix>/include
ninja -C build-web fv-viewer
```

`fv-viewer.js` and `fv-viewer.wasm` go next to the files of `viewer/`. The
page needs cross-origin isolation (threads use shared memory): serve it with
`Cross-Origin-Opener-Policy: same-origin` and
`Cross-Origin-Embedder-Policy: require-corp`, over HTTPS or localhost.

Configured without Emscripten, the same project builds the native versions of
the tools, so the two builds can be compared on the same inputs.
