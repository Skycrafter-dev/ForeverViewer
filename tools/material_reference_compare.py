#!/usr/bin/env python3
"""Build immutable renderer variants and compare them using native camera words.

Run under the shared heavy lock. Reference frames are never used to choose
shader constants or alter the material algorithm.
"""

import argparse
import json
import math
import os
from pathlib import Path
import shlex
import shutil
import subprocess

import race_oracle as oracle


def camera_argument(frame):
    if frame["race_time_ms"] != 8000:
        raise ValueError("Material reference is not at the declared 8000 ms target")
    camera = frame["camera_telemetry"]
    values = [camera["fov"], *camera["position"], *sum(camera["rotation_rows"], [])]
    if len(values) != 13 or not all(math.isfinite(value) for value in values):
        raise ValueError("Material reference camera is incomplete or non-finite")
    return " ".join(format(value, ".9g") for value in values)


def verify_reference(manifest_path, native):
    if native["manifest_sha256"] != oracle.sha256(manifest_path):
        raise ValueError("Native receipt does not match the material manifest")
    if native["capture_target"] != "scene_before_hud":
        raise ValueError("Material reference includes the race HUD")
    frame = native["frames"][-1]
    if oracle.sha256(Path(frame["output"]["path"])) != frame["output"]["sha256"]:
        raise ValueError("Native material reference image identity changed")
    camera_argument(frame)
    return frame


def viewer_environment(manifest, repo):
    environment = dict(os.environ)
    config = next(item["path"] for item in manifest["assets"] if item["role"] == "system_config")
    environment["FOREVERVIEWER_SYSTEM_CONFIG"] = str(oracle.expand(config, oracle.roots(repo)))
    environment["FOREVERVIEWER_TRACE_AUTHORED_SHADERS"] = "1"
    return environment


def baseline(repo, build, output, revision, source_filter=None):
    work = build / ("material-baseline-" + revision)
    work.mkdir(exist_ok=True)
    source = work / "gl_renderer.cpp"
    renderer = subprocess.check_output([
        "git", "show", revision + ":src/app/viewer/gl_renderer.cpp"], cwd=repo)
    source.write_bytes(source_filter(renderer) if source_filter else renderer)
    flags = {}
    for line in (build / "CMakeFiles/foreverviewer_render.dir/flags.make").read_text().splitlines():
        if " = " in line:
            key, value = line.split(" = ", 1)
            flags[key] = shlex.split(value)
    obj = work / "gl_renderer.cpp.o"
    compile_command = ["/usr/bin/c++", *flags["CXX_DEFINES"], *flags["CXX_INCLUDES"],
                       *flags["CXX_FLAGS"], "-c", str(source), "-o", str(obj)]
    archive = work / "libforeverviewer_render.a"
    link = shlex.split((build / "CMakeFiles/foreverviewer.dir/link.txt").read_text())
    binary = output / ("viewer-" + revision)
    link[link.index("-o") + 1] = str(binary)
    link[link.index("libforeverviewer_render.a")] = str(archive)
    with (output / ("build-" + revision + ".log")).open("wb") as log:
        subprocess.run(compile_command, cwd=build, stdout=log, stderr=log, check=True)
        shutil.copy2(build / "libforeverviewer_render.a", archive)
        subprocess.run(["ar", "r", str(archive), str(obj)], check=True)
        subprocess.run(link, cwd=build, stdout=log, stderr=log, check=True)
    return binary, {"revision": revision, "source_sha256": oracle.sha256(source),
                    "binary_sha256": oracle.sha256(binary), "compile": compile_command, "link": link}


