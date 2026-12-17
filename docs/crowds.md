# Crowds

A crowd is many ghost cars on one race, each following a run of poses. The
renderer draws them on the GPU: hundreds of thousands of cars in real time
on a current card, a million in a benchmark.

## API

`include/foreverviewer/embed.h`:

```cpp
// Runs: the poses of each run every stepMs from its start.
std::vector<std::vector<embed::GhostPose>> poses = ...;
embed::CrowdRuns runs = embed::PackCrowdRuns(poses, 100);
embed::WriteCrowdRuns("crowd.fvcp", runs);            // or ReadCrowdRuns

// Cars: the run each follows, the race time its run starts at, its skin
// (0: the car's Default.zip; k: skins[k - 1]).
std::vector<std::string> skins = {"Skins\\Vehicles\\StadiumCar\\FRA.zip", "my-skin.zip"};
std::vector<embed::CrowdCar> cars;
for (std::uint32_t i = 0; i < 100000; ++i)
    cars.push_back({i % runs.runs, -static_cast<std::int32_t>(i % 117) * 100, i % 3});
std::string error;
if (!renderer.SetRaceCrowd(std::move(runs), std::move(cars), skins, &error)) ...;
renderer.SetRaceCrowd({}, {});                        // removes it
embed::CrowdOptions options;                          // fidelity against cost
options.shadows = false;                              // its cars cast no shadows
renderer.SetRaceCrowdOptions(options);
```

A skin is a skin zip as `SetVehicleSkin` takes one: a game path (the
player's folder or the downloads) or a zip on the local disk; its car image
is its `Diffuse.dds`. `SetGhostSkin` skins the ghost car the same way. Skin
0 is the car's `Default.zip` (`Skins\Vehicles\<car>\Default.zip` in the
game's data), which TMUF dresses a ghost in when it names no skin (the
car's own image where the installation has none).

A car's pose at race time `t` is its run's pose at `t - startMs` (clamped
to the run: before its start a car waits at its first pose, after its end
at its last). A negative start puts the car that far along its run when the
race starts. Cars sharing a run, a start and a skin draw as one car.

`SetRaceCrowd` refuses runs that are not well formed (`ValidCrowdRuns`),
cars whose run or skin is not one of them and skins it cannot read, and
leaves the crowd as it was.

`CrowdOptions` (for whatever crowd is set) trades the crowd's fidelity for
its cost; by default everything is as the game draws its ghosts:

| option | off |
|---|---|
| `shadows` | the cars cast no shadows (the crowd's largest cost, see Drawing) |
| `ownReflections` | every car takes the local car's hemisphere specular (no crowd texture: up to 256 MB saved) |
| `ownLightFromMap` | every car takes the local car's light from the map (up to 768 MB and the captures saved) |
| `flares` | no lens flares |
| `glass` | no glass |
| `wheels` | the wheels stay at rest (the car is made again) |
| `rays` | the raster finds the visible cars even where the device has ray queries (the car is made again) |

`detailPixels` (0.5) is how far, in pixels, a level of detail's measured
deviation may project where it stands in for the car (shadow casters: in
their cascade's texels); more is faster and coarser.

## Packed runs

`CrowdRuns` holds the runs as the GPU reads them (`.fvcp` files hold the
same). A sample is 16 bytes:

| word | bits |
|---|---|
| 0 | x (21 bits), the largest rotation component's index (2), the first small component's low 9 bits |
| 1 | y (21), the first small component's high 11 bits |
| 2 | z (21), the second small component's low 11 bits |
| 3 | the second small component's high 9 bits, the third small component (20), the brake input (3) |

A position axis is `origin + n * scale`; `PackCrowdRuns` fits the frame to
the runs' poses (about half a millimetre for a track a kilometre across).
The rotation is a unit quaternion stored as its three smallest components
(each scaled from [-1/sqrt 2, 1/sqrt 2] to 20 bits), the largest made
positive and recomputed when read. The brake input is in sevenths of
full braking (`GhostPose::brake`); between samples it is blended, as a
ghost's.

`words` holds the first run's samples (the base), then the run table (per
run: its first own sample, and the word where its own samples start), then
each run's own samples. A run's samples before its first own sample are the
base's: runs that share the base's start (runs made from one replay) store
only where they differ. Between samples a position follows a Catmull-Rom
curve through the samples around it and a rotation is blended.

A file: `"FVCP"`, version 1, runs, samples, step ms, table word (32-bit
words), origin xyz and scale (floats), the word count (64 bits), the words.

## Drawing

A crowd car is the ghost car: the visual of the vehicle quality setting,
drawn with the ghost car's own programs (the game's), in each pass where
the ghost car draws (the depth pre-pass, the colour pass, the shadow
cascades), with every register its programs read made for each car where
it depends on the car's pose (its transforms, its lights, fog, clouds,
light map rows, texture coordinate generations, its underground state).
One car at a pose draws the pixels the ghost car draws at that pose (to
the last bits of a few pixels on NVIDIA, the same on RADV).

