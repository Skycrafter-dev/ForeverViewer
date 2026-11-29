#!/usr/bin/env python3
"""Extract installed native shader contracts used by the viewer, once per pack.

Outputs proprietary programs only to the caller's external evidence directory.
No shader implementation or expected color is inferred from screenshots.
"""

import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess


def viewer_shader_paths(root):
    paths = set()
    # Join adjacent C++ string literals, including split long native paths.
    strings = r'"(?:\\.|[^"\\])*"'
    for source in sorted((root / "src/app/viewer").glob("*")):
        if source.suffix not in (".h", ".cpp"):
            continue
        for block in re.finditer(r"(?:" + strings + r"\s*)+", source.read_text()):
            try:
                value = "".join(json.loads(s) for s in re.findall(strings, block[0]))
            except json.JSONDecodeError:
                continue
            if value.lower().endswith(".shader.gbx"):
                paths.add(value)
    return sorted(paths)


def inventory(root, output, catalog):
    families = json.loads((root / "tests/fixtures/material_shader_families.json").read_text())
    if [row[0] for row in families] != list(range(65)):
        raise RuntimeError("material mode inventory is incomplete")
    records = []
    markdown = ["# Native Material Program Index", "",
                "Candidate source contracts, not an active-permutation or framebuffer parity certificate.",
                "Paths in the per-mode JSON join each shader to its complete declarations and programs.", "",
                "| FV mode | Family | Native shader archive / program | Status |",
                "| --- | --- | --- | --- |"]
    qualifiers = {
        2: "PosPosPosPos Grass2 PC3.VHlsl.Txt", 3: "Grass TOcc PC3.VHlsl.Txt",
        5: "T2 Diff Spec Nrm Occ CSpecSoft", 38: "TexPos NormY PC3.VHlsl.Txt",
        39: "PreLight PC3.VHlsl.Txt", 48: "PosTexPosPC3.VHlsl.Txt",
        53: "PT Diff Spec Nrm Occ CSpecSoft PC3.VHlsl.Txt",
        54: "PreLightAnim PC3.VHlsl.Txt", 62: "PT Diff Spec Nrm Occ CSpecSoft PC3.VHlsl.Txt",
    }
    for mode, name, kind, names in families:
        matches = []
        seen = set()
        for shader in catalog:
            match = shader["shader"].split("\\")[-1] in names if kind == "shader" else any(
                p["stage"] == "pixel" and p["path"].split("\\")[-1] in names
                for p in shader["programs"])
            if mode in qualifiers:
                match = match and any(p["stage"] == "vertex" and qualifiers[mode] in p["path"]
                                      for p in shader["programs"])
            identity = (shader["pack"], shader["shader"])
            if match and identity not in seen:
                matches.append(shader)
                seen.add(identity)
        records.append({"mode": mode, "family": name, "kind": kind, "matches": matches})
        named = sorted({m["shader"] for m in matches if m["shader"].lower().endswith(".shader.gbx")})
        archives = named or sorted({m["shader"] for m in matches})[:1]
        native = "; ".join(f"`{n}`" for n in (archives or names)) or "No single native equivalent"
        status = ("Fixed packed decode/vertex term; remaining permutations open" if mode in (2, 3, 49, 50, 51) else
                  "Fixed directional/cloud term; remaining inputs open" if mode in (5, 36, 52, 53) else
                  "Fixed specular shadow; coordinate/prelight audit open" if mode in (41, 42) else
                  "Native mapping inventoried; full comparison open")
        markdown.append(f"| {mode} | {name} | {native} | {status} |")
    (output / "inventory.json").write_text(json.dumps(records, indent=2) + "\n")
    (output / "inventory.md").write_text("\n".join(markdown) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--packs", type=Path)
    parser.add_argument("--inspector", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--inventory-only", action="store_true")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    args.output.mkdir(parents=True, exist_ok=True)
    if args.inventory_only:
        inventory(root, args.output, json.loads((args.output / "catalog.json").read_text()))
        return
    if not args.packs or not args.inspector:
        parser.error("--packs and --inspector are required for extraction")
    requests = args.output / "requested-shaders.txt"
    requests.write_text("\n".join(viewer_shader_paths(root)) + "\n@all\n")
    identities = {}
    catalog = []
    programs = args.output / "programs"
    programs.mkdir(exist_ok=True)
    for pack in ("Stadium", "Alpine", "Bay", "Coast", "Island", "Rally", "Speed", "Game"):
        pack_path = args.packs / (pack + ".pak")
        with pack_path.open("rb") as data:
            identities[pack_path.name] = hashlib.file_digest(data, "sha256").hexdigest()
        result = subprocess.run(
            [str(args.inspector.resolve()), str(args.packs), pack,
             "shader-batch:" + str(requests.resolve())],
            check=True, capture_output=True)
        (args.output / (pack + ".txt")).write_bytes(result.stdout)
        lines = result.stdout.decode("latin1").splitlines()
        record = None
        stage = None
        shader_pass = None
        index = 0
        while index < len(lines):
            line = lines[index]
            if line.startswith("shader "):
                stage = None
                shader_pass = None
                record = {"pack": pack, "shader": line[7:], "line": index + 1,
                          "bitmaps": [], "programs": [], "passes": []}
                catalog.append(record)
            elif record is not None and line.startswith("flags="):
                record["flags"] = line
            elif record is not None and line.startswith("bitmap "):
                record["bitmaps"].append({"line": index + 1, "declaration": line})
            elif record is not None and line.startswith("pass "):
                number, state = line[5:].split(" state=", 1)
                shader_pass = {"index": int(number), "state": state, "parameters": []}
                record["passes"].append(shader_pass)
            elif shader_pass is not None and line.startswith("  parameter "):
                shader_pass["parameters"].append(line[12:])
            elif record is not None and re.match(r"^(vertex|pixel) path=", line):
                label, rest = line.split(" path=", 1)
                path, rest = rest.split(" selected=", 1)
                selected, class_id = rest.split(" class=", 1)
                stage = {"stage": label, "path": path, "selected": selected,
                         "class": class_id, "line": index + 1, "loads": [], "skips": [], "values": [],
                         "pass_index": shader_pass["index"] if shader_pass else None}
                record["programs"].append(stage)
            elif stage is not None and line.startswith("  load "):
                stage["loads"].append(line[7:])
            elif stage is not None and line.startswith("  skip "):
                stage["skips"].append(line[7:])
            elif stage is not None and line.startswith("  value "):
                stage["values"].append([float(v) for v in line[8:].split()])
            elif stage is not None and re.match(r"^--- (vertex|pixel) source ---$", line):
                end = lines.index("--- end source ---", index + 1)
                source = "\n".join(lines[index + 1:end]).rstrip() + "\n"
                filename = (hashlib.sha256(stage["path"].encode()).hexdigest()[:12] + "-" +
                            stage["path"].split("\\")[-1]) if stage["path"] else (
                            "inline-" + hashlib.sha256(source.encode()).hexdigest()[:12] + ".txt")
                (programs / filename).write_text(source)
                stage["source_file"] = "programs/" + filename
                stage["source_line"] = index + 2
                stage["source_sha256"] = hashlib.sha256(source.encode()).hexdigest()
                index = end
            index += 1
        print(pack, "decoded", result.stdout.count(b"\nflags="), flush=True)
    (args.output / "pack-sha256.json").write_text(json.dumps(identities, indent=2) + "\n")
    (args.output / "catalog.json").write_text(json.dumps(catalog, indent=2) + "\n")
    inventory(root, args.output, catalog)


if __name__ == "__main__":
    main()
