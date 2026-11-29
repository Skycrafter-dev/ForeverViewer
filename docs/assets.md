# Game files (assets)

Everything the renderer reads from the game comes through an
`assets::Provider` (`include/foreverviewer/assets.h`). Nothing reads a
hard-coded path.

## Areas

| Area | What | On an install |
|---|---|---|
| `Packs` | `packlist.dat` and the encrypted `*.pak` | `<install>/Packs` |
| `GameData` | loose game files (vehicles, moods, interface, skins) | `<install>/GameData` |
| `User` | the player's folder: profile config, skins, mods | `Documents/<Nadeo.ini UserSubDir>` |
| `Downloads` | files tracks name with a download address | a folder by game path, and/or the game's `ProgramData/TrackMania/Cache` |

Paths are game paths (`Stadium\Media\Texture\Image\Road.dds`): `\` or `/`,
any letter case. User content (`ResolveUserContent`) is looked up in
`User`, then `GameData`, then `Downloads`, as the game does.

## Providers

- `FindInstall(dir)`: an install from its folder, its `Packs` or its
  `GameData`. Tells TMNF (Stadium only) from TMUF, finds the player's folder
  (Windows Documents, or any user of the Wine prefix the install is in) and
  the download cache. `FindDefaultInstall()` searches
  `$FOREVERVIEWER_GAME_DIR`, Program Files, `~/Games/*` and `~/.wine`
  prefixes, and Steam libraries.
- `OpenInstall(install)`: reads those folders. Lookups try the exact
  spelling first (one stat), then resolve each component ignoring case
  through cached directory listings.
- `MemoryProvider`: files a host supplies as bytes.
- `MountZip(zip, area, folder)`: a zip's files as files of an area.
- `Layer({a, b, ...})`: reads take the first layer that has the file.
- `WithTrackMod(files, environment, modPath)`: a track's mod (a zip whose
  `Image/` folder replaces `<Environment>\Media\Texture\Image\` and whose
  `Moods/` folder replaces `<Environment>\Media\Moods\`) mounted in front
  of `files`. Races and the viewer apply it from the track.

## Embedding

The C interface (`render.h`) takes the same sources in `fvr_context_desc`:
`packs_directory`, `game_data_directory`, `downloads_directory`, a host's
`fvr_file_provider` callbacks (`files`), and files added in memory with
`fvr_context_add_file` (see [library.md](library.md#game-files)).

`embed::Options`:

- `packDirectory`: the install (folder, `Packs` or `GameData`);
  `gameDataDirectory` overrides its GameData.
- `downloadDirectory`: a folder of downloaded track files by game path,
  read before the game's own cache.
- `assets`: a host's provider instead of all of the above.
- `cacheDirectory`: baked light maps and presentation histories.

`TrackInfo::modPath` and `TrackInfo::downloads` list what a track needs;
`tools/fetch_track_files.py OUT TRACK...` fetches a track's downloads into a
`downloadDirectory`. The standalone viewer takes `--pak-dir` and
`--downloads`, the race benchmark `--packs` and `--downloads`.

An install whose player never started the game has no display profile; the
renderer then uses the parity target's settings, which pin everything that
renders.

## Scene loose files and videos

The scene builder reads loose GameData files (vehicle particle images)
through `PhysicsSandboxOptions::readGameData`, which the embed API and the
viewer fill from the provider (with the track's mod). Videos (`.bik`)
stream from disk when the provider has a `LocalPath` for them, else they
decode from the provider's bytes.

## Not through the provider

- The engine's data drive (`NativeWorldResources`) is the install folder
  when the packs are on disk, else none. No corpus map reads loose files
  through it (traced), so a host-only provider loses nothing there today.
- The light-map cache and presentation histories are files under
  `cacheDirectory`.

## Known gaps in what tracks show

- Track files on hosts that no longer exist cannot be fetched (sign packs,
  mods and images of many 2007-2010 tracks, e.g. The Trump Card II, The
  Golden Scarlet, [PF] XpliciT's mod, OffShore's ship image). These tracks
  show the default textures there, as the game does today.
- Files a track names without a download address (the author's own skins
  and mods, e.g. the mods of Eye in the Sky, Frozen, Lunacy and The Golden
  Scarlet) exist only on their author's machine; they are not in the packs.
  The default textures show.
- MediaTracker images (intro and in-race clips) are fetched with the other
  track files but not drawn: clips are not rendered.
- OffShore's best replay drives under the Coast water around 3 s; the
  simulation puts the car there in every build, so it is a physics or
  replay matter, not a missing asset.