Per frame:

1. Every car is posed from its run, and its underground state kept (as the
   ghost car's: the map's underground zones under and over it), which
   picks its open-air or underground parts. The cars in view are listed,
   but for a car whose pose and skin a lower numbered car has exactly (it
   would draw the same pixels).
2. The listed cars' visible clusters are found exactly. The car is cut into
   clusters of at most 128 triangles.
   - Where the device has ray queries (not on a CPU device): a top-level
     structure of the listed cars is built, and one ray per pixel, bounded
     by the world's depth, finds the nearest car surface and marks its
     cluster.
   - Elsewhere: each listed car's clusters it showed last frame are drawn
     (depth and cluster) over the world's depth, a depth pyramid of that is
     built, and the other clusters not wholly behind it are drawn; each
     pixel then marks the cluster it shows.
3. Each visible cluster is drawn for the cars that show it (and its
   neighbours, so that the edges between clusters cover the pixels the
   visibility saw), one indirect draw per part and program; each car's
   registers are made once per part for the frame's pass.

On the raster, a car draws at the coarsest level of detail whose measured
deviation from the car (the largest distance between either's surface and
the other's) projects below half a pixel. With rays every car is exact.

- Skins: each car's skin image is bound where the ghost car binds its own.
- Light from the map: where the car's programs read the LightFromMap atlas
  (Stadium), each listed car gets its own capture before the frame's
  passes, as the local car does: the map's instances below it, lit by
  their prelight, in a cell of a crowd atlas (one counted multi-draw of
  candidate and car pairs, found through a grid of the candidates over
  X/Z), reduced with the same byte rounding to the level the programs
  sample (by day the whole 64-texel cell, at night its 2x2 level). Each
  car samples its own block through LightFromMap rows made from its pose.
  A crowd car at the local car's pose captures the local car's texels (to
  one level). The captures' textures are capped at 768 MB (about 11,000
  cars by day); cars past the cap get none, and it is said.
- Local lights: each car is lit by the point and spot lights near itself,
  selected as the ghost car's are (around its own light box: the lights
  whose radius reaches a part's box, nearest first by distance over
  radius, as many as reach the box and at most 8 of each kind, the last
  faded), on the GPU with the car's other registers: the scene's lights
  and a grid of them over X/Z are made once (again when the night or the
  scene changes), the ones whose mip bindings are active each frame.
- Hemisphere: each listed car's hemisphere specular is its own, as the
  local car's is made: the sun's pass, then a pass for each hemisphere
  light within its specular radius of the car (32 at most), into the car's
  cell, in a basis from the scene camera to the car; the cars' lights and
  bases are found on the GPU, each pass one instanced draw over the listed
  cars. The texture holds a block per listed car (as many as the lists held
  a few frames before) and the local car's; its cells are the local car's
  size while they fit in 256 MB (about 3,900 cars at 128 texels), else half
  as large as often as needed down to 16 texels (about 200,000 cars); cars
  past that take the local car's hemisphere, and it is said. A crowd car at
  the local car's pose draws the local car's pixels.
