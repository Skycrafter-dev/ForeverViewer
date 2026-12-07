// The replay viewer for a page: starts ForeverViewer (WebAssembly + WebGPU)
// on a canvas and gives the page plain calls. The page supplies the game
// files (a store from store.js) and gets events back:
//   {type: "ready" | "status" | "loaded" | "frame" | "ended" | "error", ...}
import createViewer from "./fv-viewer.js";

// The renderer's GPU caches (compiled programs, shader translations, the
// pipelines made, light maps) live in /fvw-cache in its memory file system;
// the page keeps them in the browser between visits, one folder per viewer
// build (other builds' folders go). A build may ship a first set
// (caches.bin.gz) for visitors who have none yet.
const CACHE_DIR = "/fvw-cache";

async function cacheFolder(base) {
  try {
    const root = await navigator.storage.getDirectory();
    await root.removeEntry("viewer-shaders", { recursive: true }).catch(() => {});
    const folders = await root.getDirectoryHandle("viewer-cache", { create: true });
    const name = (base || "local").replace(/[^a-z0-9]+/gi, "_");
    for await (const [other] of folders.entries()) {
      if (other !== name) await folders.removeEntry(other, { recursive: true }).catch(() => {});
    }
    return await folders.getDirectoryHandle(name, { create: true });
  } catch {
    return null;
  }
}

// caches.bin: files, each as a 32-bit length (little-endian) and UTF-8 name,
// then a 32-bit length and the bytes.
function* unpackCaches(bytes) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const text = new TextDecoder();
  let at = 0;
  while (at + 4 <= bytes.length) {
    const nameLength = view.getUint32(at, true);
    const name = text.decode(bytes.subarray(at + 4, at + 4 + nameLength));
    at += 4 + nameLength;
    const size = view.getUint32(at, true);
    yield [name, bytes.subarray(at + 4, at + 4 + size)];
    at += 4 + size;
  }
}

export function packCaches(files) {
  const text = new TextEncoder();
  const parts = [];
  for (const [name, data] of files) {
    const encoded = text.encode(name);
    const head = new Uint8Array(4 + encoded.length + 4);
    const view = new DataView(head.buffer);
    view.setUint32(0, encoded.length, true);
    head.set(encoded, 4);
    view.setUint32(4 + encoded.length, data.length, true);
    parts.push(head, data);
  }
  const out = new Uint8Array(parts.reduce((sum, part) => sum + part.length, 0));
  let at = 0;
  for (const part of parts) {
    out.set(part, at);
    at += part.length;
  }
  return out;
}

function writeCacheFile(module, name, data) {
  const path = CACHE_DIR + "/" + name;
  module.FS.mkdirTree(path.slice(0, path.lastIndexOf("/")));
  module.FS.writeFile(path, data);
}

// Fills /fvw-cache: the kept folder, or the build's shipped set.
async function loadCaches(module, folder, base) {
  module.FS.mkdirTree(CACHE_DIR);
  const kept = new Map();
  if (folder) {
    for await (const [name, handle] of folder.entries()) {
      if (handle.kind !== "file") continue;
      try {
        const data = new Uint8Array(await (await handle.getFile()).arrayBuffer());
        writeCacheFile(module, name.replaceAll("~", "/"), data);
        kept.set(name.replaceAll("~", "/"), data.length);
      } catch {}
    }
  }
  if (kept.size === 0) {
    try {
      // Shipped gzipped (13 MB as 3 MB).
      const response = await fetch(base + "caches.bin.gz");
      if (response.ok && response.body) {
        const unpacked = response.body.pipeThrough(new DecompressionStream("gzip"));
        for (const [name, data] of unpackCaches(new Uint8Array(await new Response(unpacked).arrayBuffer()))) {
          writeCacheFile(module, name, data);
        }
      }
    } catch {}
  }
  return kept;
}

// The files of /fvw-cache (in folders too, named by their path in it), but
// for those being written.
export function cacheFiles(module, folder = "") {
  const out = [];
  for (const name of module.FS.readdir(CACHE_DIR + folder)) {
    if (name === "." || name === ".." || name.endsWith(".tmp")) continue;
    const path = CACHE_DIR + folder + "/" + name;
    if (module.FS.isDir(module.FS.stat(path).mode)) {
      out.push(...cacheFiles(module, folder + "/" + name));
    } else {
      out.push([(folder + "/" + name).slice(1), module.FS.readFile(path)]);
    }
  }
  return out;
}

