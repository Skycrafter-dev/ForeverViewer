#!/usr/bin/env python3
"""Measure integration FV against PC3 references with native camera/history.

Run under heavy.lock. Rectangles are the unchanged material-report method;
images measure errors and do not determine any rendering algorithm.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import numpy as np
from PIL import Image, ImageDraw

import race_oracle as oracle


def particle_random_provenance(environment, command):
    pinned = (any(key.startswith("FOREVERVIEWER_PARTICLE_RANDOM_")
                  for key in environment) or
              any(argument.startswith("--particle-random-") for argument in command))
    return ("captured/overridden RNG inputs: see command and render_environment; "
            "not by itself particle identity certification" if pinned else
            "not pinned: aggregate visual comparison, not particle identity certification")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--references", type=Path, required=True)
    parser.add_argument("--cases", nargs="+")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--viewer", type=Path)
    parser.add_argument("--display", type=int, default=91)
    parser.add_argument("--camera-history", action="store_true",
                        help="Replay last-known native race camera during discarded history draws")
    parser.add_argument("--particle-history-dir", type=Path,
                        help="directory of ordinal manager/source-window histories named CASE-FRAME.txt")
    args = parser.parse_args()
    repo = Path(__file__).resolve().parents[1]
    values = oracle.roots(repo)
    comparisons = {}
    output = args.output or args.references / "comparison"
    output = output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    receipt = output / "comparison.json"
    if receipt.exists():
        comparisons = json.loads(receipt.read_text())
    manifests = sorted(args.references.glob("*/manifest.json"))
    available = {path.parent.name for path in manifests}
    if args.cases and (unknown := set(args.cases) - available):
        raise ValueError("unknown reference cases (use manifest directory names): " + ", ".join(sorted(unknown)))
    if not manifests:
        raise ValueError("reference corpus has no manifests")
    for manifest_path in manifests:
        case = manifest_path.parent.name
        if args.cases and case not in args.cases:
            continue
        manifest = oracle.load_manifest(manifest_path)
        native_path = manifest_path.parent / "native/native-run.json"
        native = json.loads(native_path.read_text())
        oracle.validate_schema(manifest)
        oracle.verify_assets(manifest, values)
        oracle.verify_viewer(manifest, repo, values)
        binary = args.viewer.resolve() if args.viewer else oracle.expand(manifest["viewer"]["binary"], values)
        binary_hash = oracle.sha256(binary)
        if args.viewer:
            frozen = output / ("viewer-" + binary_hash)
            if not frozen.exists():
                shutil.copy2(binary, frozen)
            if oracle.sha256(frozen) != binary_hash:
                raise ValueError("candidate viewer snapshot identity changed")
            binary = frozen
        if native["manifest_sha256"] != oracle.sha256(manifest_path):
            raise ValueError("native manifest identity changed")
        for declared, frame in zip(manifest["timeline"]["frames"], native["frames"], strict=True):
            if not declared.get("compare", True):
                continue
            if frame["device_witness"]["value"] != manifest["native"]["device_witness"]["expected"]:
                raise ValueError("native device witness mismatch")
            runtime = frame["device_witness"]["runtime_state"]
            for key, value in manifest["native"]["device_witness"]["expected_runtime"].items():
                if runtime.get(key) != value:
                    raise ValueError(f"native runtime {key} differs from target")
            if not any("PC3" in name for name in runtime["loaded_shader_names"]):
                raise ValueError("no loaded PC3 program witness")
            native_image = Path(frame["output"]["path"])
            if oracle.sha256(native_image) != frame["output"]["sha256"]:
                raise ValueError("native image identity changed")
            label = case + "-" + declared["name"]
            target = output / (label + "-fv.ppm")
            camera = frame["camera_telemetry"]
            words = [camera["fov"], *camera["position"], *sum(camera["rotation_rows"], [])]
            width, height = manifest["display"]["resolution"]
            command = ["xvfb-run", "-n", str(args.display), "-s", f"-screen 0 {width}x{height}x24",
                       str(binary),
                       *[s.format_map(values) for s in manifest["viewer"]["arguments"]],
                       "--width", str(width), "--height", str(height), "--capture", str(target),
                       "--capture-ms", str(declared["presentation_time_ms"]), "--no-hud", "--diagnostics",
                       "--capture-camera", " ".join(format(v, ".9g") for v in words)]
            camera_history_path = None
            if args.camera_history:
                camera_history_path = output / (label + "-camera-history.txt")
                rows = []
                for sample in frame["camera_history_telemetry"]:
                    pose = [camera["fov"], *sample["position"], *sum(sample["rotation"], [])]
                    rows.append(str(sample["race_time_ms"]) + " " + " ".join(format(v, ".9g") for v in pose))
                camera_history_path.write_text("\n".join(rows) + "\n")
                command.extend(["--capture-camera-history", str(camera_history_path)])
            times = oracle.captured_particle_presentation_times(frame, declared["presentation_time_ms"])
            for time in times:
                command.extend(["--particle-presentation-ms", str(time)])
            particle_history = None
            if args.particle_history_dir:
                particle_history = (args.particle_history_dir / (label + ".txt")).resolve(strict=True)
            elif frame.get("particle_presentation_boundary"):
                particle_history = output / (label + "-particle-history.txt")
                subprocess.run([sys.executable, str(repo / "tools/vehicle_particle_presentation_history.py"),
                        str(native_path), "--target-ms", str(declared["presentation_time_ms"]),
                        "--output", str(particle_history)], check=True)
            if particle_history:
                command.extend(["--particle-presentation-history", str(particle_history)])
            particle_history_hash = oracle.sha256(particle_history) if particle_history else None
            config = next(a for a in manifest["assets"] if a["role"] == "system_config")
            environment = dict(os.environ)
            environment["FOREVERVIEWER_SYSTEM_CONFIG"] = str(oracle.expand(config["path"], values))
            environment["FOREVERVIEWER_TRACE_AUTHORED_SHADERS"] = "1"
            environment["FOREVERVIEWER_STANDALONE_LIGHTMAP_CAPTURE"] = str(output / (label + "-lightmap.ppm"))
            # GL object names restart in each viewer process. A shared dump
            # prefix would alias unrelated images from different cases.
            for variable in ("FOREVERVIEWER_WATER_DRAW_DUMP", "FOREVERVIEWER_PARTICLE_TEXTURE_DUMP"):
                if environment.get(variable):
                    environment[variable] += "-" + label
            render_environment = {k: v for k, v in environment.items() if k.startswith("FOREVERVIEWER_")}
            previous = comparisons.get(label, {})
            reusable = (target.exists() and previous.get("command") == command and
                        previous.get("viewer_sha256") == binary_hash and
                        previous.get("render_environment") == render_environment and
                        previous.get("particle_history_sha256") == particle_history_hash and
                        previous.get("native_run_sha256") == oracle.sha256(native_path) and
                        previous.get("fv_sha256") == oracle.sha256(target))
            if not reusable:
                print("FV", label, flush=True)
                with target.with_suffix(".log").open("wb") as log:
                    subprocess.run(command, cwd=repo, env=environment, stdout=log, stderr=log, check=True)
            a, b = [np.asarray(Image.open(p).convert("RGB"), dtype=np.int16) for p in (native_image, target)]
            if a.shape != b.shape:
                raise ValueError("frame dimensions differ")
            regions = {"full": (0, 0, width, height), "upper": (0, 0, width, height // 3),
                       "middle": (0, height // 3, width, height * 2 // 3),
                       "lower": (0, height * 2 // 3, width, height),
                       "lower_left": (0, height // 2, width * 3 // 8, height),
                       "lower_right": (width * 5 // 8, height // 2, width, height)}
            errors = {name: float(np.abs(a[y0:y1,x0:x1] - b[y0:y1,x0:x1]).mean())
                      for name,(x0,y0,x1,y1) in regions.items()}
            native_png = output / (label + "-native.png")
            Image.open(native_image).save(native_png)
            Image.open(target).save(target.with_suffix(".png"))
            side = Image.new("RGB", (width * 2, height + 28), "#171717")
            side.paste(Image.open(native_image), (0, 28))
            side.paste(Image.open(target), (width, 28))
            draw = ImageDraw.Draw(side)
            draw.text((12, 8), "Native PC3 High / maximum quality / AA off / motion blur off", fill="white")
            draw.text((width + 12, 8), "FV " + ("candidate" if args.viewer else "parity/integration"), fill="white")
            side_path = output / (label + "-side-by-side.png")
            side.save(side_path)
            comparisons[label] = {
                "regions": errors, "rectangles_xyxy": regions,
                "native": str(native_png), "fv": str(target.with_suffix(".png")), "side_by_side": str(side_path),
                "native_sha256": oracle.sha256(native_image), "fv_sha256": oracle.sha256(target),
                "manifest_sha256": oracle.sha256(manifest_path), "native_run_sha256": oracle.sha256(native_path),
                "viewer_sha256": binary_hash,
                "viewer_commit": oracle.git(repo, "rev-parse", "HEAD") if args.viewer else manifest["viewer"]["commit"],
                "source_diff_sha256": hashlib.sha256(subprocess.check_output(
                    ["git", "diff", "--binary", "HEAD"], cwd=repo)).hexdigest() if args.viewer else None,
                "native_device": frame["device_witness"], "camera": camera, "command": command,
                "camera_history_sha256": oracle.sha256(camera_history_path) if camera_history_path else None,
                "particle_history_sha256": particle_history_hash,
                "render_environment": render_environment,
                "particle_random_state": particle_random_provenance(render_environment, command),
                "particle_history_limitation": (
                    "Ordinal manager/source-window history explicitly replayed; see history provenance."
                    if particle_history else
                    "Render race-time observations only: native substep particle-manager "
                    "clocks and source windows are not transported by this adapter."),
            }
            receipt.write_text(json.dumps(comparisons, indent=2) + "\n")
            print(label, errors, flush=True)


if __name__ == "__main__":
    main()