- Wheels: the wheels spin with the distance each car has rolled (its
  forward motion over its run, over each wheel's radius) and the front
  wheels steer with its turning rate at its speed (within 30 degrees; none
  below 1 m/s): the runs hold no wheel state, so both come from the poses.
  The suspension, the pilot's head and the suspension arms stay at rest.
  Wheels hide nothing from the rays: each wheel's box stands in, and a
  wheel draws where its box may show.
- Shadows: every car casts into each directional cascade whose light
  volume holds it, with the ghost car's caster programs, at the coarsest
  caster level whose measured deviation is below half a texel (caster
  levels: the drawing levels, then coarser ones of positions only). This
  is the crowd's largest cost: about 90 ms of GPU at 100k scattered cars
  on an RTX 5060 (5 to 14 ms without: `CrowdOptions::shadows`).
- Glass: every listed car's glass parts draw where the vehicles' glass
  draws (after the world's transparent instances; a crowd, as a ghost car,
  takes the main queue's place), each part of each car one draw, far to
  near by its centre's distance to the eye. Where two cars' glass overlaps
  on screen its passes compose pass by pass, not car by car.
- Lens flares: every car flares the lights the ghost car flares (brake
  lights from its brake input, rear running lights at night), each with
  its own state from frame to frame: the frame before's depth-tested query
  point, its intensity rising and falling as the ghost car's. They flare
  whether or not the local car is shown (TMUF's replay viewer, which has
  no local car, flares its ghosts). A flare behind another car's glass
  shows through it (glass writes no depth); TMUF hides it, as
  `SetRaceFlaresHiddenByCarGlass(true)` does for every car's flares (their
  points then test a copy of the depth with the cars' glass drawn in).

The crowd's GPU work goes in short pieces, each submitted on its own, so
that however large the crowd, no piece holds much more than 8 ms of GPU
time: other work on the GPU (the desktop, other programs) takes its turns
between them, and no long run of work can starve it or time out. The shadow
casters (by cascade), the blocks' values, the glass's draws (in their order)
and the visibility rays (by bands of rows) are cut into ranges; each range
is timed (timestamps read once its frame retires) and the next frames'
ranges are sized from the time per car (or row) measured; the other stages
(culling, the captures, the hemispheres, shading) end with a submission of
their own. At 1M scattered cars at full fidelity on an RTX 5060 a frame
takes about 800 ms of GPU time (1.2 fps) in about 200 such pieces.

Where the lists a frame fills outgrow their room, that frame draws part of
the crowd and the lists grow for the next frames, up to their caps (records
8M, triangles 32M, list entries 16M, blocks of registers 1M, glass entries
2M) and within the device's storage buffer range. On the raster a camera
cut into a dense crowd can fill them for the first few frames, before the
clusters seen last frame cull the rest. A crowd whose runs or cars need
more than the device's storage buffer range (128 MB on lavapipe) is not
drawn, and says so.

`CrowdOptions::rays = false` runs the raster on any device, for comparisons.

## Tools

- `foreverviewer-race-benchmark --crowd N --crowd-file F.fvcp` adds N cars,
  car i on run i % runs; `--crowd-scatter F` starts that share of the runs
  up to 11.7 s before the race, `--crowd-copy-ms M` starts a run's further
  cars M ms after each other, `--crowd-skin S` (repeated) gives car i skin
  1 + i % skins. `--crowd-generate --crowd-file F.fvcp [--crowd-runs K
  --crowd-seed S --crowd-step MS --crowd-ticks T]` makes K runs from the
  replay's controls, perturbed and simulated on the CPU (with their brake
  input). `--ghost-pose X,Y,Z,W,QX,QY,QZ` holds the ghost car at a pose and
  `--ghost-skin S` skins it (to compare a crowd car with it). The options:
  `--crowd-no-shadows`, `--crowd-shared-reflections`,
  `--crowd-shared-light-from-map`, `--crowd-no-flares`, `--crowd-no-glass`,
  `--crowd-no-wheels`, `--crowd-detail PIXELS`, `--crowd-raster`;
  `--flares-hidden-by-glass` (`SetRaceFlaresHiddenByCarGlass`).
- `foreverviewer-crowd-generate` (a CUDA build, `FOREVERVALIDATOR_BUILD_TOOLS`)
  makes the runs on the GPU: about 400k ticks per second on an RTX 5060
  (their brake input from the controls).
