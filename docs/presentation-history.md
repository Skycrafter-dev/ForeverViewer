# Race Presentation History

The embed renderer records the same forward camera outputs (all three race
cameras, at least 2 ms apart), per-tick controller states, and per-tick HUD
states. Forward camera evaluation and drawing are independent of it.

## Storage and Rewind

Each of the seven histories has at most 64 cached pages of approximately
32 KiB: about 14 MiB total, independent of race length. Controller snapshots
contain only mutable state, not copies of immutable resources and curves.
Evicted pages go to sparse, session-local temporary files in the host's cache
directory. Without a configured directory, the user cache directory is used.
Files are unlinked immediately on Unix and delete-on-close on Windows.

This deliberately trades temporary disk space for exact older history. At
100 controller snapshots/second the archive uses approximately 0.8 GiB per
40 minutes, plus camera outputs and HUD (output size depends on frame rate).
The backing directory should be on disk, not a RAM-backed filesystem. Any
backing-file failure permanently disables that history's archive. A single
process-wide stderr warning reports degradation; no I/O or filesystem
exception escapes to the host. Resident entries remain usable, with the same
fixed cache budget. Entries evicted before or after the failure are absent,
not default-valued camera states. Missing camera output/controller history
uses the existing reset/evaluate fallback; missing HUD snapshots behave like
a never-presented tick. Logical indices (including HUD tick indices) do not
shift, and forward evaluation/drawing continues unchanged.
POSIX writes are preflighted against the host's file-size limit to avoid a
fatal `SIGXFSZ`; no host signal handler is changed. Failed reads, including
unexpected EOF inside the known archive extent, cannot expose partial states.

With healthy backing storage, rewinding through an actually presented region
reads back the original samples, including after leaving the RAM cache.
Switching cameras still selects that camera's original path. Resuming restores its exact
controller state. Control edits and subsequent forward frames truncate the
history; truncated records cannot reappear on regrowth.

## Continue and Uncovered Seeks

A race stepped before upload retains two rolling physics boundaries, spaced
30 seconds apart, in addition to its existing full-observation boundary.
`LoadRace` regenerates only the trailing 30 to less than 60 seconds for camera
and HUD priming, regardless of total race duration. An ordinary observer can
still request every hidden tick. The live simulation and its random state
are not changed by either reconstruction.

The primed tail is a new presentation, warmed from its boundary, not a claim
to reproduce a never-displayed camera's earlier trajectory. Rewinding over
that tail retraces the primed cameras exactly. Earlier hidden regions have
no recorded camera path: the existing `ResumeCamera`/`Evaluate` fallback
places the camera behind the currently shown car, without interpolating
across an uncovered interval. A far seek into an unrecorded region behaves
the same way. It does not run the whole preceding race on the UI thread or
hold a distant camera still while the car moves. Playing forward there
records a new path, which subsequent rewinds retrace normally.

With healthy backing storage, already presented regions are archived rather
than dropped, so a far seek back into one can still rewind its recorded path.
A non-rewinding jump retains the existing camera-reset semantics. Restarts and changed controls
retain their existing invalidation semantics.
