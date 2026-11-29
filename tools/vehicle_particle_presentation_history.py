"""Export captured particle clocks/source windows, never infer them from UI time.

Native dyna telemetry is pre-step; FV PhysicsSandboxStateView is post-step.
Match the actually recorded endpoint positions to that telemetry before applying
this separately qualified phase convention. No image enters this conversion.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct


def real(word):
    return struct.unpack("<f", bytes.fromhex(word)[::-1])[0]


def key(position):
    return struct.pack("<3f", *position)


def read_presentations(path):
    paints, windows = {}, {}
    for line in path.read_text().splitlines():
        words = line.split()
        if not words:
            continue
        if words[0] == "FV_PARTICLE_PRESENTATION":
            if len(words) != 31:
                raise ValueError("truncated particle presentation")
            ordinal = int(words[1])
            if ordinal != len(paints):
                raise ValueError("noncontiguous particle presentation ordinal")
            paints[ordinal] = dict(manager=int(words[2]), engine=int(words[3]),
                    current=int(words[4]), predicted=int(words[5]),
                    state_blend=real(words[6]))
        elif words[0] == "FV_PARTICLE_SOURCE_WINDOW":
            if len(words) != 39:
                raise ValueError("truncated particle source window")
            ordinal = int(words[1])
            if ordinal not in paints or ordinal in windows:
                raise ValueError("unbound or repeated particle source window")
            windows[ordinal] = dict(blend=real(words[2]),
                    previous=list(map(real, words[3:15])),
                    current=list(map(real, words[15:27])),
                    retained=list(map(real, words[27:39])))
    return paints, windows


def export(native, log, target_time_ms, manager_cutoff_ms):
    frame = next(f for f in native["frames"] if f["race_time_ms"] == target_time_ms)
    engine_origin = -frame["input_load_race_time_ms"]
    positions = {}
    for state in frame["dyna_history_telemetry"]:
        positions.setdefault(key(state["position"]), []).append(
                max(0, state["race_time_ms"] - 10))
    paints, windows = read_presentations(log)
    result = []
    for ordinal, paint in paints.items():
        clock = paint["manager"] - engine_origin
        if clock < 0 or clock > manager_cutoff_ms:
            continue
        if ordinal not in windows:
            raise ValueError(f"paint {ordinal} has no dynamic source window")
        window = windows[ordinal]
        times = []
        for field in ("previous", "current"):
            matches = positions.get(key(window[field][9:12]), [])
            if not matches:
                raise ValueError(f"paint {ordinal} {field} has no recorded dyna boundary")
            if len(set(matches)) > 1 and key(window[field][9:12]) != key(frame["simulation_telemetry"]["start"]["position"]):
                raise ValueError(f"paint {ordinal} has an ambiguous moving source boundary")
            times.append(min(matches))
        if times[0] > times[1]:
            raise ValueError("reversed dynamic source window")
        result.append(dict(ordinal=len(result), native_ordinal=ordinal,
                publish=max(times), manager=clock, source_from=times[0],
                source_to=times[1], source_blend=window["blend"],
                state_blend=paint["state_blend"], geometry=clock))
    if not result:
        raise ValueError("no nonnegative particle presentations")
    if any(b["publish"] < a["publish"] for a, b in zip(result, result[1:])):
        raise ValueError("source publications rewind")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("native", type=Path)
    parser.add_argument("--log", type=Path)
    parser.add_argument("--target-ms", type=int, required=True)
    parser.add_argument("--manager-cutoff-ms", type=int,
                        help="independently qualified last manager paint, race-relative")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    native = json.loads(args.native.read_text())
    frame = next(f for f in native["frames"] if f["race_time_ms"] == args.target_ms)
    boundary = frame.get("particle_presentation_boundary")
    log = args.log or (Path(boundary["log"]["path"]) if boundary else
                      args.native.parent / "native-particle-gate-capture.log")
    cutoff = args.manager_cutoff_ms
    if cutoff is None:
        if not boundary:
            parser.error("a qualified particle boundary or --manager-cutoff-ms is required")
        if hashlib.sha256(log.read_bytes()).hexdigest() != boundary["log"]["sha256"]:
            raise ValueError("particle boundary log identity changed")
        cutoff = boundary["manager_engine_time_ms"] + frame["input_load_race_time_ms"]
    samples = export(native, log, args.target_ms, cutoff)
    rows = ["FV_PARTICLE_HISTORY 1"]
    for s in samples:
        rows.append(" ".join(str(s[k]) for k in
                ("ordinal", "publish", "manager", "source_from", "source_to",
                 "source_blend", "state_blend", "geometry")))
    args.output.write_text("\n".join(rows) + "\n")
    digest = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
    args.output.with_suffix(".json").write_text(json.dumps(dict(
            native=str(args.native), native_sha256=digest(args.native),
            log=str(log), log_sha256=digest(log), output_sha256=digest(args.output),
            target_ms=args.target_ms, manager_cutoff_ms=cutoff,
            samples=samples), indent=2) + "\n")


if __name__ == "__main__":
    main()