export async function startViewer({ canvas, store, onEvent = () => {}, base = "", env = globalThis.fvwEnv || {} }) {
  globalThis.fvwStore = store;
  if (!canvas.id) canvas.id = "fvw-canvas-" + Math.random().toString(36).slice(2);
  let ready;
  const started = new Promise((resolve, reject) => (ready = { resolve, reject }));
  const module = await createViewer({
    locateFile: (path) => base + path,
    preRun: [(m) => Object.assign(m.ENV, env)],
    print: (text) => console.log(text),
    printErr: (text) => console.warn(text),
  });
  const folder = await cacheFolder(base);
  const kept = await loadCaches(module, folder, base);
  // Writes the files that changed since loaded or last kept (one save at a time).
  let keeping = Promise.resolve();
  const keep = () => {
    if (!folder) return;
    keeping = keeping.then(async () => {
      for (const [name, data] of cacheFiles(module)) {
        if (kept.get(name) === data.length) continue;
        const writable = await (await folder.getFileHandle(name.replaceAll("/", "~"), { create: true })).createWritable();
        await writable.write(data);
        await writable.close();
        kept.set(name, data.length);
      }
    }).catch(() => {});
  };
  module.onViewer = (event) => {
    if (event.type === "caches") {
      // Never thrown into the viewer's calls (it would stop them).
      try {
        if (globalThis.fvwDebugCaches) console.log("CACHES " + JSON.stringify(cacheFiles(module).map(([n, d]) => [n, d.length])));
        keep();
      } catch (error) {
        console.warn("caches: " + error);
      }
      return;
    }
    if (event.type === "ready") ready.resolve();
    if (event.type === "error" && !viewer.loaded) ready.reject(new Error(event.message + (event.detail ? ": " + event.detail : "")));
    onEvent(event);
  };
  module.ccall("fvw_start", null, ["string"], ["#" + canvas.id]);
  await started;

  const withBytes = (bytes, call) => {
    if (!bytes) return call(0, 0);
    const at = module._malloc(bytes.length);
    module.HEAPU8.set(bytes, at);
    try {
      call(at, bytes.length);
    } finally {
      module._free(at);
    }
  };

  // Drawing size: the canvas's on-screen size in device pixels.
  const resize = () => {
    const scale = Math.min(window.devicePixelRatio || 1, 2);
    const width = Math.max(16, Math.round(canvas.clientWidth * scale));
    const height = Math.max(16, Math.round(canvas.clientHeight * scale));
    if (canvas.width !== width || canvas.height !== height) {
      canvas.width = width;
      canvas.height = height;
    }
    module._fvw_resize(width, height);
  };
  const observer = new ResizeObserver(resize);
  observer.observe(canvas);
  resize();

  let running = true;
  const loop = (now) => {
    if (!running) return;
    module._fvw_frame(now);
    requestAnimationFrame(loop);
  };
  requestAnimationFrame(loop);

  const viewer = {
    loaded: false,
    // A replay's bytes (or a map's, replay false), with other replays of
    // the map: the first shown as the ghost car, each as the line it drove.
    open(bytes, { replay = true, others = [] } = {}) {
      let packed = null;
      if (others.length) {
        packed = new Uint8Array(others.reduce((sum, other) => sum + 4 + other.length, 0));
        const view = new DataView(packed.buffer);
        let at = 0;
        for (const other of others) {
          view.setUint32(at, other.length, true);
          packed.set(other, at + 4);
          at += 4 + other.length;
        }
      }
      withBytes(bytes, (at, size) => withBytes(packed, (othersAt, othersSize) => module._fvw_open(at, size, replay ? 1 : 0, othersAt, othersSize)));
      viewer.loaded = true;
    },
    play(playing = true) { module._fvw_play(playing ? 1 : 0); },
    seek(ms) { module._fvw_seek(ms); },
    speed(rate) { module._fvw_speed(rate); },
    // 1-3: the game's cameras; 4: free; 5: orbit around the car.
    camera(mode) { module._fvw_camera(mode); },
    freeCamera(position, target, fov = 60) {
      module._fvw_free_camera(position[0], position[1], position[2], target[0], target[1], target[2], fov);
    },
    orbit(yaw, pitch, distance) { module._fvw_orbit(yaw, pitch, distance); },
    hud(shown) { module._fvw_hud(shown ? 1 : 0); },
    // The GPU caches as caches.bin holds them (to ship with a build).
    caches() { return packCaches(cacheFiles(module)); },
    // The WebAssembly memory's size, in bytes.
    heapBytes() { return module.HEAPU8.length; },
    // Host-visible GPU memory the driver copies (MB): [now, peak].
    heapInUse() { return module._fvw_heap_in_use(); },
    hostMemory() { return [module._fvw_host_memory(0), module._fvw_host_memory(1)]; },
    // Waits for the cache files being kept; their names and sizes.
    async kept() {
      await keeping;
      return [...kept];
    },
    stop() {
      running = false;
      observer.disconnect();
    },
  };
  return viewer;
}
