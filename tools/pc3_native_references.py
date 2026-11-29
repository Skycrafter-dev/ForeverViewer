#!/usr/bin/env python3
"""Prepare and recapture the existing corpus with a separate PC3 config.

Config bytes stay outside the repository: the inherited CSystemConfig can
contain private account data. FV_REPORTS_DIR names the reports folder and
FV_VIEWER_BINARY the viewer build to stage.
"""

import argparse
import copy
import ctypes
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

import race_oracle as oracle


def chunks(body, offset=0):
    while offset + 4 <= len(body):
        chunk, = struct.unpack_from("<I", body, offset)
        if chunk == 0xfacade01:
            if offset + 4 != len(body):
                raise ValueError("trailing GBX chunk bytes")
            return
        if offset + 12 > len(body):
            raise ValueError("truncated GBX chunk header")
        chunk, marker, size = struct.unpack_from("<III", body, offset)
        if marker != 0x534b4950 or offset + 12 + size > len(body):
            raise ValueError("invalid skippable GBX chunk")
        yield chunk, offset + 12, size
        offset += 12 + size
    raise ValueError("missing GBX facade")


def highest_config(source, output, *, light_map_quality=3):
    if light_map_quality not in (1, 2, 3):
        raise ValueError("light-map quality must be 1, 2 or 3")
    data = source.read_bytes()
    # CSystemConfig: GBX v6, empty user header and external-reference table.
    if data[:17] != bytes.fromhex("4742580600425543520050000b00000000") or data[21:25] != b"\0" * 4:
        raise ValueError("unsupported system-config envelope")
    length, compressed = struct.unpack_from("<II", data, 25)
    if compressed != len(data) - 33 or length > 16 * 1024 * 1024:
        raise ValueError("invalid system-config body sizes")
    lzo = ctypes.CDLL("liblzo2.so.2")
    decoded = ctypes.create_string_buffer(length)
    size = ctypes.c_size_t(length)
    if lzo.lzo1x_decompress_safe(data[33:], compressed, decoded, ctypes.byref(size), None) or size.value != length:
        raise ValueError("system-config LZO decode failed")
    body = bytearray(decoded.raw)
    changes = []
    found_vehicle = False
    for root, start, count in chunks(body):
        if root == 0x0b005034:
            if count != 28:
                raise ValueError("invalid vehicle quality chunk")
            found_vehicle = True
            # CSystemConfig::Chunk order, native VeryHigh All High values.
            for word, value in enumerate((3, 3, 2, 0, 24, 1, 2)):
                offset = start + 4 * word
                old, = struct.unpack_from("<I", body, offset)
                struct.pack_into("<I", body, offset, value)
                changes.append({"chunk": f"0x{root:08x}", "word": word,
                                "old": old, "new": value})
            continue
        if root != 0x0b005020:
            continue
        display = bytearray(body[start:start + count])
        # Native Chunk (004382c0) field order; customize=1,preset=0 prevents
        # ComputeAutoQuality/InternalApplyPreset from replacing these words.
        settings = {
            0x0b013001: {0: 1280, 1: 960, 2: 3, 4: 0},
            0x0b013022: {0: 1, 1: 1, 2: 0, 3: 3, 4: 4, 5: 5, 6: 5},
            0x0b013008: {0: 0},
            0x0b013009: {0: 1, 2: 1},
            0x0b01300a: {0: 0, 1: 0},
            0x0b013010: {0: 0x3f800000},
            0x0b013011: {0: 1},
            0x0b013019: {0: 2},
            0x0b01301b: {0: 2},
            0x0b01301d: {0: light_map_quality},
            0x0b01301e: {0: 1},
            0x0b013021: {0: 1},
        }
        found = set()
        for chunk, payload, payload_size in chunks(display, 4):
            if chunk not in settings:
                continue
            found.add(chunk)
            for word, value in settings[chunk].items():
                offset = payload + 4 * word
                if 4 * word + 4 > payload_size:
                    raise ValueError("truncated display field")
                old, = struct.unpack_from("<I", display, offset)
                struct.pack_into("<I", display, offset, value)
                changes.append({"chunk": f"0x{chunk:08x}", "word": word,
                                "old": old, "new": value})
        if found != set(settings):
            raise ValueError("missing display quality chunk")
        body[start:start + count] = display
    if not found_vehicle or not any(item["chunk"] == "0x0b013022" for item in changes):
        raise ValueError("missing vehicle or display config")
    encoded = ctypes.create_string_buffer(len(body) + len(body) // 16 + 64 + 3)
    size = ctypes.c_size_t(len(encoded))
    work = ctypes.create_string_buffer(1024 * 1024)
    raw = bytes(body)
    if lzo.lzo1x_1_compress(raw, len(raw), encoded, ctypes.byref(size), work):
        raise ValueError("system-config LZO encode failed")
    output.write_bytes(data[:25] + struct.pack("<II", len(raw), size.value) + encoded.raw[:size.value])
    output.with_suffix(".changes.json").write_text(json.dumps({
        "source_sha256": oracle.sha256(source), "sha256": oracle.sha256(output),
        "changes": changes}, indent=2) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--capture", action="store_true")
    parser.add_argument("--recapture", action="store_true")
    parser.add_argument("--cases", nargs="+")
    args = parser.parse_args()
    oracle.recover_system_configs()
    repo = Path(__file__).resolve().parents[1]
    reports = Path(os.environ["FV_REPORTS_DIR"])
    values = oracle.roots(repo)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    wine_user = os.environ.get("FV_WINE_USER", os.environ.get("USER", "user"))
    config_destination = "{tmuf_prefix}/drive_c/users/" + wine_user + "/Documents/TrackMania/Config/Default.SystemConfig.Gbx"
    config = output / "PC3-Highest.SystemConfig.Gbx"
    if not config.exists():
        highest_config(oracle.expand(config_destination, values), config)
    integration = Path(os.environ["FV_VIEWER_BINARY"])
    binary = output / ("viewer-" + oracle.sha256(integration))
    if not binary.exists():
        shutil.copy2(integration, binary)
    seeds = {"materials-" + name: repo / f"artifacts/oracle/manifests/{name}-materials-08000.json"
             for name in ("a01", "a02", "a11", "a14")}
    seeds.update({"particles-" + name: reports / f"particles-phase2-{name}-manifest.json"
                  for name in ("dirt", "grass", "water")})
    seeds.update({"night-" + name: reports / f"world-round3/native-night/{name}/manifest.json"
                  for name in ("a05", "a07")})
    for case, seed in seeds.items():
        if args.cases and case not in args.cases:
            continue
        target = output / case
        target.mkdir(exist_ok=True)
        manifest_path = target / "manifest.json"
        native_record = target / "native/native-run.json"
        if manifest_path.exists() and native_record.exists() and not args.recapture:
            existing = json.loads(native_record.read_text())
            if existing["manifest_sha256"] != oracle.sha256(manifest_path):
                raise ValueError(f"existing reference manifest changed: {case}")
            continue
        manifest = copy.deepcopy(oracle.load_manifest(seed))
        manifest["id"] += "-pc3-highest"
        if case == "particles-dirt":
            # The seed says Day, but A02's authored challenge header says Sunset.
            manifest["identity"]["mood"] = "Sunset"
        manifest["native"]["display"] = 94
        manifest["native"]["system_config_destination"] = config_destination
        # Loader 2.12.0 SetSupportedDevice is byte-identical to the mapped NF
        # body and writes this global. This is live state, not the config word.
        manifest["native"]["device_witness"] = {
            "address": "0x00d123b8", "expected": "0x00031003",
            "runtime_layout": "tmnf-2.11.26-tmloader-2.12.0",
            "expected_runtime": {"actual_aa_samples": 0, "anti_aliasing_quality": 0,
                                 "motion_blur": False, "texture_quality": 3,
                                 "shader_quality": 4, "shadow_quality": 5,
                                 "lightmap_quality": 3, "anisotropy_quality": 5}}
        manifest["native"]["plugin_sha256"] = oracle.sha256(oracle.expand(manifest["native"]["plugin"], values))
        if "input_script_source" not in manifest["native"]:
            authored = reports / "pc3-references" / case / "native/native-inputs.txt"
            if oracle.sha256(authored) != manifest["native"]["input_script_sha256"]:
                raise ValueError(f"authored input dump differs from seed replay: {case}")
            inputs = target / "authored-inputs.txt"
            shutil.copyfile(authored, inputs)
            manifest["native"]["input_script_source"] = str(inputs)
            manifest["assets"].append({"role": "native_input_script", "path": str(inputs),
                                       "sha256": oracle.sha256(inputs)})
        manifest["viewer"]["commit"] = oracle.git(repo, "rev-parse", "parity/integration")
        manifest["viewer"]["binary"] = str(binary)
        manifest["viewer"]["binary_sha256"] = oracle.sha256(binary)
        manifest["display"]["settings"].update({
            "texture": "3 (maximum)", "shader": "4 (PC3, PC3_Quality=3)",
            "shadow": "5 (maximum)", "lightmap": "3 (8192)",
            "vehicle": "3", "particle": "3", "anti_aliasing": "0 (off, parity target)",
            "motion_blur": "0 (off, parity target)",
            "post": "enabled, bloom enabled; motion blur off; color effect disabled as VeryHigh preset",
            "anisotropy": "5 (16x)",
        })
        for asset in manifest["assets"]:
            if asset["role"] == "system_config":
                asset["path"] = str(config)
                asset["sha256"] = oracle.sha256(config)
            elif asset["role"] in {"profile", "user_fid_cache", "pipeline_cache",
                                   "tminterface_builtin", "tminterface_config"}:
                # A fresh corpus pins the current owner inputs, never modifies
                # them to satisfy an older receipt's private-profile hash.
                asset["sha256"] = oracle.sha256(oracle.expand(asset["path"], values))
        oracle.validate_schema(manifest)
        manifest_path.write_text(json.dumps(manifest, indent=2) + "\n")
        # Keep the new checked manifests beside the old ones without replacing
        # old evidence. External config remains hash-addressed in each copy.
        checked = repo / "artifacts/oracle/manifests" / (manifest["id"] + ".json")
        checked.write_text(manifest_path.read_text())
        if args.capture:
            print("capture", case, flush=True)
            with (target / "capture.log").open("wb") as log:
                subprocess.run([sys.executable, "-B", str(repo / "tools/race_oracle.py"),
                                str(manifest_path), "capture-native", "--output-dir", str(target / "native")],
                               cwd=repo, stdout=log, stderr=log, check=True)


if __name__ == "__main__":
    main()
