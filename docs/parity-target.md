# Parity target

Every native comparison and every fidelity fix measures FV against this
target.

ForeverViewer matches TrackMania United Forever **at its highest settings**,
with two deliberate exceptions:

- **Shader quality: highest** (`PC3 High`, native ShaderQuality 4, which
  `CHmsViewport::ApplySystemConfig` maps to device kind 3 / PC3_Quality 3).
  FV renders the PC3 programs. The PC2 path (ShaderQuality 2) is not a
  target.
- **Every other rendering setting: its highest value** (textures, shadows,
  anisotropic filtering, water, vehicle and particle quality, post effects
  other than those below), as the native system config defines them.
- **No anti-aliasing**, intentionally. Native references are captured with
  anti-aliasing off, and FV does not add multisampling to match the game.
- **No motion blur**, intentionally. Native references are captured with
  motion blur off, and FV does not implement it.
- **Light maps FV computes itself stay at 2048**, not
  the native maximum 8192. Campaign tracks use TMUF's own installed light-map
  caches at whatever size they were stored. Other tracks are baked by FV's
  CPU producer on first load and then cached; measured first-load bakes on a
  12-thread machine are about 12 s (Day/Sunrise) and about 2 min
  (Sunset/Night) at 2048, against 1.5 and 30 min at 8192. The producer itself
  follows the native algorithm at every size; only the atlas size differs.

Native reference captures pin a system config with exactly these values
(through the oracle's staged system config, which restores the player's own
config afterwards), so the frames FV is compared with show what FV is meant to
produce.
