// The renderer's game files, on the page's main thread (web_files.cpp asks
// through fvw_store_ask). Paths match ignoring case, with '\' and '/' alike.
//
//   fvwStore.read(area, path)  -> Promise<Uint8Array | null>
//   fvwStore.list(area, dir)   -> Promise<[[path, size], ...]>
//   fvwStore.stat(area, path)  -> Promise<size or -1>
//
//   fvwStore.link(path, url)   -> Promise<bool>: a file a map links by URL,
//                                 fetched into the downloads (linkRelay)
//
// Areas: 0 Packs, 1 GameData, 2 the player's folder, 3 downloads (render.h).
// Two stores: the player's own files kept in the browser (OPFS, imported
// once from their game folder), and a folder served over HTTP (tests).

const AREA_NAMES = ["Packs", "GameData", "User", "Downloads"];
const normalize = (path) => path.replace(/\\/g, "/").replace(/^\/+/, "").toLowerCase();

// Small files read lately, kept for the renderer's repeated reads during a
// load (the map's scene and its upload read the same textures); emptied once
// reads stop, as everything read is in the renderer's memory by then.
class FileCache {
  constructor(limit, largest, idleMs) {
    this.limit = limit;
    this.largest = largest;
    this.idleMs = idleMs;
    this.bytes = 0;
    this.entries = new Map();
    this.timer = 0;
  }
  touch() {
    clearTimeout(this.timer);
    this.timer = setTimeout(() => {
      this.entries.clear();
      this.bytes = 0;
    }, this.idleMs);
  }
  get(key) {
    const hit = this.entries.get(key);
    if (hit) {
      this.entries.delete(key);
      this.entries.set(key, hit);
      this.touch();
    }
    return hit;
  }
  put(key, data) {
    if (data.length > this.largest) return;
    this.entries.set(key, data);
    this.bytes += data.length;
    for (const [oldest, value] of this.entries) {
      if (this.bytes <= this.limit) break;
      this.entries.delete(oldest);
      this.bytes -= value.length;
    }
    this.touch();
  }
}