def main():
    import numpy as np
    from PIL import Image

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--references", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--build", type=Path, default=Path("build-dirt"))
    parser.add_argument("--maps", nargs="+", default=["A02", "A11", "A14", "A01"])
    parser.add_argument("--baseline", action="append", default=[])
    args = parser.parse_args()
    repo = Path(__file__).resolve().parents[1]
    output, build = args.output.resolve(), args.build.resolve()
    output.mkdir(parents=True, exist_ok=True)
    binaries = {}
    receipt = {"builds": {}, "captures": [], "comparisons": {}}
    for revision in args.baseline:
        binaries[revision], receipt["builds"][revision] = baseline(repo, build, output, revision)
    current = output / ("viewer-current-" + oracle.sha256(build / "foreverviewer"))
    shutil.copy2(build / "foreverviewer", current)
    binaries["current"] = current
    receipt["builds"]["current"] = {"binary_sha256": oracle.sha256(current), "commit": oracle.git(repo, "rev-parse", "HEAD")}
    (output / "comparison.json").write_text(json.dumps(receipt, indent=2) + "\n")
    for name in args.maps:
        reference = args.references / name.lower()
        manifest_path = reference / "manifest.json"
        manifest = oracle.load_manifest(manifest_path)
        oracle.validate_schema(manifest)
        oracle.verify_assets(manifest, oracle.roots(repo))
        native_path = reference / "native/native-run.json"
        native = json.loads(native_path.read_text())
        frame = verify_reference(manifest_path, native)
        camera = frame["camera_telemetry"]
        replay = str(oracle.expand(next(item["path"] for item in manifest["assets"] if item["role"] == "replay"), oracle.roots(repo)))
        environment = viewer_environment(manifest, repo)
        native_image = np.array(Image.open(frame["output"]["path"]).convert("RGB"), dtype=np.int16)
        images = {}
        for label, binary in binaries.items():
            target = output / (name.lower() + "-" + label + ".ppm")
            command = ["xvfb-run", "-n", "91", "-s", "-screen 0 1280x960x24", str(binary),
                       "--capture", str(target), "--capture-ms", "8000", "--width", "1280", "--height", "960",
                       "--capture-camera", camera_argument(frame), "--no-hud", "--diagnostics", replay]
            environment["FOREVERVIEWER_STANDALONE_LIGHTMAP_CAPTURE"] = str(
                output / (name.lower() + "-" + label + "-lightmap.ppm"))
            with target.with_suffix(".log").open("wb") as log:
                subprocess.run(command, cwd=repo, env=environment, stdout=log, stderr=log, check=True)
            Image.open(target).save(target.with_suffix(".png"))
            images[label] = np.array(Image.open(target).convert("RGB"), dtype=np.int16)
            receipt["captures"].append({"map": name, "variant": label, "command": command,
                "image_sha256": oracle.sha256(target), "native_run_sha256": oracle.sha256(native_path),
                "native_camera": camera})
        height, width = native_image.shape[:2]
        # Fixed screen rectangles, independent of before/after differences.
        regions = {"full": (0, 0, width, height), "upper": (0, 0, width, height // 3),
                   "middle": (0, height // 3, width, height * 2 // 3),
                   "lower": (0, height * 2 // 3, width, height),
                   "lower_left": (0, height // 2, width * 3 // 8, height),
                   "lower_right": (width * 5 // 8, height // 2, width, height)}
        record = {"regions": {}}
        for region, (x0, y0, x1, y1) in regions.items():
            record["regions"][region] = {label: float(np.abs(image[y0:y1, x0:x1] - native_image[y0:y1, x0:x1]).mean())
                                         for label, image in images.items()}
        record["changed_pixels_vs_current"] = {label: int(np.any(image != images["current"], axis=2).sum())
                                                for label, image in images.items()}
        record["baked_atlas_sha256"] = {label: oracle.sha256(output / (name.lower() + "-" + label + "-lightmap.ppm"))
            for label in images if (output / (name.lower() + "-" + label + "-lightmap.ppm")).is_file()}
        receipt["comparisons"][name] = record
        (output / "comparison.json").write_text(json.dumps(receipt, indent=2) + "\n")
        print(name, json.dumps(record), flush=True)


if __name__ == "__main__":
    main()