class ManifestStore {
  constructor(manifest) {
    // areas[i].files: lowercase path -> [stored path, size]
    this.manifest = manifest;
    this.cache = new FileCache(48 << 20, 8 << 20, 5000);
    // Files maps link by URL, fetched this visit: lowercase path -> bytes.
    this.linked = new Map();
    // Where they are fetched: this followed by the URL, encoded (the site's relay).
    this.linkRelay = null;
  }
  entry(area, path) {
    const a = this.manifest.areas[area];
    return a ? a.files[normalize(path)] : undefined;
  }
  async link(path, url) {
    const key = normalize(path);
    if (this.linked.has(key) || this.entry(3, path) || this.entry(2, path)) return true;
    if (!this.linkRelay || !/^https?:\/\//i.test(url)) return false;
    const response = await fetch(this.linkRelay + encodeURIComponent(url));
    if (!response.ok) return false;
    this.linked.set(key, new Uint8Array(await response.arrayBuffer()));
    return true;
  }
  async read(area, path) {
    if (area === 3 && this.linked.has(normalize(path))) return this.linked.get(normalize(path));
    const e = this.entry(area, path);
    if (!e) return null;
    const key = area + ":" + e[0];
    const cached = this.cache.get(key);
    if (cached) return cached;
    const data = await this.fetch(area, e[0]);
    if (data) this.cache.put(key, data);
    return data;
  }
  async list(area, directory) {
    const a = this.manifest.areas[area];
    const prefix = normalize(directory);
    const under = prefix === "" ? "" : prefix.endsWith("/") ? prefix : prefix + "/";
    const out = [];
    for (const [key, e] of Object.entries(a ? a.files : {})) {
      if (key.startsWith(under)) out.push([e[0], e[1]]);
    }
    if (area === 3) {
      for (const [key, bytes] of this.linked) if (key.startsWith(under)) out.push([key, bytes.length]);
    }
    return out;
  }
  async stat(area, path) {
    if (area === 3 && this.linked.has(normalize(path))) return this.linked.get(normalize(path)).length;
    const e = this.entry(area, path);
    return e ? e[1] : -1;
  }
}

// A folder served over HTTP with files.json (tests).
export class HttpStore extends ManifestStore {
  static async open(base = "", manifest = "files.json") {
    const response = await fetch(base + manifest);
    const store = new HttpStore(await response.json());
    store.base = base;
    return store;
  }
  async fetch(area, stored) {
    const url = this.base + this.manifest.areas[area].base + stored.split("/").map(encodeURIComponent).join("/");
    const response = await fetch(url);
    return response.ok ? new Uint8Array(await response.arrayBuffer()) : null;
  }
}

// The player's files in the browser's private storage (OPFS).
export class OpfsStore extends ManifestStore {
  static async open() {
    const root = await navigator.storage.getDirectory();
    const folder = await root.getDirectoryHandle("game-files", { create: true });
    let manifest = null;
    try {
      const file = await (await folder.getFileHandle("manifest.json")).getFile();
      manifest = JSON.parse(await file.text());
    } catch {
      manifest = null;
    }
    if (!manifest) return null;
    const store = new OpfsStore(manifest);
    store.folder = folder;
    return store;
  }
  async fetch(area, stored) {
    let directory = await this.folder.getDirectoryHandle(AREA_NAMES[area]);
    const parts = stored.split("/");
    for (const part of parts.slice(0, -1)) directory = await directory.getDirectoryHandle(part);
    const file = await (await directory.getFileHandle(parts[parts.length - 1])).getFile();
    return new Uint8Array(await file.arrayBuffer());
  }
  // What is stored: the game and its size.
  get summary() {
    return this.manifest.summary;
  }
}

// --- importing a game folder

// GameData folders the renderer never reads (editors, music, player content
// that varies) are left out.
const SKIPPED = new Set(["painter", "skins", "menumusics", "manialinks", "translations", "garage", "tracks",
                         "replays", "highlands", "profiles", "scores", "cache", "screenshots", "video"]);

// Files of a picked game folder (an installed TMNF or TMUF): those to keep,
// by area and path. `entries`: [{path: "TmNationsForever/Packs/Stadium.pak", file}],
// as a directory input or the directory picker give them.
export function selectGameFiles(entries) {
  // The install root: the folder holding Packs/packlist.dat.
  const packlist = entries.find((e) => /(^|\/)packs\/packlist\.dat$/i.test(e.path));
  if (!packlist) return null;
  const root = packlist.path.slice(0, packlist.path.length - "packs/packlist.dat".length);
  const out = [];
  let bytes = 0;
  for (const e of entries) {
    if (!e.path.toLowerCase().startsWith(root.toLowerCase())) continue;
    const relative = e.path.slice(root.length);
    const [top, ...rest] = relative.split("/");
    let area = -1;
    if (top.toLowerCase() === "packs") area = 0;
    else if (top.toLowerCase() === "gamedata") area = 1;
    if (area < 0 || rest.length === 0) continue;
    if (area === 1 && rest.length > 1 && SKIPPED.has(rest[0].toLowerCase())) continue;
    if (area === 0 && !/\.(pak|dat)$/i.test(relative)) continue;
    out.push({ area, path: rest.join("/"), file: e.file });
    bytes += e.file.size;
  }
  const game = entries.some((e) => /packs\/(alpine|bay|coast|island|rally|speed)\.pak$/i.test(e.path)) ? "TMUF" : "TMNF";
  return { files: out, bytes, game };
}

// Every file of a directory handle (the directory picker), recursively.
export async function filesOfDirectory(handle, prefix = handle.name + "/") {
  const out = [];
  for await (const [name, entry] of handle.entries()) {
    if (entry.kind === "file") out.push({ path: prefix + name, file: await entry.getFile() });
    else if (!SKIPPED.has(name.toLowerCase())) out.push(...(await filesOfDirectory(entry, prefix + name + "/")));
  }
  return out;
}

// Copies the selection into OPFS (replacing what was there); progress(done, total) in bytes.
export async function importGameFiles(selection, progress = () => {}) {
  const root = await navigator.storage.getDirectory();
  try {
    await root.removeEntry("game-files", { recursive: true });
  } catch {}
  const folder = await root.getDirectoryHandle("game-files", { create: true });
  const areas = AREA_NAMES.map((base) => ({ base: base + "/", files: {} }));
  let done = 0;
  for (const item of selection.files) {
    let directory = await folder.getDirectoryHandle(AREA_NAMES[item.area], { create: true });
    const parts = item.path.split("/");
    for (const part of parts.slice(0, -1)) directory = await directory.getDirectoryHandle(part, { create: true });
    const handle = await directory.getFileHandle(parts[parts.length - 1], { create: true });
    const writable = await handle.createWritable();
    await item.file.stream().pipeTo(writable);
    areas[item.area].files[normalize(item.path)] = [item.path, item.file.size];
    done += item.file.size;
    progress(done, selection.bytes);
  }
  const manifest = { areas, summary: { game: selection.game, bytes: selection.bytes, files: selection.files.length,
                                       imported: new Date().toISOString() } };
  const writable = await (await folder.getFileHandle("manifest.json", { create: true })).createWritable();
  await writable.write(JSON.stringify(manifest));
  await writable.close();
  return manifest.summary;
}

export async function forgetGameFiles() {
  const root = await navigator.storage.getDirectory();
  try {
    await root.removeEntry("game-files", { recursive: true });
  } catch {}
}
