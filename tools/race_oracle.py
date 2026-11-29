#!/usr/bin/env python3
"""Validate and reproduce checked ForeverViewer RACE oracle captures."""

from __future__ import annotations

import argparse
import contextlib
import fcntl
import hashlib
import json
import mmap
import os
import pathlib
import re
import signal
import shutil
import socket
import struct
import subprocess
import sys
import time
from typing import Any


SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
REQUIRED_SETTINGS = {
    "texture", "shader", "lightmap", "shadow", "vehicle", "particle",
    "anti_aliasing", "post",
}
REQUIRED_ASSET_ROLES = {
    "native_executable", "replay", "map", "system_config", "profile",
    "skin", "game_pack", "resource_pack", "environment_pack", "fid_cache",
    "user_fid_cache", "pipeline_cache", "lutris_config", "wine_binary",
    "wineserver_binary", "dxvk_d3d9", "modded_executable",
    "tminterface_binary", "tml_loader_profile", "tminterface_builtin",
    "tminterface_config",
}
RENDERDOC_FILES = {
    "capture_library": "capture_library_sha256",
    "layer_manifest": "layer_manifest_sha256",
    "replay_library": "replay_library_sha256",
    "qrenderdoc": "qrenderdoc_sha256",
    "renderdoccmd": "renderdoccmd_sha256",
}
PARTICLE_TRACE_ADDRESS_RE = re.compile(r"^0x[0-9a-f]{8}$")
PARTICLE_TRACE_CAPTURE_PREFIX = "FV_PARTICLE_CAPTURE_BOUNDARY"
PARTICLE_TRACE_SCHEDULER_PREFIX = "FV_PARTICLE_SCHEDULER"
PARTICLE_TRACE_PREFIX = "FV_PARTICLE_BIRTH_PRE"
PARTICLE_TRACE_CONTEXT_PREFIX = "FV_PARTICLE_BIRTH_CONTEXT"
PARTICLE_TRACE_POST_PREFIX = "FV_PARTICLE_BIRTH_POST"
PARTICLE_TRACE_SLOT_PREFIX = "FV_PARTICLE_SLOT"
PARTICLE_TRACE_BOUNDARY_SLOT_PREFIX = "FV_PARTICLE_BOUNDARY_SLOT"
PARTICLE_TRACE_CONSUMER_PREFIX = "FV_PARTICLE_CONSUMER"
PARTICLE_TRACE_SPRITE_SUBMIT_PREFIX = "FV_PARTICLE_SPRITE_SUBMIT"
PARTICLE_TRACE_SPRITE_EXPAND_PREFIX = "FV_PARTICLE_SPRITE_EXPAND"
PARTICLE_TRACE_CRT_CALL_PREFIX = "FV_PARTICLE_CRT_CALL"
PARTICLE_TRACE_EMITTER_ACTIVE_PREFIX = "FV_PARTICLE_EMITTER_ACTIVE"
PARTICLE_TRACE_RANDOM_STATE_PREFIX = "FV_PARTICLE_RANDOM_STATE"
FLARE_CAPTURE_MAGIC = 0x4c465646
FLARE_CAPTURE_RECORD_SIZE = 24
FLARE_CAPTURE_RECORD_V7_SIZE = 32
FLARE_CAPTURE_RECORD_V9_SIZE = 88
FLARE_CAPTURE_SUBMISSION_SIZE = 36
FLARE_CAPTURE_SUBMISSION_V7_SIZE = 44
FLARE_CAPTURE_DRAW_SIZE = 20
FLARE_CAPTURE_DRAW_V4_SIZE = 24
FLARE_CAPTURE_QUAD_V5_SIZE = 36
FLARE_CAPTURE_QUAD_SIZE = 40
FLARE_CAPTURE_DRAW_V7_SIZE = 32
FLARE_CAPTURE_DRAW_V10_SIZE = 36
FLARE_CAPTURE_DRAW_V11_SIZE = 104
FLARE_CAPTURE_QUAD_V7_SIZE = 48
FLARE_CAPTURE_QUERY_V8_SIZE = 44
FLARE_CAPTURE_RACE2_OFFSET_V12_SIZE = 64
FLARE_CAPTURE_RACE2_OFFSET_V13_SIZE = 76
FLARE_CAPTURE_RACE2_OFFSET_V14_SIZE = 84
FLARE_CAPTURE_RACE2_OFFSET_V15_SIZE = 100
FLARE_CAPTURE_RACE2_OFFSET_V16_SIZE = 120
FLARE_CAPTURE_RACE2_OFFSET_V17_SIZE = 140
FLARE_CAPTURE_RACE2_OFFSET_V18_SIZE = 152
FLARE_CAPTURE_RACE2_OFFSET_V19_SIZE = 164
FLARE_CAPTURE_DXVK_QUERY_V20_SIZE = 484
FLARE_CAPTURE_DXVK_QUERY_V21_SIZE = 648
FLARE_CAPTURE_DXVK_QUERY_V22_SIZE = 816
FLARE_QUAD_RETURN_ADDRESS = 0x009A3F8E
FLARE_FLUSH_EVENT = "ForeverViewerFlareStateFlush"
VULKAN_QUERY_TRACE_MAGIC = 0x51564C46
VULKAN_QUERY_TRACE_VERSION = 1
VULKAN_QUERY_TRACE_HEADER = struct.Struct("<8I")
VULKAN_QUERY_TRACE_EVENT = struct.Struct("<QQQQIIIIiIQ")
VULKAN_QUERY_TRACE_KINDS = {
    1: "create", 2: "destroy", 3: "reset", 4: "begin",
    5: "draw", 6: "end", 7: "result", 8: "command_begin",
    9: "queue_submit",
}
# The guarded A01 native D3D9 and RenderDoc traces both contain 106 ordered
# one-point flare query scopes per presentation.
NATIVE_FLARE_POINT_QUERY_COUNT = 106
PARTICLE_CONSUMER_OUTPUT_SIZE = 0x5c
PARTICLE_SPRITE_VISUAL_COUNT_OFFSET = 0x78
PARTICLE_SPRITE_VISUAL_POINTS_OFFSET = 0x7c
PARTICLE_SPRITE_POINT_SIZE = 0x28
PARTICLE_SPRITE_EXPAND_OUTPUT_OFFSET = 0x60
PARTICLE_SPRITE_VERTEX_SIZE = 0x18
PARTICLE_SPRITE_VERTEX_COUNT = 4
PARTICLE_SLOT_SIZE = 0x94
# Native allocator 0x00563060 rewrites only these intrusive-list fields.
PARTICLE_SLOT_NEXT_INDEX_OFFSET = 0x84
PARTICLE_SLOT_TAIL_FLAG_OFFSET = 0x8c


class ManifestError(RuntimeError):
    pass


def require(mapping: dict[str, Any], key: str, expected: type, where: str) -> Any:
    value = mapping.get(key)
    if not isinstance(value, expected):
        raise ManifestError(f"{where}.{key} must be {expected.__name__}")
    return value


def load_manifest(path: pathlib.Path) -> dict[str, Any]:
    try:
        manifest = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise ManifestError(f"cannot read {path}: {error}") from error
    if not isinstance(manifest, dict):
        raise ManifestError("manifest root must be an object")
    if manifest.get("schema_version") != 1:
        raise ManifestError("schema_version must be 1")
    return manifest


def validate_schema(manifest: dict[str, Any]) -> None:
    require(manifest, "id", str, "manifest")
    identity = require(manifest, "identity", dict, "manifest")
    for key in ("environment", "mood", "vehicle", "skin", "play_mode", "camera"):
        require(identity, key, str, "identity")
    capture = require(manifest, "capture", dict, "manifest")
    target = require(capture, "target", str, "capture")
    if target not in {"final", "scene_before_hud"}:
        raise ManifestError("capture.target must be final or scene_before_hud")

    timeline = require(manifest, "timeline", dict, "manifest")
    frames = require(timeline, "frames", list, "timeline")
    if not frames:
        raise ManifestError("timeline.frames must not be empty")
    for index, frame in enumerate(frames):
        if not isinstance(frame, dict):
            raise ManifestError(f"timeline.frames[{index}] must be an object")
        for key in ("simulation_tick", "presentation_time_ms", "output_frame"):
            require(frame, key, int, f"timeline.frames[{index}]")
        require(frame, "name", str, f"timeline.frames[{index}]")
        if "compare" in frame:
            require(frame, "compare", bool, f"timeline.frames[{index}]")
        expected_native = frame.get("expected_native_state")
        if expected_native is not None:
            if not isinstance(expected_native, dict):
                raise ManifestError(
                    f"timeline.frames[{index}].expected_native_state "
                    "must be an object")
            for key in ("position", "linear_speed"):
                values = require(
                    expected_native, key, list,
                    f"timeline.frames[{index}].expected_native_state")
                if len(values) != 3 or not all(
                        isinstance(value, (int, float)) and
                        not isinstance(value, bool) for value in values):
                    raise ManifestError(
                        f"timeline.frames[{index}].expected_native_state."
                        f"{key} must contain three numbers")
            expected_input = require(
                expected_native, "input", dict,
                f"timeline.frames[{index}].expected_native_state")
            require(expected_input, "gas", int, "expected native input")
            require(expected_input, "steer", int, "expected native input")
            require(expected_input, "up", bool, "expected native input")
            require(
                expected_native, "input_event_count", int,
                f"timeline.frames[{index}].expected_native_state")
    frame_times = [frame["presentation_time_ms"] for frame in frames]
    if any(current <= previous for previous, current in zip(frame_times, frame_times[1:])):
        raise ManifestError("timeline.frames presentation times must be strictly increasing")

    display = require(manifest, "display", dict, "manifest")
    resolution = require(display, "resolution", list, "display")
    if len(resolution) != 2 or not all(isinstance(value, int) and value > 0 for value in resolution):
        raise ManifestError("display.resolution must contain two positive integers")
    require(display, "aspect_ratio", str, "display")
    require(display, "locale", str, "display")
    settings = require(display, "settings", dict, "display")
    missing_settings = REQUIRED_SETTINGS - settings.keys()
    if missing_settings:
        raise ManifestError("display.settings is missing " + ", ".join(sorted(missing_settings)))

    runtime = require(manifest, "runtime", dict, "manifest")
    for key in ("lutris_config", "prefix", "wine", "dxvk", "gpu", "driver"):
        require(runtime, key, str, "runtime")
    require(runtime, "lutris_game_id", int, "runtime")

    renderdoc = require(manifest, "renderdoc", dict, "manifest")
    require(renderdoc, "version", str, "renderdoc")
    if "capture_frame" in renderdoc:
        require(renderdoc, "capture_frame", str, "renderdoc")
    capture_presentation = renderdoc.get("capture_presentation", "second")
    if capture_presentation not in ("first", "second"):
        raise ManifestError(
            "renderdoc.capture_presentation must be first or second")
    if require(renderdoc, "capture_key", str, "renderdoc") != "F12":
        raise ManifestError("renderdoc.capture_key must be F12")
    draw_input_pipelines = require(
        renderdoc, "draw_input_pipelines", list, "renderdoc")
    if not draw_input_pipelines or not all(
            isinstance(value, str) and value for value in draw_input_pipelines):
        raise ManifestError(
            "renderdoc.draw_input_pipelines must contain pipeline names")
    for path_key, digest_key in RENDERDOC_FILES.items():
        require(renderdoc, path_key, str, "renderdoc")
        digest = require(renderdoc, digest_key, str, "renderdoc")
        if not SHA256_RE.fullmatch(digest):
            raise ManifestError(f"renderdoc.{digest_key} must be lowercase SHA-256")

    native = require(manifest, "native", dict, "manifest")
    if "system_config_destination" in native:
        require(native, "system_config_destination", str, "native")
    if "device_witness" in native:
        witness = require(native, "device_witness", dict, "native")
        for key in ("address", "expected"):
            word = require(witness, key, str, "native.device_witness")
            if not PARTICLE_TRACE_ADDRESS_RE.fullmatch(word):
                raise ManifestError(f"native.device_witness.{key} must be a hex word")
        if "runtime_layout" in witness and witness["runtime_layout"] != "tmnf-2.11.26-tmloader-2.12.0":
            raise ManifestError("unknown native.device_witness.runtime_layout")
        expected_runtime = witness.get("expected_runtime", {})
        if not isinstance(expected_runtime, dict) or any(
                key not in {"actual_aa_samples", "anti_aliasing_quality", "motion_blur",
                            "texture_quality", "shader_quality", "shadow_quality",
                            "lightmap_quality", "anisotropy_quality"} or
                not isinstance(value, (int, bool)) for key, value in expected_runtime.items()):
            raise ManifestError("invalid native.device_witness.expected_runtime")
    launch_environment = native.get("launch_environment", {})
    if not isinstance(launch_environment, dict) or any(
            not isinstance(key, str) or not isinstance(value, str) or "=" in key or
            "\0" in key or "\0" in value for key, value in launch_environment.items()):
        raise ManifestError("native.launch_environment must map environment names to strings")
    for key in ("lutris_uri", "plugin", "plugin_sha256", "plugin_destination",
                "staged_replay", "input_script", "input_script_sha256"):
        require(native, key, str, "native")
    for key in ("display", "port", "launch_timeout_seconds", "menu_ready_delay_ms",
                "camera_index", "presentation_tick_interval_ms", "race_speed"):
        require(native, key, int, "native")
    if native["race_speed"] != 1:
        raise ManifestError("native.race_speed must be 1 for native-time playback")
    cadence = native["presentation_tick_interval_ms"]
    if cadence < 0 or cadence % 10 != 0:
        raise ManifestError(
            "native.presentation_tick_interval_ms must be zero (natural paints) "
            "or a positive multiple of the native 10 ms simulation tick")
    screen = require(native, "screen", list, "native")
    if len(screen) != 2 or not all(isinstance(value, int) and value > 0 for value in screen):
        raise ManifestError("native.screen must contain two positive integers")
    for key in ("plugin_sha256", "input_script_sha256"):
        if not SHA256_RE.fullmatch(native[key]):
            raise ManifestError(f"native.{key} must be lowercase SHA-256")
    actions = require(native, "menu_actions", list, "native")
    if not actions:
        raise ManifestError("native.menu_actions must not be empty")
    for index, action in enumerate(actions):
        if not isinstance(action, dict):
            raise ManifestError(f"native.menu_actions[{index}] must be an object")
        require(action, "kind", str, f"native.menu_actions[{index}]")
        require(action, "delay_ms", int, f"native.menu_actions[{index}]")

    particle_trace = native.get("particle_trace")
    if particle_trace is not None:
        if not isinstance(particle_trace, dict):
            raise ManifestError("native.particle_trace must be dict")
        require(particle_trace, "debugger", str, "native.particle_trace")
        debugger_digest = require(
            particle_trace, "debugger_sha256", str, "native.particle_trace")
        if not SHA256_RE.fullmatch(debugger_digest):
            raise ManifestError(
                "native.particle_trace.debugger_sha256 must be lowercase SHA-256")
        hook_compiler = particle_trace.get("gate_hook_compiler")
        hook_compiler_digest = particle_trace.get(
            "gate_hook_compiler_sha256")
        if hook_compiler is not None or hook_compiler_digest is not None:
            require(
                particle_trace, "gate_hook_compiler", str,
                "native.particle_trace")
            hook_compiler_digest = require(
                particle_trace, "gate_hook_compiler_sha256", str,
                "native.particle_trace")
            if not SHA256_RE.fullmatch(hook_compiler_digest):
                raise ManifestError(
                    "native.particle_trace.gate_hook_compiler_sha256 must be "
                    "lowercase SHA-256")
        for key in ("group_emit_particles_address",
                    "group_emit_one_part_address",
                    "group_emit_one_part_return_address",
                    "particle_consumer_address",
                    "particle_consumer_return_address",
                    "particle_sprite_submit_address",
                    "particle_sprite_submit_return_address",
                    "particle_sprite_expand_address",
                    "particle_sprite_expand_return_address",
                    "particle_sprite_expand_alternate_return_address",
                    "particle_gap_update_address",
                    "particle_gap_factory_return_address",
                    "particle_parameter_factory_address",
                    "vehicle_visual_update_address",
                    "particle_set_active_address",
                    "presentation_timer_manager_address",
                    "crt_rand_address",
                    "crt_getptd_address"):
            address = require(particle_trace, key, str, "native.particle_trace")
            if not PARTICLE_TRACE_ADDRESS_RE.fullmatch(address):
                raise ManifestError(
                    f"native.particle_trace.{key} must be an eight-digit hex address")
        for key in ("birth_trace_capacity", "attach_timeout_seconds"):
            value = require(particle_trace, key, int, "native.particle_trace")
            if value <= 0:
                raise ManifestError(f"native.particle_trace.{key} must be positive")
        output_size = require(
            particle_trace, "particle_consumer_output_size", int,
            "native.particle_trace")
        if output_size != PARTICLE_CONSUMER_OUTPUT_SIZE:
            raise ManifestError(
                "native.particle_trace.particle_consumer_output_size must be 92")
        exact_layout = {
            "particle_sprite_visual_count_offset":
                PARTICLE_SPRITE_VISUAL_COUNT_OFFSET,
            "particle_sprite_visual_points_offset":
                PARTICLE_SPRITE_VISUAL_POINTS_OFFSET,
            "particle_sprite_point_size": PARTICLE_SPRITE_POINT_SIZE,
            "particle_sprite_expand_output_offset":
                PARTICLE_SPRITE_EXPAND_OUTPUT_OFFSET,
            "particle_sprite_vertex_size": PARTICLE_SPRITE_VERTEX_SIZE,
            "particle_sprite_vertex_count": PARTICLE_SPRITE_VERTEX_COUNT,
        }
        for key, expected in exact_layout.items():
            if require(particle_trace, key, int, "native.particle_trace") != expected:
                raise ManifestError(
                    f"native.particle_trace.{key} must be {expected}")

    flare_trace = native.get("flare_trace")
    if flare_trace is not None:
        if not isinstance(flare_trace, dict):
            raise ManifestError("native.flare_trace must be dict")
        require(flare_trace, "hook_compiler", str, "native.flare_trace")
        compiler_digest = require(
            flare_trace, "hook_compiler_sha256", str, "native.flare_trace")
        if not SHA256_RE.fullmatch(compiler_digest):
            raise ManifestError(
                "native.flare_trace.hook_compiler_sha256 must be lowercase SHA-256")
        if require(
                flare_trace, "attach_timeout_seconds", int,
                "native.flare_trace") <= 0:
            raise ManifestError(
                "native.flare_trace.attach_timeout_seconds must be positive")

    vulkan_query_trace = native.get("vulkan_query_trace")
    if vulkan_query_trace is not None:
        if not isinstance(vulkan_query_trace, dict):
            raise ManifestError("native.vulkan_query_trace must be dict")
        require(
            vulkan_query_trace, "compiler", str,
            "native.vulkan_query_trace")
        compiler_digest = require(
            vulkan_query_trace, "compiler_sha256", str,
            "native.vulkan_query_trace")
        if not SHA256_RE.fullmatch(compiler_digest):
            raise ManifestError(
                "native.vulkan_query_trace.compiler_sha256 must be "
                "lowercase SHA-256")

    viewer = require(manifest, "viewer", dict, "manifest")
    commit = require(viewer, "commit", str, "viewer")
    if not re.fullmatch(r"[0-9a-f]{7,40}", commit):
        raise ManifestError("viewer.commit must be a Git object name")
    require(viewer, "binary", str, "viewer")
    binary_digest = require(viewer, "binary_sha256", str, "viewer")
    if not SHA256_RE.fullmatch(binary_digest):
        raise ManifestError("viewer.binary_sha256 must be lowercase SHA-256")
    require(viewer, "arguments", list, "viewer")

    assets = require(manifest, "assets", list, "manifest")
    roles: set[str] = set()
    for index, asset in enumerate(assets):
        if not isinstance(asset, dict):
            raise ManifestError(f"assets[{index}] must be an object")
        roles.add(require(asset, "role", str, f"assets[{index}]"))
        require(asset, "path", str, f"assets[{index}]")
        digest = require(asset, "sha256", str, f"assets[{index}]")
        if not SHA256_RE.fullmatch(digest):
            raise ManifestError(f"assets[{index}].sha256 must be lowercase SHA-256")
    missing_roles = REQUIRED_ASSET_ROLES - roles
    if missing_roles:
        raise ManifestError("assets is missing roles " + ", ".join(sorted(missing_roles)))

    comparison_masks = manifest.get("comparison_masks", [])
    if not isinstance(comparison_masks, list):
        raise ManifestError("manifest.comparison_masks must be list")
    frame_names = {frame["name"] for frame in frames}
    mask_names: set[str] = set()
    for index, mask in enumerate(comparison_masks):
        where = f"comparison_masks[{index}]"
        if not isinstance(mask, dict):
            raise ManifestError(f"{where} must be an object")
        name = require(mask, "name", str, where)
        if not name or name in mask_names:
            raise ManifestError(f"{where}.name must be nonempty and unique")
        mask_names.add(name)
        mask_frame = require(mask, "frame", str, where)
        if mask_frame not in frame_names:
            raise ManifestError(f"{where}.frame must name a timeline frame")
        if not next(frame for frame in frames if frame["name"] == mask_frame).get(
                "compare", True):
            raise ManifestError(f"{where}.frame must name a compared frame")
        if require(mask, "kind", str, where) != "native_renderdoc_draw_delta":
            raise ManifestError(
                f"{where}.kind must be native_renderdoc_draw_delta")
        mask_resolution = require(mask, "resolution", list, where)
        if mask_resolution != resolution:
            raise ManifestError(f"{where}.resolution must match display.resolution")
        spans = mask.get("spans", [])
        rectangles = mask.get("rectangles", [])
        if not isinstance(spans, list):
            raise ManifestError(f"{where}.spans must be list")
        if not isinstance(rectangles, list):
            raise ManifestError(f"{where}.rectangles must be list")
        if not spans and not rectangles:
            raise ManifestError(f"{where} must contain spans or rectangles")
        width, height = resolution
        intervals: list[tuple[int, int, int]] = []
        for span_index, span in enumerate(spans):
            if (not isinstance(span, list) or len(span) != 3 or
                    not all(isinstance(value, int) for value in span)):
                raise ManifestError(
                    f"{where}.spans[{span_index}] must be [row, x_begin, x_end]")
            row, x_begin, x_end = span
            if not (0 <= row < height and 0 <= x_begin < x_end <= width):
                raise ManifestError(f"{where}.spans[{span_index}] is out of bounds")
            intervals.append((row, x_begin, x_end))
        for rectangle_index, rectangle in enumerate(rectangles):
            if (not isinstance(rectangle, list) or len(rectangle) != 4 or
                    not all(isinstance(value, int) for value in rectangle)):
                raise ManifestError(
                    f"{where}.rectangles[{rectangle_index}] must be "
                    "[x_begin, y_begin, x_end, y_end]")
            x_begin, y_begin, x_end, y_end = rectangle
            if not (0 <= x_begin < x_end <= width and
                    0 <= y_begin < y_end <= height):
                raise ManifestError(
                    f"{where}.rectangles[{rectangle_index}] is out of bounds")
            intervals.extend(
                (row, x_begin, x_end) for row in range(y_begin, y_end))
        intervals.sort()
        previous: tuple[int, int, int] | None = None
        for current in intervals:
            if (previous is not None and current[0] == previous[0] and
                    current[1] <= previous[2]):
                raise ManifestError(
                    f"{where} spans and rectangles must be disjoint")
            previous = current
        evidence = require(mask, "native_evidence", dict, where)
        for key in ("capture_sha256", "before_output_sha256", "after_output_sha256"):
            digest = require(evidence, key, str, f"{where}.native_evidence")
            if not SHA256_RE.fullmatch(digest):
                raise ManifestError(
                    f"{where}.native_evidence.{key} must be lowercase SHA-256")
        require(evidence, "pass_index", int, f"{where}.native_evidence")
        require(evidence, "before_pipeline_group", int, f"{where}.native_evidence")
        require(evidence, "after_pipeline_group", int, f"{where}.native_evidence")
        for key in ("state_events", "draw_events"):
            events = require(evidence, key, list, f"{where}.native_evidence")
            if not events or not all(isinstance(event, int) and event >= 0 for event in events):
                raise ManifestError(
                    f"{where}.native_evidence.{key} must contain event numbers")


def roots(repo: pathlib.Path) -> dict[str, str]:
    home = pathlib.Path.home()
    prefix = pathlib.Path(os.environ.get("TMUF_PREFIX", home / "Games/trackmania-united-forever"))
    return {"repo": str(repo), "home": str(home), "tmuf_prefix": str(prefix)}


def expand(value: str, values: dict[str, str]) -> pathlib.Path:
    try:
        return pathlib.Path(value.format_map(values))
    except KeyError as error:
        raise ManifestError(f"unknown path root {error.args[0]!r}") from error


def sha256(path: pathlib.Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def verify_assets(manifest: dict[str, Any], values: dict[str, str]) -> list[dict[str, str]]:
    verified = []
    for asset in manifest["assets"]:
        path = expand(asset["path"], values)
        if not path.is_file():
            raise ManifestError(f"missing {asset['role']}: {path}")
        actual = sha256(path)
        if actual != asset["sha256"]:
            raise ManifestError(
                f"hash mismatch for {asset['role']}: expected {asset['sha256']}, got {actual} ({path})"
            )
        verified.append({"role": asset["role"], "path": str(path), "sha256": actual})
    return verified


def git(repo: pathlib.Path, *arguments: str) -> str:
    completed = subprocess.run(
        ["git", *arguments], cwd=repo, check=True, text=True, stdout=subprocess.PIPE
    )
    return completed.stdout.strip()


def verify_viewer(manifest: dict[str, Any], repo: pathlib.Path, values: dict[str, str]) -> str:
    commit = git(repo, "rev-parse", manifest["viewer"]["commit"])
    viewer = expand(manifest["viewer"]["binary"], values)
    if not viewer.is_file():
        raise ManifestError(f"missing viewer binary: {viewer}")
    actual_digest = sha256(viewer)
    expected_digest = manifest["viewer"]["binary_sha256"]
    if actual_digest != expected_digest:
        raise ManifestError(
            f"viewer binary hash mismatch: expected {expected_digest}, got {actual_digest} ({viewer})"
        )
    return commit


def verify_native_helper(manifest: dict[str, Any], values: dict[str, str]) -> pathlib.Path:
    native = manifest["native"]
    plugin = expand(native["plugin"], values)
    if not plugin.is_file():
        raise ManifestError(f"missing native capture plugin: {plugin}")
    actual = sha256(plugin)
    if actual != native["plugin_sha256"]:
        raise ManifestError(
            f"native capture plugin hash mismatch: expected {native['plugin_sha256']}, "
            f"got {actual} ({plugin})"
        )
    return plugin


def verify_renderdoc(
    manifest: dict[str, Any], values: dict[str, str]
) -> list[dict[str, str]]:
    renderdoc = manifest["renderdoc"]
    verified = []
    for role, digest_key in RENDERDOC_FILES.items():
        path = expand(renderdoc[role], values)
        if not path.is_file():
            raise ManifestError(f"missing RenderDoc {role}: {path}")
        actual = sha256(path)
        if actual != renderdoc[digest_key]:
            raise ManifestError(
                f"RenderDoc {role} hash mismatch: expected {renderdoc[digest_key]}, "
                f"got {actual} ({path})"
            )
        verified.append({"role": role, "path": str(path), "sha256": actual})
    return verified


def select_new_renderdoc_capture(
    captures: set[pathlib.Path], existing: set[pathlib.Path]
) -> pathlib.Path | None:
    added = captures - existing
    if len(added) > 1:
        raise ManifestError(
            "RenderDoc produced multiple captures: "
            + ", ".join(str(path) for path in sorted(added))
        )
    return next(iter(added), None)


def wait_for_renderdoc_capture(
    output: pathlib.Path, existing: set[pathlib.Path], timeout_seconds: int
) -> pathlib.Path:
    deadline = time.monotonic() + timeout_seconds
    candidate: pathlib.Path | None = None
    stable_size: int | None = None
    stable_observations = 0
    while time.monotonic() < deadline:
        current = set(output.glob("native-renderdoc*.rdc"))
        found = select_new_renderdoc_capture(current, existing)
        if found is not None:
            size = found.stat().st_size
            if found == candidate and size == stable_size and size > 0:
                stable_observations += 1
                if stable_observations >= 2:
                    return found
            else:
                candidate = found
                stable_size = size
                stable_observations = 0
        time.sleep(0.1)
    raise ManifestError("RenderDoc did not finish one native capture before timeout")


def renderdoc_capture_frame_index(
    renderdoc: dict[str, Any], frames: list[dict[str, Any]],
) -> int:
    capture_frame = renderdoc.get("capture_frame")
    if capture_frame is None:
        if len(frames) != 1:
            raise ManifestError(
                "multi-frame capture-renderdoc requires renderdoc.capture_frame")
        return 0
    matches = [
        index for index, frame in enumerate(frames)
        if frame["name"] == capture_frame
    ]
    if len(matches) != 1:
        raise ManifestError(
            f"renderdoc.capture_frame {capture_frame!r} matches "
            f"{len(matches)} timeline frames")
    return matches[0]


def trigger_renderdoc_capture(
    repo: pathlib.Path, qrenderdoc: pathlib.Path, process_id: int,
    output: pathlib.Path, environment: dict[str, str],
) -> dict[str, Any]:
    trigger_record = output / "native-renderdoc-trigger.json"
    trigger_log = output / "native-renderdoc-trigger.log"
    trigger_environment = environment.copy()
    trigger_environment["FOREVERVIEWER_RENDERDOC_TARGET_PID"] = str(process_id)
    trigger_environment["FOREVERVIEWER_RENDERDOC_TRIGGER_PATH"] = str(
        trigger_record)
    with trigger_log.open("wb") as stream:
        completed = subprocess.run(
            [str(qrenderdoc), "--python",
             str(repo / "tools/renderdoc_trigger_capture.py")],
            env=trigger_environment, stdout=stream, stderr=subprocess.STDOUT)
    if completed.returncode != 0:
        raise ManifestError(
            "RenderDoc target-control trigger failed: " +
            trigger_log.read_text(encoding="utf-8", errors="replace").strip())
    if not trigger_record.is_file():
        raise ManifestError("RenderDoc target-control trigger produced no record")
    record = json.loads(trigger_record.read_text(encoding="utf-8"))
    if record.get("pid") != process_id:
        raise ManifestError("RenderDoc target-control trigger selected wrong process")
    return {
        **record,
        "log": {"path": str(trigger_log), "sha256": sha256(trigger_log)},
        "record": {
            "path": str(trigger_record), "sha256": sha256(trigger_record)},
        "script": {
            "path": str(repo / "tools/renderdoc_trigger_capture.py"),
            "sha256": sha256(repo / "tools/renderdoc_trigger_capture.py"),
        },
    }


def finalize_renderdoc_passes(metadata_path: pathlib.Path) -> dict[str, Any]:
    try:
        metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise ManifestError(f"cannot read RenderDoc pass metadata: {error}") from error
    if not isinstance(metadata, dict) or metadata.get("schema_version") != 1:
        raise ManifestError("RenderDoc pass metadata has an invalid schema")
    passes = metadata.get("passes")
    if not isinstance(passes, list) or not passes:
        raise ManifestError("RenderDoc pass metadata has no full-resolution passes")
    for index, pass_record in enumerate(passes):
        if not isinstance(pass_record, dict):
            raise ManifestError(f"RenderDoc pass {index} must be an object")
        for key in ("name", "format", "output"):
            require(pass_record, key, str, f"renderdoc.passes[{index}]")
        for key in ("begin_event", "end_event", "resource_id", "width", "height",
                    "samples", "mips", "array_size"):
            require(pass_record, key, int, f"renderdoc.passes[{index}]")
        if pass_record["end_event"] < pass_record["begin_event"]:
            raise ManifestError(f"RenderDoc pass {index} has reversed event bounds")
        output = pathlib.Path(pass_record["output"])
        if not output.is_file():
            raise ManifestError(f"missing RenderDoc pass output: {output}")
        pass_record["output_sha256"] = sha256(output)
        groups = require(
            pass_record, "pipeline_groups", list,
            f"renderdoc.passes[{index}]")
        for group_index, group in enumerate(groups):
            where = f"renderdoc.passes[{index}].pipeline_groups[{group_index}]"
            if not isinstance(group, dict):
                raise ManifestError(f"{where} must be an object")
            require(group, "pipeline", str, where)
            draws = require(group, "draws", list, where)
            pipeline_state = require(group, "pipeline_state", dict, where)
            for key in ("input_assembly", "rasterizer", "depth_stencil"):
                require(pipeline_state, key, dict, f"{where}.pipeline_state")
            require(pipeline_state, "blends", list, f"{where}.pipeline_state")
            if not draws:
                raise ManifestError(f"{where}.draws must not be empty")
            for key in ("state_event", "first_draw_event", "last_draw_event"):
                require(group, key, int, where)
            if not (group["state_event"] <= group["first_draw_event"] <=
                    group["last_draw_event"]):
                raise ManifestError(f"{where} has reversed event bounds")
            for draw_index, draw in enumerate(draws):
                draw_where = f"{where}.draws[{draw_index}]"
                if not isinstance(draw, dict):
                    raise ManifestError(f"{draw_where} must be an object")
                require(draw, "name", str, draw_where)
                for key in ("event", "count", "instances", "base_vertex",
                            "index_offset", "vertex_offset", "instance_offset"):
                    require(draw, key, int, draw_where)
                require(draw, "indexed", bool, draw_where)
                if not (group["first_draw_event"] <= draw["event"] <=
                        group["last_draw_event"]):
                    raise ManifestError(
                        f"{draw_where} falls outside its pipeline group")
                input_buffers = draw.get("input_buffers")
                if input_buffers is not None:
                    if not isinstance(input_buffers, dict):
                        raise ManifestError(f"{draw_where}.input_buffers must be dict")
                    index_buffer = input_buffers.get("index_buffer")
                    if draw["indexed"]:
                        if not isinstance(index_buffer, dict):
                            raise ManifestError(
                                f"{draw_where}.input_buffers.index_buffer "
                                "must be dict")
                        buffers = [index_buffer]
                    else:
                        if index_buffer is not None:
                            raise ManifestError(
                                f"{draw_where}.input_buffers.index_buffer "
                                "must be null for a non-indexed draw")
                        buffers = []
                    buffers.extend(require(
                        input_buffers, "vertex_buffers", list,
                        f"{draw_where}.input_buffers"))
                    for buffer_index, buffer_record in enumerate(buffers):
                        buffer_where = (
                            f"{draw_where}.input_buffers.buffers[{buffer_index}]")
                        if not isinstance(buffer_record, dict):
                            raise ManifestError(f"{buffer_where} must be an object")
                        for key in ("resource_id", "byte_offset", "byte_stride",
                                    "byte_size"):
                            require(buffer_record, key, int, buffer_where)
                        buffer_output = pathlib.Path(require(
                            buffer_record, "output", str, buffer_where))
                        if not buffer_output.is_file():
                            raise ManifestError(
                                f"missing RenderDoc draw input: {buffer_output}")
                        if buffer_output.stat().st_size != buffer_record["byte_size"]:
                            raise ManifestError(
                                f"RenderDoc draw input has wrong size: {buffer_output}")
                        buffer_record["output_sha256"] = sha256(buffer_output)
                descriptors = draw.get("descriptors")
                if descriptors is not None:
                    if not isinstance(descriptors, list):
                        raise ManifestError(f"{draw_where}.descriptors must be list")
                    for descriptor_index, descriptor_record in enumerate(descriptors):
                        descriptor_where = (
                            f"{draw_where}.descriptors[{descriptor_index}]")
                        if not isinstance(descriptor_record, dict):
                            raise ManifestError(f"{descriptor_where} must be an object")
                        for key in ("stage", "type", "descriptor_store",
                                    "byte_offset", "byte_size", "index",
                                    "array_element"):
                            require(descriptor_record, key, int, descriptor_where)
                        require(
                            descriptor_record, "descriptor", dict,
                            descriptor_where)
                        texture_record = descriptor_record.get("texture")
                        if texture_record is None:
                            continue
                        if not isinstance(texture_record, dict):
                            raise ManifestError(
                                f"{descriptor_where}.texture must be an object")
                        for key in ("resource_id", "width", "height", "depth",
                                    "array_size", "samples", "mips"):
                            require(
                                texture_record, key, int,
                                f"{descriptor_where}.texture")
                        require(
                            texture_record, "format", str,
                            f"{descriptor_where}.texture")
                        subresources = require(
                            texture_record, "subresources", list,
                            f"{descriptor_where}.texture")
                        if len(subresources) != texture_record["mips"]:
                            raise ManifestError(
                                f"{descriptor_where}.texture has incomplete mips")
                        for subresource_index, subresource in enumerate(subresources):
                            subresource_where = (
                                f"{descriptor_where}.texture.subresources["
                                f"{subresource_index}]")
                            if not isinstance(subresource, dict):
                                raise ManifestError(
                                    f"{subresource_where} must be an object")
                            require(subresource, "mip", int, subresource_where)
                            byte_size = require(
                                subresource, "byte_size", int,
                                subresource_where)
                            subresource_output = pathlib.Path(require(
                                subresource, "output", str,
                                subresource_where))
                            if not subresource_output.is_file():
                                raise ManifestError(
                                    "missing RenderDoc texture subresource: "
                                    f"{subresource_output}")
                            if subresource_output.stat().st_size != byte_size:
                                raise ManifestError(
                                    "RenderDoc texture subresource has wrong size: "
                                    f"{subresource_output}")
                            subresource["output_sha256"] = sha256(
                                subresource_output)
            group_output = pathlib.Path(require(group, "output", str, where))
            if not group_output.is_file():
                raise ManifestError(
                    f"missing RenderDoc pipeline-group output: {group_output}")
            group["output_sha256"] = sha256(group_output)
    metadata_path.write_text(
        json.dumps(metadata, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return metadata


def bind_particle_expansions_to_renderdoc(
    expansions: list[dict[str, Any]], metadata: dict[str, Any],
) -> list[dict[str, Any]]:
    bindings = []
    for expansion in expansions:
        vertices = bytes.fromhex(expansion["vertices"]["hex"])
        stride = expansion["vertices"]["stride"]
        for pass_index, render_pass in enumerate(metadata["passes"]):
            for group in render_pass.get("pipeline_groups", []):
                for draw in group.get("draws", []):
                    buffers = draw.get("input_buffers", {}).get(
                        "vertex_buffers", [])
                    for vertex_buffer in buffers:
                        if vertex_buffer["byte_stride"] != stride:
                            continue
                        source = pathlib.Path(vertex_buffer["output"]).read_bytes()
                        offset = source.find(vertices)
                        while offset >= 0:
                            if offset % stride == 0:
                                bindings.append({
                                    "particle_expansion_index": expansion["index"],
                                    "sprite_submission_index": expansion[
                                        "sprite_submission_index"],
                                    "completed_birth_index": expansion[
                                        "completed_birth_index"],
                                    "particle_slot_pointer": expansion[
                                        "particle_slot_pointer"],
                                    "particle_slot_sha256": expansion[
                                        "particle_slot_sha256"],
                                    "pass_index": pass_index,
                                    "pass_name": render_pass["name"],
                                    "pipeline": group["pipeline"],
                                    "draw_event": draw["event"],
                                    "vertex_binding": vertex_buffer["binding"],
                                    "extracted_byte_offset": offset,
                                    "source_byte_offset": (
                                        vertex_buffer["byte_offset"] + offset),
                                    "first_vertex": (
                                        vertex_buffer["first_vertex"]
                                        + offset // stride),
                                    "vertex_count": expansion["vertices"]["count"],
                                    "byte_size": len(vertices),
                                })
                            offset = source.find(vertices, offset + 1)
    return bindings


def extract_renderdoc_passes(
    manifest: dict[str, Any], repo: pathlib.Path, output: pathlib.Path,
    native_record: dict[str, Any],
) -> None:
    renderdoc_record = native_record["renderdoc"]
    qrenderdoc = pathlib.Path(next(
        item["path"] for item in renderdoc_record["tools"]
        if item["role"] == "qrenderdoc"))
    capture = pathlib.Path(renderdoc_record["capture"]["path"])
    script = repo / "tools/renderdoc_race_extract.py"
    metadata_path = output / "renderdoc-passes.json"
    log_path = output / "renderdoc-extract.log"
    width, height = manifest["display"]["resolution"]
    environment = os.environ.copy()
    environment.update({
        "QT_QPA_PLATFORM": "offscreen",
        "FOREVERVIEWER_RENDERDOC_CAPTURE_PATH": str(capture),
        "FOREVERVIEWER_RENDERDOC_PASSES_PATH": str(metadata_path),
        "FOREVERVIEWER_RENDERDOC_WIDTH": str(width),
        "FOREVERVIEWER_RENDERDOC_HEIGHT": str(height),
        "FOREVERVIEWER_RENDERDOC_DRAW_INPUT_PIPELINES": json.dumps(
            manifest["renderdoc"]["draw_input_pipelines"]),
    })
    completed = subprocess.run(
        [str(qrenderdoc), "--python", str(script)],
        cwd=repo, env=environment, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )
    log_path.write_text(completed.stdout, encoding="utf-8")
    if completed.returncode != 0:
        raise ManifestError(
            f"RenderDoc pass extraction failed; see {log_path}")
    metadata = finalize_renderdoc_passes(metadata_path)
    renderdoc_record["pass_extraction"] = {
        "script": {"path": str(script), "sha256": sha256(script)},
        "metadata": {"path": str(metadata_path), "sha256": sha256(metadata_path)},
        "log": {"path": str(log_path), "sha256": sha256(log_path)},
        "passes": metadata["passes"],
    }
    particle_trace = native_record.get("particle_trace")
    if particle_trace is not None and not particle_trace.get("gate_clocks_only"):
        capture_boundary_index = renderdoc_record["capture_frame"]["index"]
        completion_boundary_index = particle_trace[
            "renderdoc_completion_boundary_index"]
        boundaries = particle_trace["capture_boundaries"]
        expansion_begin = boundaries[capture_boundary_index][
            "sprite_expansion_prefix_count"]
        expansion_end = boundaries[completion_boundary_index][
            "sprite_expansion_prefix_count"]
        expansions = particle_trace["particle_sprite_expansions"][
            expansion_begin:expansion_end]
        bindings = bind_particle_expansions_to_renderdoc(expansions, metadata)
        matched = {value["particle_expansion_index"] for value in bindings}
        renderdoc_record["particle_vertex_bindings"] = {
            "transfer_boundary_index": capture_boundary_index,
            "completion_boundary_index": completion_boundary_index,
            "expansion_begin": expansion_begin,
            "expansion_end": expansion_end,
            "expansion_count": len(expansions),
            "matched_expansion_count": len(matched),
            "complete_expansion_coverage": len(matched) == len(expansions),
            "unmatched_expansion_indices": [
                value["index"] for value in expansions
                if value["index"] not in matched],
            "bindings": bindings,
        }
    elif particle_trace is not None:
        renderdoc_record["particle_vertex_binding_limitation"] = (
            "In-process birth records share this capture, but do not include "
            "debugger sprite-expansion boundaries; join geometry offline.")
    (output / "native-run.json").write_text(
        json.dumps(native_record, indent=2, sort_keys=True) + "\n", encoding="utf-8")


def receive_line(connection: socket.socket, buffer: bytearray) -> str:
    while True:
        newline = buffer.find(b"\n")
        if newline >= 0:
            line = bytes(buffer[:newline]).decode("ascii")
            del buffer[:newline + 1]
            return line
        chunk = connection.recv(65536)
        if not chunk:
            raise ManifestError("native capture plugin closed the connection")
        buffer.extend(chunk)


def receive_exact(connection: socket.socket, buffer: bytearray, count: int) -> bytes:
    while len(buffer) < count:
        chunk = connection.recv(min(1024 * 1024, count - len(buffer)))
        if not chunk:
            raise ManifestError("native capture plugin closed during frame transfer")
        buffer.extend(chunk)
    result = bytes(buffer[:count])
    del buffer[:count]
    return result


def write_bgra_ppm(path: pathlib.Path, width: int, height: int, pixels: bytes) -> None:
    expected = width * height * 4
    if len(pixels) != expected:
        raise ManifestError(f"BGRA frame has {len(pixels)} bytes, expected {expected}")
    rgb = bytearray(width * height * 3)
    rgb[0::3] = pixels[2::4]
    rgb[1::3] = pixels[1::4]
    rgb[2::3] = pixels[0::4]
    path.write_bytes(f"P6\n{width} {height}\n255\n".encode("ascii") + rgb)


def read_ppm_rgb(path: pathlib.Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    if not data.startswith(b"P6"):
        raise ManifestError(f"{path} is not a binary PPM")
    offset = 2
    tokens: list[bytes] = []
    while len(tokens) < 3:
        while offset < len(data) and data[offset] in b" \t\r\n":
            offset += 1
        if offset < len(data) and data[offset] == ord("#"):
            newline = data.find(b"\n", offset)
            if newline < 0:
                raise ManifestError(f"{path} has an unterminated PPM comment")
            offset = newline + 1
            continue
        end = offset
        while end < len(data) and data[end] not in b" \t\r\n":
            end += 1
        if end == offset:
            raise ManifestError(f"{path} has an incomplete PPM header")
        tokens.append(data[offset:end])
        offset = end
    if offset >= len(data) or data[offset] not in b" \t\r\n":
        raise ManifestError(f"{path} has no PPM pixel separator")
    offset += 1
    try:
        width, height, maximum = (int(token) for token in tokens)
    except ValueError as error:
        raise ManifestError(f"{path} has invalid PPM dimensions") from error
    pixels = data[offset:]
    if width <= 0 or height <= 0 or maximum != 255:
        raise ManifestError(f"{path} has unsupported PPM dimensions or depth")
    if len(pixels) != width * height * 3:
        raise ManifestError(f"{path} has an invalid PPM pixel count")
    return width, height, pixels


def compare_ppm(
    native_path: pathlib.Path, viewer_path: pathlib.Path,
    masks: list[dict[str, Any]],
) -> dict[str, Any]:
    width, height, native = read_ppm_rgb(native_path)
    viewer_width, viewer_height, viewer = read_ppm_rgb(viewer_path)
    if (viewer_width, viewer_height) != (width, height):
        raise ManifestError("native and viewer PPM dimensions differ")
    excluded = bytearray(width * height)
    for mask in masks:
        if mask["resolution"] != [width, height]:
            raise ManifestError("comparison mask resolution differs from captured PPM")
        for row, x_begin, x_end in mask.get("spans", []):
            start = row * width + x_begin
            excluded[start:start + x_end - x_begin] = b"\x01" * (x_end - x_begin)
        for x_begin, y_begin, x_end, y_end in mask.get("rectangles", []):
            for row in range(y_begin, y_end):
                start = row * width + x_begin
                excluded[start:start + x_end - x_begin] = (
                    b"\x01" * (x_end - x_begin))

    native_unmasked = bytearray()
    viewer_unmasked = bytearray()
    different_pixels = 0
    absolute_channel_delta_sum = 0
    maximum_channel_delta = 0
    for pixel_index, masked in enumerate(excluded):
        if masked:
            continue
        byte_index = pixel_index * 3
        native_pixel = native[byte_index:byte_index + 3]
        viewer_pixel = viewer[byte_index:byte_index + 3]
        native_unmasked.extend(native_pixel)
        viewer_unmasked.extend(viewer_pixel)
        deltas = [abs(left - right) for left, right in zip(native_pixel, viewer_pixel)]
        if any(deltas):
            different_pixels += 1
            absolute_channel_delta_sum += sum(deltas)
            maximum_channel_delta = max(maximum_channel_delta, *deltas)
    return {
        "width": width,
        "height": height,
        "masked_pixel_count": sum(excluded),
        "compared_pixel_count": width * height - sum(excluded),
        "different_pixel_count": different_pixels,
        "absolute_channel_delta_sum": absolute_channel_delta_sum,
        "maximum_channel_delta": maximum_channel_delta,
        "native_unmasked_sha256": hashlib.sha256(native_unmasked).hexdigest(),
        "viewer_unmasked_sha256": hashlib.sha256(viewer_unmasked).hexdigest(),
    }


def parse_native_telemetry(line: str) -> dict[str, Any]:
    fields = line.split()
    if len(fields) < 20 or fields[0] != "telemetry":
        raise ManifestError(f"invalid native telemetry: {line!r}")
    try:
        start_numbers = [float(value) for value in fields[1:7]]
        start_input = [int(value) for value in fields[7:10]]
        target_numbers = [float(value) for value in fields[10:16]]
        target_input = [int(value) for value in fields[16:19]]
        event_count = int(fields[19])
        events = None
        if len(fields) != 20:
            if len(fields) != 20 + event_count * 3:
                raise ValueError("input store length differs from count")
            events = [{"time_ms": int(fields[i]), "event_index": int(fields[i + 1]),
                       "value": int(fields[i + 2])} for i in range(20, len(fields), 3)]
    except ValueError as error:
        raise ManifestError(f"invalid native telemetry value: {line!r}") from error

    def sample(numbers: list[float], inputs: list[int]) -> dict[str, Any]:
        return {
            "position": numbers[:3], "linear_speed": numbers[3:],
            "input": {"gas": inputs[0], "steer": inputs[1], "up": bool(inputs[2])},
        }

    result = {
        "start": sample(start_numbers, start_input),
        "target": sample(target_numbers, target_input),
        "target_input_event_count": event_count,
    }
    if events is not None:
        result["target_input_store"] = events
    return result


def verify_expected_native_state(
    frame: dict[str, Any], telemetry: dict[str, Any],
) -> None:
    expected = frame.get("expected_native_state")
    if expected is None:
        return
    target = telemetry["target"]
    actual = {
        "position": target["position"],
        "linear_speed": target["linear_speed"],
        "input": target["input"],
        "input_event_count": telemetry["target_input_event_count"],
    }
    if actual != expected:
        raise ManifestError(
            f"native state diverged at {frame['name']}: "
            f"expected {expected}, got {actual}")


def parse_native_presentation(line: str) -> dict[str, Any]:
    fields = line.split()
    if len(fields) < 6 or fields[0] != "presentation":
        raise ManifestError(f"invalid native presentation: {line!r}")
    try:
        display_speed, previous_race_time, race_time, current_time, count = (
            int(value) for value in fields[1:6])
        render_values = [int(value) for value in fields[6:]]
    except ValueError as error:
        raise ManifestError(f"invalid native presentation value: {line!r}") from error
    if len(render_values) != count * 2:
        raise ManifestError(
            f"native presentation declares {count} renders, "
            f"received {len(render_values) // 2} complete samples")
    render_race_times = render_values[0::2]
    render_plugin_times = render_values[1::2]
    return {
        "display_speed": display_speed,
        "previous_race_time_ms": previous_race_time,
        "race_time_ms": race_time,
        "current_time_ms": current_time,
        "render_race_times_ms": render_race_times,
        "render_plugin_times_ms": render_plugin_times,
    }


def parse_native_camera(line: str) -> dict[str, Any] | None:
    fields = line.split()
    if fields == ["camera", "null"]:
        return None
    if len(fields) != 15 or fields[0] != "camera":
        raise ManifestError(f"invalid native camera telemetry: {line!r}")
    try:
        values = [float(value) for value in fields[2:]]
    except ValueError as error:
        raise ManifestError(f"invalid native camera value: {line!r}") from error
    return {
        "name": fields[1], "fov": values[0], "position": values[1:4],
        "rotation_rows": [values[4:7], values[7:10], values[10:13]],
    }


def parse_native_wheel_physics(line: str) -> list[dict[str, Any]]:
    fields = line.split()
    if len(fields) < 2 or fields[0] != "wheelphysics":
        raise ManifestError(f"invalid native wheel physics: {line!r}")
    try:
        count = int(fields[1])
        values = [int(value) for value in fields[2:]]
    except ValueError as error:
        raise ManifestError(
            f"invalid native wheel physics value: {line!r}") from error
    if count < 0 or len(values) != count * 7:
        raise ManifestError(
            f"native wheel physics declares {count} samples, "
            f"received {len(values) // 7} complete samples")
    samples = []
    for index in range(count):
        offset = index * 7
        race_time, contact_mask, sliding_mask = values[offset:offset + 3]
        if contact_mask & ~0xf or sliding_mask & ~0xf:
            raise ManifestError("native wheel physics mask exceeds four wheels")
        samples.append({
            "race_time_ms": race_time,
            "contact_mask": contact_mask,
            "sliding_mask": sliding_mask,
            "contact_material_ids": values[offset + 3:offset + 7],
        })
    race_times = [sample["race_time_ms"] for sample in samples]
    if any(current - previous != 10
           for previous, current in zip(race_times, race_times[1:])):
        raise ManifestError("native wheel physics samples are not 10 ms ticks")
    return samples


def parse_native_input_history(line: str) -> list[dict[str, Any]]:
    fields = line.split()
    if len(fields) < 2 or fields[0] != "inputhistory":
        raise ManifestError(f"invalid native input history: {line!r}")
    try:
        count = int(fields[1])
        values = [int(value) for value in fields[2:]]
    except ValueError as error:
        raise ManifestError(
            f"invalid native input history value: {line!r}") from error
    if count < 0 or len(values) != count * 5:
        raise ManifestError(
            f"native input history declares {count} samples, "
            f"received {len(values) // 5} complete samples")
    samples = []
    for index in range(count):
        offset = index * 5
        race_time, gas, steer, up, event_count = values[offset:offset + 5]
        if up not in (0, 1) or event_count < 0:
            raise ManifestError("invalid native input history state")
        samples.append({
            "race_time_ms": race_time,
            "gas": gas,
            "steer": steer,
            "up": bool(up),
            "input_event_count": event_count,
        })
    race_times = [sample["race_time_ms"] for sample in samples]
    if any(current - previous != 10
           for previous, current in zip(race_times, race_times[1:])):
        raise ManifestError("native input history samples are not 10 ms ticks")
    return samples


def parse_native_dyna_history(line: str) -> list[dict[str, Any]]:
    fields = line.split()
    if len(fields) < 2 or fields[0] != "dynahistory":
        raise ManifestError(f"invalid native Dyna history: {line!r}")
    try:
        count = int(fields[1])
    except ValueError as error:
        raise ManifestError(
            f"invalid native Dyna history value: {line!r}") from error
    values = fields[2:]
    sample_width = 13
    if count < 0 or len(values) != count * sample_width:
        raise ManifestError(
            f"native Dyna history declares {count} samples, "
            f"received {len(values) // sample_width} complete samples")
    try:
        samples = [{
            "race_time_ms": int(values[index * sample_width]),
            "position": [float(value) for value in
                         values[index * sample_width + 1:
                                index * sample_width + 4]],
            "rotation": [[float(value) for value in
                          values[index * sample_width + row_start:
                                 index * sample_width + row_start + 3]]
                         for row_start in (4, 7, 10)],
        } for index in range(count)]
    except ValueError as error:
        raise ManifestError(
            f"invalid native Dyna history value: {line!r}") from error
    race_times = [sample["race_time_ms"] for sample in samples]
    if any(current - previous != 10
           for previous, current in zip(race_times, race_times[1:])):
        raise ManifestError("native Dyna history samples are not 10 ms ticks")
    return samples


def parse_native_camera_history(line: str) -> list[dict[str, Any]]:
    fields = line.split()
    if len(fields) < 2 or fields[0] != "camerahistory":
        raise ManifestError(f"invalid native camera history: {line!r}")
    try:
        count = int(fields[1])
    except ValueError as error:
        raise ManifestError(
            f"invalid native camera history value: {line!r}") from error
    values = fields[2:]
    sample_width = 13
    if count < 0 or len(values) != count * sample_width:
        raise ManifestError(
            f"native camera history declares {count} samples, "
            f"received {len(values) // sample_width} complete samples")
    try:
        samples = [{
            "race_time_ms": int(values[index * sample_width]),
            "position": [float(value) for value in
                         values[index * sample_width + 1:
                                index * sample_width + 4]],
            "rotation": [[float(value) for value in
                          values[index * sample_width + row_start:
                                 index * sample_width + row_start + 3]]
                         for row_start in (4, 7, 10)],
        } for index in range(count)]
    except ValueError as error:
        raise ManifestError(
            f"invalid native camera history value: {line!r}") from error
    race_times = [sample["race_time_ms"] for sample in samples]
    if any(current < previous
           for previous, current in zip(race_times, race_times[1:])):
        raise ManifestError("native camera history race time moved backwards")
    return samples


def native_command(connection: socket.socket, buffer: bytearray, command: str) -> None:
    connection.sendall((command + "\n").encode("ascii"))
    response = receive_line(connection, buffer)
    if not response.startswith("ok "):
        raise ManifestError(f"native capture plugin rejected {command!r}: {response}")


def enter_native_target_transfer(connection: socket.socket) -> None:
    # The launch deadline bounds only plugin discovery and menu automation.
    # Exact target arrival is simulation-owned; imposing wall time here makes
    # longer sequences fail according to renderer throughput.
    connection.settimeout(None)


def native_capture_request(
    frames: list[dict[str, Any]], renderdoc_time: int | None = None,
    renderdoc_presentation: str = "second",
    particle_clock_ack: bool = False,
) -> str:
    request = "capture " + ",".join(
        str(frame["presentation_time_ms"]) for frame in frames)
    if renderdoc_time is not None:
        request += f";renderdoc={renderdoc_time}"
        if renderdoc_presentation == "first":
            request += ":first"
    if particle_clock_ack:
        request += ";particle-clock-ack"
    return request


def race_interface_visible(manifest: dict[str, Any]) -> bool:
    return manifest["capture"]["target"] == "final"


def viewer_capture_target_arguments(manifest: dict[str, Any]) -> list[str]:
    return [] if race_interface_visible(manifest) else ["--no-hud"]


def captured_particle_presentation_times(
    native_frame: dict[str, Any], target_time_ms: int,
) -> list[int]:
    render_times = native_frame["presentation_telemetry"][
        "render_race_times_ms"]
    if not render_times or render_times[-1] != target_time_ms:
        raise ManifestError(
            "native particle presentation history lacks capture callback")
    return [value for value in render_times[:-1]
            if 0 <= value <= target_time_ms]


def captured_race_hud_presentation_history(
    native_record: dict[str, Any], frame_index: int,
) -> list[tuple[int, int]]:
    frames = native_record["frames"]
    presentation = frames[frame_index]["presentation_telemetry"]
    race_times = presentation["render_race_times_ms"]
    interface_times = presentation["render_plugin_times_ms"]
    if len(race_times) != len(interface_times) or len(race_times) < 2:
        raise ManifestError("native RACE HUD history lacks target paints")
    excluded: set[int] = set()
    for previous in frames[:frame_index + 1]:
        previous_count = len(previous["presentation_telemetry"][
            "render_race_times_ms"])
        if previous_count < 2 or previous_count > len(race_times):
            raise ManifestError(
                "native RACE HUD target history is not cumulative")
        excluded.update((previous_count - 2, previous_count - 1))
    history = [
        (race_time, interface_time)
        for index, (race_time, interface_time) in enumerate(
            zip(race_times, interface_times, strict=True))
        if index not in excluded and race_time != -1
    ]
    if history:
        # Advance the UI clock to the captured target without letting its two
        # transfer-owned warm paints publish a new control state.
        history.append((history[-1][0], interface_times[-1]))
    return history


def wait_for_native_plugin(port: int, timeout_seconds: int) -> socket.socket:
    deadline = time.monotonic() + timeout_seconds
    last_error: OSError | None = None
    while time.monotonic() < deadline:
        try:
            return socket.create_connection(("127.0.0.1", port), timeout=1.0)
        except OSError as error:
            last_error = error
            time.sleep(0.25)
    raise ManifestError(f"native capture plugin did not listen on port {port}: {last_error}")


def wait_for_mapped_process(
    executable: pathlib.Path, timeout_seconds: int,
    proc_root: pathlib.Path = pathlib.Path("/proc"),
    excluded_ids: set[int] | None = None,
) -> int:
    expected = str(executable.resolve())
    deadline = time.monotonic() + timeout_seconds
    while time.monotonic() < deadline:
        for process in proc_root.iterdir():
            if not process.name.isdecimal():
                continue
            if excluded_ids and int(process.name) in excluded_ids:
                continue
            try:
                mappings = (process / "maps").read_text(
                    encoding="utf-8", errors="replace")
            except (FileNotFoundError, PermissionError, ProcessLookupError):
                continue
            if any(line.rstrip().endswith(expected) for line in mappings.splitlines()):
                return int(process.name)
        time.sleep(0.05)
    raise ManifestError(f"native executable was not mapped before timeout: {expected}")


def verify_particle_debugger(
    trace: dict[str, Any], values: dict[str, str],
) -> tuple[pathlib.Path, str]:
    debugger = expand(trace["debugger"], values)
    if not debugger.is_file():
        raise ManifestError(f"missing native particle debugger: {debugger}")
    debugger_digest = sha256(debugger)
    if debugger_digest != trace["debugger_sha256"]:
        raise ManifestError(
            f"native particle debugger hash mismatch: expected "
            f"{trace['debugger_sha256']}, got {debugger_digest}")
    return debugger, debugger_digest


def verify_particle_gate_hook_compiler(
    trace: dict[str, Any], values: dict[str, str],
) -> tuple[pathlib.Path, str]:
    if "gate_hook_compiler" not in trace:
        raise ManifestError(
            "capture-particle-trace --gate-clocks-only requires "
            "native.particle_trace.gate_hook_compiler")
    compiler = expand(trace["gate_hook_compiler"], values)
    if not compiler.is_file():
        raise ManifestError(f"missing particle gate hook compiler: {compiler}")
    compiler_digest = sha256(compiler)
    if compiler_digest != trace["gate_hook_compiler_sha256"]:
        raise ManifestError(
            f"particle gate hook compiler hash mismatch: expected "
            f"{trace['gate_hook_compiler_sha256']}, got {compiler_digest}")
    return compiler, compiler_digest


def verify_flare_hook_compiler(
    trace: dict[str, Any], values: dict[str, str],
) -> tuple[pathlib.Path, str]:
    compiler = expand(trace["hook_compiler"], values)
    if not compiler.is_file():
        raise ManifestError(f"missing native flare hook compiler: {compiler}")
    compiler_digest = sha256(compiler)
    if compiler_digest != trace["hook_compiler_sha256"]:
        raise ManifestError(
            f"native flare hook compiler hash mismatch: expected "
            f"{trace['hook_compiler_sha256']}, got {compiler_digest}")
    return compiler, compiler_digest


def verify_vulkan_query_trace_compiler(
    trace: dict[str, Any], values: dict[str, str],
) -> tuple[pathlib.Path, str]:
    compiler = expand(trace["compiler"], values)
    if not compiler.is_file():
        raise ManifestError(f"missing Vulkan query trace compiler: {compiler}")
    compiler_digest = sha256(compiler)
    if compiler_digest != trace["compiler_sha256"]:
        raise ManifestError(
            f"Vulkan query trace compiler hash mismatch: expected "
            f"{trace['compiler_sha256']}, got {compiler_digest}")
    return compiler, compiler_digest


def particle_trace_gdb_script(
    trace: dict[str, Any], expected_boundaries: int = 1,
    trace_scheduler_calls: bool = False,
) -> str:
    scheduler_address = trace["group_emit_particles_address"]
    group_address = trace["group_emit_one_part_address"]
    group_return_address = trace["group_emit_one_part_return_address"]
    consumer_address = trace["particle_consumer_address"]
    consumer_return_address = trace["particle_consumer_return_address"]
    consumer_output_size = trace["particle_consumer_output_size"]
    sprite_submit_address = trace["particle_sprite_submit_address"]
    sprite_submit_return_address = trace["particle_sprite_submit_return_address"]
    sprite_expand_address = trace["particle_sprite_expand_address"]
    sprite_expand_return_address = trace["particle_sprite_expand_return_address"]
    sprite_expand_alternate_return_address = trace[
        "particle_sprite_expand_alternate_return_address"]
    sprite_count_offset = trace["particle_sprite_visual_count_offset"]
    sprite_points_offset = trace["particle_sprite_visual_points_offset"]
    sprite_point_size = trace["particle_sprite_point_size"]
    sprite_expand_output_offset = trace["particle_sprite_expand_output_offset"]
    sprite_vertex_size = trace["particle_sprite_vertex_size"]
    sprite_vertex_count = trace["particle_sprite_vertex_count"]
    particle_gap_update_address = trace["particle_gap_update_address"]
    particle_gap_factory_return_address = trace[
        "particle_gap_factory_return_address"]
    particle_parameter_factory_address = trace[
        "particle_parameter_factory_address"]
    vehicle_visual_update_address = trace["vehicle_visual_update_address"]
    particle_set_active_address = trace["particle_set_active_address"]
    presentation_timer_manager_address = trace[
        "presentation_timer_manager_address"]
    crt_rand_address = trace["crt_rand_address"]
    getptd_address = trace["crt_getptd_address"]
    birth_capacity = trace["birth_trace_capacity"]
    scheduler_block = ""
    if trace_scheduler_calls:
        scheduler_block = f"""break *{scheduler_address}
commands
  silent
  set $fv_current_scheduler_call = $fv_scheduler_call_count
  printf \"{PARTICLE_TRACE_SCHEDULER_PREFIX} %u 0x%08x %u %u 0x%08x\\n\", $fv_scheduler_call_count, $ecx, *(unsigned int*)($esp+4), *(unsigned int*)($esp+8), *(unsigned int*)$esp
  set $fv_scheduler_call_count = $fv_scheduler_call_count + 1
  continue
end
"""
    birth_breakpoint = 3 if trace_scheduler_calls else 2
    return_breakpoint = birth_breakpoint + 1
    consumer_breakpoint = return_breakpoint + 1
    consumer_return_breakpoint = consumer_breakpoint + 1
    sprite_submit_breakpoint = consumer_return_breakpoint + 1
    sprite_submit_return_breakpoint = sprite_submit_breakpoint + 1
    sprite_expand_breakpoint = sprite_submit_return_breakpoint + 1
    sprite_expand_return_breakpoint = sprite_expand_breakpoint + 1
    sprite_expand_alternate_return_breakpoint = (
        sprite_expand_return_breakpoint + 1)
    particle_gap_update_breakpoint = (
        sprite_expand_alternate_return_breakpoint + 1)
    particle_parameter_factory_breakpoint = particle_gap_update_breakpoint + 1
    crt_rand_breakpoint = particle_parameter_factory_breakpoint + 1
    vehicle_visual_update_breakpoint = crt_rand_breakpoint + 1
    particle_set_active_breakpoint = vehicle_visual_update_breakpoint + 1
    scheduler_disable = "    disable 2\n" if trace_scheduler_calls else ""
    return f"""set pagination off
set confirm off
set debuginfod enabled off
handle SIGUSR1 nostop noprint pass
handle SIGUSR2 nostop noprint pass
handle SIGURG stop noprint nopass
set $fv_birth_count = 0
set $fv_completed_birth_count = 0
set $fv_consumer_count = 0
set $fv_sprite_submit_count = 0
set $fv_sprite_expand_count = 0
set $fv_capture_boundary_count = 0
set $fv_scheduler_call_count = 0
set $fv_current_scheduler_call = -1
set $fv_particle_thread = -1
set $fv_gap_update_count = 0
set $fv_current_gap_update = -1
set $fv_current_gap_update_owner = 0
set $fv_current_gap_update_time = 0
set $fv_parameter_factory_call_count = 0
set $fv_current_parameter_factory_call = -1
set $fv_current_parameter_factory_caller = 0
set $fv_current_parameter_factory_owner = 0
set $fv_current_parameter_factory_source = 0
set $fv_current_parameter_factory_time = 0
set $fv_current_parameter_factory_transform = 0
set $fv_current_gap_entry_index = -1
set $fv_current_gap_entry = 0
set $fv_current_gap_list_head = -1
set $fv_current_gap_slot = 0
set $fv_crt_call_count = 0
set $fv_visual_update_count = 0
set $fv_emitter_active_count = 0
python
fv_particle_slots = []
end
catch signal SIGURG
commands
  silent
  printf \"{PARTICLE_TRACE_CAPTURE_PREFIX} %u %u %u %u %u %u %u %u\\n\", $fv_capture_boundary_count, $fv_scheduler_call_count, $fv_completed_birth_count, $fv_consumer_count, $fv_sprite_submit_count, $fv_sprite_expand_count, $fv_crt_call_count, $fv_emitter_active_count
  python
boundary = int(gdb.parse_and_eval("$fv_capture_boundary_count"))
for index, pointer in enumerate(fv_particle_slots):
    slot = bytes(gdb.selected_inferior().read_memory(pointer, 0x94))
    print(f"{PARTICLE_TRACE_BOUNDARY_SLOT_PREFIX} {{boundary}} {{index}} 0x{{pointer:08x}} {{slot.hex()}}")
  end
  set $fv_capture_boundary_count = $fv_capture_boundary_count + 1
  if $fv_capture_boundary_count == {expected_boundaries}
    disable 1
{scheduler_disable}    disable {birth_breakpoint}
    disable {return_breakpoint}
    disable {consumer_breakpoint}
    disable {consumer_return_breakpoint}
    disable {sprite_submit_breakpoint}
    disable {sprite_submit_return_breakpoint}
    disable {sprite_expand_breakpoint}
    disable {sprite_expand_return_breakpoint}
    disable {sprite_expand_alternate_return_breakpoint}
    disable {particle_gap_update_breakpoint}
    disable {particle_parameter_factory_breakpoint}
    disable {crt_rand_breakpoint}
    disable {vehicle_visual_update_breakpoint}
    disable {particle_set_active_breakpoint}
    detach
    quit
  end
  continue
end
{scheduler_block}break *{group_address}
commands
  silent
  if $fv_birth_count == 0
    set $fv_particle_thread = $_thread
    enable {particle_gap_update_breakpoint} {particle_parameter_factory_breakpoint} {crt_rand_breakpoint} {vehicle_visual_update_breakpoint} {particle_set_active_breakpoint}
  end
  set $fv_ptd = (unsigned int*)((void* (*)()){getptd_address})()
  set $fv_parameters = *(unsigned int*)($esp+16)
  printf \"{PARTICLE_TRACE_PREFIX} %u %d 0x%08x %u %u %u 0x%08x 0x%08x %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\\n\", $fv_birth_count, $fv_current_scheduler_call, $ecx, *(unsigned int*)($esp+4), *(unsigned int*)($esp+8), *(unsigned int*)($esp+12), $fv_parameters, $fv_ptd[5], *(float*)($fv_parameters), *(float*)($fv_parameters+4), *(float*)($fv_parameters+8), *(float*)($fv_parameters+12), *(float*)($fv_parameters+16), *(float*)($fv_parameters+20), *(float*)($fv_parameters+24), *(float*)($fv_parameters+28), *(float*)($fv_parameters+32), *(float*)($fv_parameters+36), *(float*)($fv_parameters+40), *(float*)($fv_parameters+44)
  python
import struct
index = int(gdb.parse_and_eval("$fv_birth_count"))
caller = int(gdb.parse_and_eval("*(unsigned int*)$esp"))
edi = int(gdb.parse_and_eval("$edi"))
esi = int(gdb.parse_and_eval("$esi"))
inferior = gdb.selected_inferior()
try:
    emission_mode = int.from_bytes(bytes(inferior.read_memory(edi + 0x7c, 4)), "little")
    motion_emitter = int.from_bytes(bytes(inferior.read_memory(esi, 4)), "little")
    activation_pending = int.from_bytes(bytes(inferior.read_memory(esi + 0x3c, 4)), "little")
    previous = struct.unpack("<3f", bytes(inferior.read_memory(esi + 0x28, 12)))
    valid = 1
except (gdb.MemoryError, OverflowError):
    emission_mode = 0
    motion_emitter = 0
    activation_pending = 0
    previous = (0.0, 0.0, 0.0)
    valid = 0
print(f"{PARTICLE_TRACE_CONTEXT_PREFIX} {{index}} 0x{{caller:08x}} 0x{{edi:08x}} 0x{{esi:08x}} {{valid}} {{emission_mode}} 0x{{motion_emitter:08x}} {{activation_pending}} {{previous[0]:.9g}} {{previous[1]:.9g}} {{previous[2]:.9g}}")
  end
  set $fv_birth_count = $fv_birth_count + 1
  continue
end
break *{group_return_address}
commands
  silent
  set $fv_ptd = (unsigned int*)((void* (*)()){getptd_address})()
  printf \"{PARTICLE_TRACE_POST_PREFIX} %u 0x%08x\\n\", $fv_completed_birth_count, $fv_ptd[5]
  python
index = int(gdb.parse_and_eval("$fv_completed_birth_count"))
pointer = int(gdb.parse_and_eval("$ebx"))
slot = bytes(gdb.selected_inferior().read_memory(pointer, 0x94))
fv_particle_slots.append(pointer)
print(f"{PARTICLE_TRACE_SLOT_PREFIX} {{index}} 0x{{pointer:08x}} {{slot.hex()}}")
if index == 0:
    gdb.execute("enable {consumer_breakpoint} {consumer_return_breakpoint} {sprite_submit_breakpoint} {sprite_submit_return_breakpoint}")
  end
  set $fv_completed_birth_count = $fv_completed_birth_count + 1
  if $fv_completed_birth_count == {birth_capacity}
    disable {birth_breakpoint}
    disable {return_breakpoint}
  end
  continue
end
break *{consumer_address}
commands
  silent
  set $fv_consumer_time = *(unsigned int*)($esp+4)
  set $fv_consumer_slot = *(unsigned int*)($esp+8)
  set $fv_consumer_output = *(unsigned int*)($esp+16)
  continue
end
break *{consumer_return_address}
commands
  silent
  python
index = int(gdb.parse_and_eval("$fv_consumer_count"))
time = int(gdb.parse_and_eval("$fv_consumer_time"))
pointer = int(gdb.parse_and_eval("$fv_consumer_slot"))
output = int(gdb.parse_and_eval("$fv_consumer_output"))
slot = bytes(gdb.selected_inferior().read_memory(pointer, 0x94))
result = bytes(gdb.selected_inferior().read_memory(output, {consumer_output_size}))
print(f"{PARTICLE_TRACE_CONSUMER_PREFIX} {{index}} {{time}} 0x{{pointer:08x}} {{slot.hex()}} {{result.hex()}}")
  end
  set $fv_consumer_count = $fv_consumer_count + 1
  continue
end
break *{sprite_submit_address}
commands
  silent
  set $fv_sprite_visual = $ecx
  set $fv_sprite_evaluation = $fv_consumer_count - 1
  continue
end
break *{sprite_submit_return_address}
commands
  silent
  python
index = int(gdb.parse_and_eval("$fv_sprite_submit_count"))
evaluation = int(gdb.parse_and_eval("$fv_sprite_evaluation"))
visual = int(gdb.parse_and_eval("$fv_sprite_visual"))
inferior = gdb.selected_inferior()
count = int.from_bytes(bytes(inferior.read_memory(visual + {sprite_count_offset}, 4)), "little")
points = int.from_bytes(bytes(inferior.read_memory(visual + {sprite_points_offset}, 4)), "little")
if count == 0:
    raise gdb.GdbError("particle sprite submission did not append a point")
point_index = count - 1
point = bytes(inferior.read_memory(points + point_index * {sprite_point_size}, {sprite_point_size}))
print(f"{PARTICLE_TRACE_SPRITE_SUBMIT_PREFIX} {{index}} {{evaluation}} 0x{{visual:08x}} 0x{{points:08x}} {{point_index}} {{point.hex()}}")
if index == 0:
    gdb.execute("enable {sprite_expand_breakpoint} {sprite_expand_return_breakpoint} {sprite_expand_alternate_return_breakpoint}")
  end
  set $fv_sprite_submit_count = $fv_sprite_submit_count + 1
  continue
end
break *{sprite_expand_address}
commands
  silent
  set $fv_sprite_expand_builder = $ecx
  set $fv_sprite_expand_point = *(unsigned int*)($esp+4)
  set $fv_sprite_expand_output = *(unsigned int*)($ecx+{sprite_expand_output_offset})
  continue
end
break *{sprite_expand_return_address}
break *{sprite_expand_alternate_return_address}
commands {sprite_expand_return_breakpoint} {sprite_expand_alternate_return_breakpoint}
  silent
  python
index = int(gdb.parse_and_eval("$fv_sprite_expand_count"))
builder = int(gdb.parse_and_eval("$fv_sprite_expand_builder"))
point = int(gdb.parse_and_eval("$fv_sprite_expand_point"))
output = int(gdb.parse_and_eval("$fv_sprite_expand_output"))
inferior = gdb.selected_inferior()
output_after = int.from_bytes(bytes(inferior.read_memory(builder + {sprite_expand_output_offset}, 4)), "little")
point_bytes = bytes(inferior.read_memory(point, {sprite_point_size}))
vertices = bytes(inferior.read_memory(output, {sprite_vertex_size * sprite_vertex_count}))
print(f"{PARTICLE_TRACE_SPRITE_EXPAND_PREFIX} {{index}} 0x{{builder:08x}} 0x{{point:08x}} 0x{{output:08x}} 0x{{output_after:08x}} {{point_bytes.hex()}} {{vertices.hex()}}")
  end
  set $fv_sprite_expand_count = $fv_sprite_expand_count + 1
  continue
end
break *{particle_gap_update_address}
commands
  silent
  if $_thread == $fv_particle_thread
    set $fv_current_gap_update = $fv_gap_update_count
    set $fv_current_gap_update_owner = $ecx
    set $fv_current_gap_update_time = *(unsigned int*)($esp+4)
    set $fv_gap_update_count = $fv_gap_update_count + 1
  end
  continue
end
break *{particle_parameter_factory_address}
commands
  silent
  if $_thread == $fv_particle_thread
    set $fv_current_parameter_factory_call = $fv_parameter_factory_call_count
    set $fv_current_parameter_factory_caller = *(unsigned int*)$esp
    set $fv_current_parameter_factory_owner = $ecx
    set $fv_current_parameter_factory_source = *(unsigned int*)($esp+8)
    set $fv_current_parameter_factory_time = *(unsigned int*)($esp+12)
    set $fv_current_parameter_factory_transform = *(unsigned int*)($esp+16)
    set $fv_current_gap_entry_index = -1
    set $fv_current_gap_entry = 0
    set $fv_current_gap_list_head = -1
    set $fv_current_gap_slot = 0
    if *(unsigned int*)$esp == {particle_gap_factory_return_address}
      set $fv_current_gap_entry_index = *(unsigned int*)($esp+0x3c)
      set $fv_current_gap_entry = *(unsigned int*)($esp+0x58)
      set $fv_current_gap_list_head = $edi
      set $fv_current_gap_slot = $ebx
    end
    set $fv_parameter_factory_call_count = $fv_parameter_factory_call_count + 1
  end
  continue
end
break *{crt_rand_address}
commands
  silent
  if $_thread == $fv_particle_thread
    set $fv_ptd = (unsigned int*)((void* (*)()){getptd_address})()
    printf \"{PARTICLE_TRACE_CRT_CALL_PREFIX} %u %u 0x%08x %u %u 0x%08x %u 0x%08x %u 0x%08x 0x%08x 0x%08x %u 0x%08x 0x%08x 0x%08x\\n\", $fv_crt_call_count, $fv_current_gap_update, $fv_current_gap_update_owner, $fv_current_gap_update_time, $fv_current_parameter_factory_call, $fv_current_parameter_factory_caller, $fv_current_gap_entry_index, $fv_current_gap_entry, $fv_current_gap_list_head, $fv_current_gap_slot, $fv_current_parameter_factory_owner, $fv_current_parameter_factory_source, $fv_current_parameter_factory_time, $fv_current_parameter_factory_transform, *(unsigned int*)$esp, $fv_ptd[5]
    set $fv_crt_call_count = $fv_crt_call_count + 1
  end
  continue
end
break *{vehicle_visual_update_address}
commands
  silent
  if $_thread == $fv_particle_thread
    set $fv_visual_update_count = $fv_visual_update_count + 1
  end
  continue
end
break *{particle_set_active_address}
commands
  silent
  if $_thread == $fv_particle_thread
    if *(unsigned int*)$esp == 0x007cc33a
      set $fv_active_definition = *(unsigned int*)($esp+0x28)
      set $fv_sample_window = *(unsigned int*)($ebp+0x28)
      set $fv_timer_owner = *(unsigned int*){presentation_timer_manager_address}
      set $fv_timer = *(unsigned int*)($fv_timer_owner+0x14)
      if $fv_timer == 0
        set $fv_timer = $fv_timer_owner+0xa0
      end
      printf "{PARTICLE_TRACE_EMITTER_ACTIVE_PREFIX} %u %u 0x%08x 0x%08x 0x%08x %u %u %u %u %u %u %u\\n", $fv_emitter_active_count, $fv_visual_update_count, $ebp, $fv_active_definition, $ecx, *(unsigned int*)($fv_active_definition+0x14), *(unsigned int*)($fv_active_definition+0x30), *(unsigned int*)($esp+4), *(unsigned int*)($fv_timer+0x14), *(unsigned int*)($fv_sample_window+0x48), *(unsigned int*)($fv_sample_window+0x4c), *(unsigned int*)($fv_sample_window+0x18)
      set $fv_emitter_active_count = $fv_emitter_active_count + 1
    end
  end
  continue
end
disable {consumer_breakpoint} {consumer_return_breakpoint}
disable {sprite_submit_breakpoint} {sprite_submit_return_breakpoint}
disable {sprite_expand_breakpoint} {sprite_expand_return_breakpoint}
disable {sprite_expand_alternate_return_breakpoint}
disable {particle_gap_update_breakpoint}
disable {particle_parameter_factory_breakpoint}
disable {crt_rand_breakpoint}
disable {vehicle_visual_update_breakpoint}
disable {particle_set_active_breakpoint}
continue
"""


def msvc_crt_call_count(before: str, after: str, maximum_calls: int = 256) -> int:
    state = int(before, 16)
    target = int(after, 16)
    for count in range(1, maximum_calls + 1):
        state = (state * 214013 + 2531011) & 0xffffffff
        if state == target:
            return count
    raise ManifestError(
        f"particle CRT state {after} is not reachable from {before} "
        f"within {maximum_calls} calls")


def parse_particle_crt_calls(text: str) -> list[dict[str, Any]]:
    pattern = re.compile(
        rf"^{PARTICLE_TRACE_CRT_CALL_PREFIX} (\d+) "
        r"(\d+) (0x[0-9a-f]{8}) (\d+) "
        r"(\d+) (0x[0-9a-f]{8}) "
        r"(\d+) (0x[0-9a-f]{8}) (\d+) (0x[0-9a-f]{8}) "
        r"(0x[0-9a-f]{8}) (0x[0-9a-f]{8}) (\d+) "
        r"(0x[0-9a-f]{8}) (0x[0-9a-f]{8}) "
        r"(0x[0-9a-f]{8})$")
    calls = []
    for line in text.splitlines():
        match = pattern.fullmatch(line)
        if match is None:
            continue
        (index, gap_update_index, gap_update_owner, gap_update_time,
         parameter_factory_call_index, parameter_factory_caller,
         gap_entry_index, gap_entry, gap_list_head, gap_slot,
         parameter_factory_owner, parameter_factory_source,
         parameter_factory_time,
         parameter_factory_transform, caller, state_before) = match.groups()
        calls.append({
            "index": int(index),
            "gap_update_index": (
                None if int(gap_update_index) == 0xffffffff
                else int(gap_update_index)),
            "gap_update_owner": (
                None if gap_update_owner == "0x00000000"
                else gap_update_owner),
            "gap_update_time_ms": int(gap_update_time),
            "parameter_factory_call_index": int(parameter_factory_call_index),
            "parameter_factory_caller": parameter_factory_caller,
            "gap_entry_index": (
                None if int(gap_entry_index) == 0xffffffff
                else int(gap_entry_index)),
            "gap_entry": None if gap_entry == "0x00000000" else gap_entry,
            "gap_list_head": (
                None if int(gap_list_head) == 0xffffffff
                else int(gap_list_head)),
            "gap_slot": None if gap_slot == "0x00000000" else gap_slot,
            "parameter_factory_owner": parameter_factory_owner,
            "parameter_factory_source": parameter_factory_source,
            "parameter_factory_time_ms": int(parameter_factory_time),
            "parameter_factory_transform": parameter_factory_transform,
            "caller": caller,
            "state_before": state_before,
        })
    if [call["index"] for call in calls] != list(range(len(calls))):
        raise ManifestError("particle CRT call trace is not contiguous")
    for before, after in zip(calls, calls[1:]):
        expected = (
            int(before["state_before"], 16) * 214013 + 2531011
        ) & 0xffffffff
        if int(after["state_before"], 16) != expected:
            raise ManifestError("particle CRT call state sequence is not contiguous")
    factory_indices = [
        call["parameter_factory_call_index"] for call in calls]
    if factory_indices != sorted(factory_indices):
        raise ManifestError("particle parameter factory trace is not ordered")
    if sorted(set(factory_indices)) != list(
            range(max(factory_indices, default=-1) + 1)):
        raise ManifestError("particle parameter factory trace is not contiguous")
    return calls


def parse_particle_emitter_activations(text: str) -> list[dict[str, Any]]:
    pattern = re.compile(
        rf"^{PARTICLE_TRACE_EMITTER_ACTIVE_PREFIX} (\d+) (\d+) "
        r"(0x[0-9a-f]{8}) (0x[0-9a-f]{8}) (0x[0-9a-f]{8}) "
        r"(\d+) (\d+) ([01]) (\d+) (\d+) (\d+) (\d+)$")
    activations = []
    for line in text.splitlines():
        match = pattern.fullmatch(line)
        if match is None:
            continue
        (index, visual_update_index, vehicle, definition, emitter,
         definition_kind, wheel_index, active, visual_time,
         state_sample_time, prediction_sample_time, sample_flags) = (
             match.groups())
        activations.append({
            "index": int(index),
            "visual_update_index": int(visual_update_index),
            "vehicle": vehicle,
            "definition": definition,
            "emitter": emitter,
            "definition_kind": int(definition_kind),
            "wheel_index": int(wheel_index),
            "active": bool(int(active)),
            "visual_time_ms": int(visual_time),
            "state_sample_time_ms": int(state_sample_time),
            "prediction_sample_time_ms": int(prediction_sample_time),
            "sample_window_flags": int(sample_flags),
        })
    if [entry["index"] for entry in activations] != list(
            range(len(activations))):
        raise ManifestError("particle emitter activation trace is not contiguous")
    update_indices = [entry["visual_update_index"] for entry in activations]
    if update_indices != sorted(update_indices):
        raise ManifestError("particle emitter activation updates are not ordered")
    clocks_by_update = {}
    for entry in activations:
        clocks = (entry["visual_time_ms"], entry["state_sample_time_ms"],
                  entry["prediction_sample_time_ms"], entry["sample_window_flags"])
        if clocks_by_update.setdefault(entry["visual_update_index"], clocks) != clocks:
            raise ManifestError(
                "particle emitter activation update has inconsistent clocks")
    return activations


def parse_particle_random_states(text: str) -> list[dict[str, Any]]:
    pattern = re.compile(
        rf"^{PARTICLE_TRACE_RANDOM_STATE_PREFIX} (\d+) (0x[0-9a-f]{{8}})"
        rf"(?: (0x[0-9a-f]{{8}})(?: (0x[0-9a-f]{{8}})"
        rf" (0x[0-9a-f]{{8}}))?)?$")
    states = []
    for line in text.splitlines():
        match = pattern.fullmatch(line)
        if match is not None:
            index, state, group, owner, argument = match.groups()
            entry = {"index": int(index), "state_before_birth": state}
            if group is not None:
                # Historical field name: this is saved caller ESI at entry,
                # not SGroup or the viewer's decoded particle-model index.
                entry["capture_group_object"] = group
                entry["global_birth_order"] = True
            if owner is not None:
                entry["owner"] = owner
                entry["argument"] = argument
            states.append(entry)
    if [entry["index"] for entry in states] != list(range(len(states))):
        raise ManifestError("particle random-state trace is not contiguous")
    return states


def parse_particle_group_stats(text: str) -> list[dict[str, Any]]:
    records = []
    for line in text.splitlines():
        if not line.startswith("FV_PARTICLE_GROUP_STATS "):
            continue
        fields = line.split()
        if len(fields) != 16:
            raise ManifestError("particle group statistics have an invalid field count")
        def binary32(word):
            return struct.unpack("<f", struct.pack("<I", int(word, 16)))[0]
        records.append({
            "index": int(fields[1]), "group": fields[2], "type": fields[3],
            "emitter": int(fields[4]), "birth_clock_ms": int(fields[5]),
            "capacity": int(fields[6]), "alive_before_birth": int(fields[7]),
            "emission_mode": int(fields[8]), "life_mean": binary32(fields[9]),
            "life_spread": binary32(fields[10]), "distance": binary32(fields[11]),
            "emitter_position": [binary32(word) for word in fields[12:15]],
            "emitter_intensity": binary32(fields[15]),
        })
    if [record["index"] for record in records] != list(range(len(records))):
        raise ManifestError("particle group statistics are not contiguous")
    return records


def parse_particle_birth_params(text: str) -> list[dict[str, Any]]:
    records = []
    for line in text.splitlines():
        if not line.startswith("FV_PARTICLE_BIRTH_PARAMS "):
            continue
        fields = line.split()
        if (len(fields) != 39 or not fields[1].isdigit() or
                any(re.fullmatch(r"[0-9a-f]{8}", word) is None
                    for word in fields[2:])):
            raise ManifestError("particle birth parameters have an invalid record")
        records.append({"index": int(fields[1]), "part_words_hex": fields[2:]})
    if [record["index"] for record in records] != list(range(len(records))):
        raise ManifestError("particle birth parameters are not contiguous")
    return records


def parse_particle_draw_updates(text: str) -> list[dict[str, Any]]:
    records = []
    for line in text.splitlines():
        if not line.startswith("FV_PARTICLE_DRAW_UPDATE "):
            continue
        fields = line.split()
        if (len(fields) != 6 or re.fullmatch(r"[0-9a-f]{8}", fields[1]) is None or
                any(not word.isdigit() for word in fields[2:])):
            raise ManifestError("particle draw update has an invalid record")
        records.append(dict(group="0x" + fields[1], clock_ms=int(fields[2]),
                            capacity=int(fields[3]), emission_mode=int(fields[4]),
                            type_word_10=int(fields[5])))
    return records


def particle_random_checkpoint(states: list[dict[str, Any]]) -> str:
    if not states:
        raise ManifestError("particle random-state trace has no checkpoint")
    call_count = states[-1]["index"] * 10
    return f"{call_count}:{states[-1]['state_before_birth']}"


def particle_random_birth_state_stream(
    states: list[dict[str, Any]],
) -> str | None:
    if not states:
        return None
    if [entry["index"] for entry in states] != list(range(len(states))):
        raise ManifestError("particle birth-state stream is not contiguous")
    grouped = all("group_index" in entry for entry in states)
    return ",".join(
        ((f"{entry['group_index']}/{entry['emitter_index']}:"
          if grouped and "emitter_index" in entry else
          (f"{entry['group_index']}:" if grouped else
           ("*:" if entry.get("global_birth_order") else ""))) +
         entry["state_before_birth"])
        for entry in states)


def viewer_particle_random_birth_state_arguments(
    stream: str | None,
    overrides: str | None = None,
) -> list[str]:
    arguments = []
    if stream is not None:
        arguments.extend(["--particle-random-states-before-birth", stream])
    if overrides is not None:
        arguments.extend([
            "--particle-random-birth-state-overrides", overrides])
    return arguments


def particle_trace_random_birth_states(
    trace: dict[str, Any],
) -> list[dict[str, Any]]:
    states = trace.get("particle_random_states")
    if states:
        return states
    births = trace.get("births", [])
    distance_groups = {
        birth["group_index"] for birth in births
        if birth.get("emission_mode") == 4
    }
    return [{
        "index": birth["index"],
        "group_index": birth["group_index"],
        **({"emitter_index": birth["emitter_index"]}
           if birth["group_index"] in distance_groups and
           birth.get("emitter_index") is not None else {}),
        "state_before_birth": birth["crt_seed_before_birth"],
    } for birth in births]


def particle_mark_gate_updates(
    activations: list[dict[str, Any]],
    *, allow_trailing_partial: bool = False,
) -> list[dict[str, Any]]:
    groups: dict[int, list[dict[str, Any]]] = {}
    for activation in activations:
        groups.setdefault(activation["visual_update_index"], []).append(
            activation)
    updates = []
    for update_index, values in sorted(groups.items()):
        if len(values) != 18:
            # An in-process log snapshot may stop between the final update's
            # individual WriteFile calls. Keep its raw activations, but do not
            # publish that incomplete update as a completed mark-gate batch.
            if (allow_trailing_partial and update_index == max(groups) and
                    0 < len(values) < 18):
                continue
            raise ManifestError(
                f"native particle gate update {update_index} has "
                f"{len(values)} activations, expected 18")
        wheel_order = [value["wheel_index"] for value in values[:4]]
        if wheel_order != [0, 1, 2, 3]:
            raise ManifestError(
                f"native particle mark update {update_index} has wheel order "
                f"{wheel_order}, expected [0, 1, 2, 3]")
        updates.append({
            "visual_update_index": update_index,
            "vehicle": values[0]["vehicle"],
            "visual_time_ms": values[0]["visual_time_ms"],
            "state_sample_time_ms": values[0]["state_sample_time_ms"],
            "active_wheels": [
                value["wheel_index"] for value in values[:4]
                if value["active"]],
        })
    return updates


def bind_particle_crt_calls_to_births(
    calls: list[dict[str, Any]], births: list[dict[str, Any]],
) -> None:
    indices = {call["state_before"]: call["index"] for call in calls}
    if len(indices) != len(calls):
        raise ManifestError("particle CRT call trace repeats a state")
    for birth in births:
        index = indices.get(birth["crt_seed_before_birth"])
        if index is None:
            raise ManifestError("particle birth has no matching CRT call")
        call_count = birth["crt_calls"]
        if index + call_count > len(calls):
            raise ManifestError("particle birth extends beyond the CRT call trace")
        state = int(calls[index + call_count - 1]["state_before"], 16)
        state = (state * 214013 + 2531011) & 0xffffffff
        if state != int(birth["crt_seed_after_birth"], 16):
            raise ManifestError("particle birth does not match its CRT call range")
        factory_indices = {
            call["parameter_factory_call_index"]
            for call in calls[index:index + call_count]
        }
        if len(factory_indices) != 1:
            raise ManifestError(
                "particle birth spans multiple parameter factory calls")
        birth["crt_call_index_before_birth"] = index
        birth["parameter_factory_call_index"] = factory_indices.pop()
        birth["parameter_factory_caller"] = calls[index][
            "parameter_factory_caller"]
        birth["parameter_factory_owner"] = calls[index][
            "parameter_factory_owner"]
        birth["parameter_factory_source"] = calls[index][
            "parameter_factory_source"]
        birth["parameter_factory_time_ms"] = calls[index][
            "parameter_factory_time_ms"]
        birth["parameter_factory_transform"] = calls[index][
            "parameter_factory_transform"]


def parse_particle_scheduler_trace(text: str) -> list[dict[str, Any]]:
    pattern = re.compile(
        rf"^{PARTICLE_TRACE_SCHEDULER_PREFIX} (\d+) (0x[0-9a-f]{{8}}) "
        r"(\d+) (\d+) (0x[0-9a-f]{8})$")
    calls = []
    for line in text.splitlines():
        match = pattern.fullmatch(line)
        if match is None:
            continue
        index, owner, group, visual_time, caller = match.groups()
        calls.append({
            "index": int(index), "owner": owner,
            "group_index": int(group), "visual_time_ms": int(visual_time),
            "caller": caller,
        })
    if [call["index"] for call in calls] != list(range(len(calls))):
        raise ManifestError("particle scheduler trace is not contiguous")
    return calls


def parse_particle_capture_boundaries(
    text: str, expected_boundaries: int,
) -> list[dict[str, int]]:
    pattern = re.compile(
        rf"^{PARTICLE_TRACE_CAPTURE_PREFIX} "
        r"(\d+) (\d+) (\d+) (\d+) (\d+) (\d+) (\d+) (\d+)$")
    boundaries = []
    for line in text.splitlines():
        match = pattern.fullmatch(line)
        if match is None:
            continue
        (index, scheduler_call_count, completed_birth_count,
         consumer_count, sprite_submit_count, sprite_expand_count,
         crt_call_count, emitter_active_count) = match.groups()
        boundaries.append({
            "index": int(index),
            "scheduler_call_count": int(scheduler_call_count),
            "completed_prefix_birth_count": int(completed_birth_count),
            "evaluated_particle_prefix_count": int(consumer_count),
            "sprite_submission_prefix_count": int(sprite_submit_count),
            "sprite_expansion_prefix_count": int(sprite_expand_count),
            "crt_call_prefix_count": int(crt_call_count),
            "emitter_activation_prefix_count": int(emitter_active_count),
        })
    if [value["index"] for value in boundaries] != list(
            range(expected_boundaries)):
        raise ManifestError(
            f"particle trace captured {len(boundaries)} ordered capture "
            f"boundaries, expected {expected_boundaries}")
    return boundaries


def attach_particle_boundary_slots(
    text: str, boundaries: list[dict[str, Any]],
) -> None:
    pattern = re.compile(
        rf"^{PARTICLE_TRACE_BOUNDARY_SLOT_PREFIX} (\d+) (\d+) "
        r"(0x[0-9a-f]{8}) ([0-9a-f]{296})$")
    slots: dict[int, dict[int, tuple[str, str]]] = {}
    for line in text.splitlines():
        match = pattern.fullmatch(line)
        if match is None:
            continue
        boundary, index, pointer, slot_hex = match.groups()
        slots.setdefault(int(boundary), {})[int(index)] = (pointer, slot_hex)
    for boundary in boundaries:
        expected = boundary["completed_prefix_birth_count"]
        captured = slots.get(boundary["index"], {})
        if sorted(captured) != list(range(expected)):
            raise ManifestError(
                f"particle capture boundary {boundary['index']} has "
                f"{len(captured)} completed slots, expected {expected}")
        boundary["particle_slots"] = [{
            "pointer": captured[index][0],
            "size": len(bytes.fromhex(captured[index][1])),
            "hex": captured[index][1],
        } for index in range(expected)]


def parse_particle_trace(text: str, expected_births: int) -> list[dict[str, Any]]:
    pattern = re.compile(
        rf"^{PARTICLE_TRACE_PREFIX} (\d+) (-?\d+) (0x[0-9a-f]{{8}}) (\d+) (\d+) "
        r"(\d+) (0x[0-9a-f]{8}) (0x[0-9a-f]{8})"
        + r"((?: [-+0-9.e]+){12})$")
    context_pattern = re.compile(
        rf"^{PARTICLE_TRACE_CONTEXT_PREFIX} (\d+) "
        r"(0x[0-9a-f]{8}) (0x[0-9a-f]{8}) (0x[0-9a-f]{8}) "
        r"([01]) (\d+) (0x[0-9a-f]{8}) (\d+)"
        r"((?: [-+0-9.e]+){3})$")
    post_pattern = re.compile(
        rf"^{PARTICLE_TRACE_POST_PREFIX} (\d+) (0x[0-9a-f]{{8}})$")
    slot_pattern = re.compile(
        rf"^{PARTICLE_TRACE_SLOT_PREFIX} (\d+) (0x[0-9a-f]{{8}}) "
        r"([0-9a-f]{296})$")
    births = []
    post_seeds: dict[int, str] = {}
    particle_slots: dict[int, tuple[str, str]] = {}
    contexts: dict[int, dict[str, Any]] = {}
    for line in text.splitlines():
        match = pattern.fullmatch(line)
        if match is not None:
            (index, scheduler_call, owner, group, emitter, birth_time,
             parameters, seed, transform_text) = match.groups()
            scheduler_call_index = int(scheduler_call)
            births.append({
                "index": int(index),
                "scheduler_call_index": (
                    scheduler_call_index if scheduler_call_index >= 0 else None),
                "owner": owner,
                "group_index": int(group), "emitter_index": int(emitter),
                "birth_time_ms": int(birth_time), "parameters": parameters,
                "emitter_transform": [
                    float(value) for value in transform_text.split()],
                "crt_seed_before_birth": seed,
            })
            continue
        context_match = context_pattern.fullmatch(line)
        if context_match is not None:
            (index, caller, edi, esi, valid, emission_mode, motion_emitter,
             activation_pending, previous_position_text) = context_match.groups()
            context_valid = bool(int(valid))
            contexts[int(index)] = {
                "caller": caller,
                "caller_edi": edi,
                "caller_esi": esi,
                "caller_context_valid": context_valid,
                "emission_mode": int(emission_mode) if context_valid else None,
                "motion_emitter": motion_emitter if context_valid else None,
                "activation_pending": (
                    bool(int(activation_pending)) if context_valid else None),
                "previous_emitter_position": (
                    [float(value) for value in previous_position_text.split()]
                    if context_valid else None),
            }
            continue
        post_match = post_pattern.fullmatch(line)
        if post_match is not None:
            index, seed = post_match.groups()
            post_seeds[int(index)] = seed
            continue
        slot_match = slot_pattern.fullmatch(line)
        if slot_match is not None:
            index, pointer, slot_hex = slot_match.groups()
            particle_slots[int(index)] = (pointer, slot_hex)
    if [birth["index"] for birth in births] != list(range(expected_births)):
        raise ManifestError(
            f"particle trace captured {len(births)} ordered births, "
            f"expected {expected_births}")
    if sorted(post_seeds) != list(range(expected_births)):
        raise ManifestError(
            f"particle trace completed {len(post_seeds)} ordered births, "
            f"expected {expected_births}")
    if sorted(particle_slots) != list(range(expected_births)):
        raise ManifestError(
            f"particle trace captured {len(particle_slots)} completed slots, "
            f"expected {expected_births}")
    if sorted(contexts) != list(range(expected_births)):
        raise ManifestError(
            f"particle trace captured {len(contexts)} ordered birth contexts, "
            f"expected {expected_births}")
    for birth in births:
        birth.update(contexts[birth["index"]])
        after = post_seeds[birth["index"]]
        birth["crt_seed_after_birth"] = after
        birth["crt_calls"] = msvc_crt_call_count(
            birth["crt_seed_before_birth"], after)
        pointer, slot_hex = particle_slots[birth["index"]]
        birth["particle_slot"] = {
            "pointer": pointer,
            "size": len(bytes.fromhex(slot_hex)),
            "hex": slot_hex,
        }
    return births


def parse_particle_consumers(
    text: str, expected_consumers: int, output_size: int,
) -> list[dict[str, Any]]:
    pattern = re.compile(
        rf"^{PARTICLE_TRACE_CONSUMER_PREFIX} (\d+) (\d+) "
        rf"(0x[0-9a-f]{{8}}) ([0-9a-f]{{296}}) "
        rf"([0-9a-f]{{{output_size * 2}}})$")
    consumers = []
    for line in text.splitlines():
        match = pattern.fullmatch(line)
        if match is None:
            continue
        index, visual_time, pointer, slot_hex, output_hex = match.groups()
        consumers.append({
            "index": int(index),
            "visual_time_ms": int(visual_time),
            "particle_slot": {
                "pointer": pointer,
                "size": len(bytes.fromhex(slot_hex)),
                "hex": slot_hex,
            },
            "evaluated_state": {
                "size": len(bytes.fromhex(output_hex)),
                "hex": output_hex,
            },
        })
    if [value["index"] for value in consumers] != list(
            range(expected_consumers)):
        raise ManifestError(
            f"particle trace captured {len(consumers)} ordered consumer "
            f"evaluations, expected {expected_consumers}")
    return consumers


def bind_particle_evaluations_to_births(
    evaluations: list[dict[str, Any]], births: list[dict[str, Any]],
) -> None:
    for evaluation in evaluations:
        slot = evaluation["particle_slot"]
        evaluation["particle_slot_pointer"] = slot["pointer"]
        evaluation["particle_slot_sha256"] = hashlib.sha256(
            bytes.fromhex(slot["hex"])).hexdigest()
        matches = [
            birth for birth in births
            if birth["particle_slot"]["pointer"] == slot["pointer"]
            and particle_birth_payload(
                birth["particle_slot"]["hex"])
            == particle_birth_payload(slot["hex"])
        ]
        evaluation["completed_birth_index"] = (
            matches[-1]["index"] if matches else None)
        evaluation["birth_slot_bookkeeping"] = (
            particle_slot_bookkeeping_transition(
                matches[-1]["particle_slot"]["hex"], slot["hex"])
            if matches else None)


def particle_birth_payload(slot_hex: str) -> bytes:
    slot = bytes.fromhex(slot_hex)
    if len(slot) != PARTICLE_SLOT_SIZE:
        raise ManifestError(
            f"particle slot is {len(slot)} bytes, expected {PARTICLE_SLOT_SIZE}")
    return b"".join((
        slot[:PARTICLE_SLOT_NEXT_INDEX_OFFSET],
        slot[PARTICLE_SLOT_NEXT_INDEX_OFFSET + 4:PARTICLE_SLOT_TAIL_FLAG_OFFSET],
        slot[PARTICLE_SLOT_TAIL_FLAG_OFFSET + 4:],
    ))


def particle_slot_bookkeeping_transition(
    birth_hex: str, evaluation_hex: str,
) -> list[dict[str, Any]]:
    birth = bytes.fromhex(birth_hex)
    evaluation = bytes.fromhex(evaluation_hex)
    return [{
        "offset": offset,
        "birth_value": int.from_bytes(birth[offset:offset + 4], "little"),
        "evaluation_value": int.from_bytes(
            evaluation[offset:offset + 4], "little"),
    } for offset in (
        PARTICLE_SLOT_NEXT_INDEX_OFFSET, PARTICLE_SLOT_TAIL_FLAG_OFFSET)]


def parse_particle_sprite_submissions(
    text: str, expected_submissions: int, point_size: int,
) -> list[dict[str, Any]]:
    pattern = re.compile(
        rf"^{PARTICLE_TRACE_SPRITE_SUBMIT_PREFIX} (\d+) (\d+) "
        rf"(0x[0-9a-f]{{8}}) (0x[0-9a-f]{{8}}) (\d+) "
        rf"([0-9a-f]{{{point_size * 2}}})$")
    submissions = []
    for line in text.splitlines():
        match = pattern.fullmatch(line)
        if match is None:
            continue
        (index, evaluation, visual, points, point_index,
         point_hex) = match.groups()
        submissions.append({
            "index": int(index),
            "particle_evaluation_index": int(evaluation),
            "visual": visual,
            "points": points,
            "point_index": int(point_index),
            "point_pointer": f"0x{int(points, 16) + int(point_index) * point_size:08x}",
            "point": {
                "size": len(bytes.fromhex(point_hex)),
                "hex": point_hex,
            },
        })
    if [value["index"] for value in submissions] != list(
            range(expected_submissions)):
        raise ManifestError(
            f"particle trace captured {len(submissions)} ordered sprite "
            f"submissions, expected {expected_submissions}")
    return submissions


def bind_particle_submissions_to_evaluations(
    submissions: list[dict[str, Any]], evaluations: list[dict[str, Any]],
) -> None:
    for submission in submissions:
        index = submission["particle_evaluation_index"]
        if index < 0 or index >= len(evaluations):
            raise ManifestError(
                f"particle sprite submission references evaluation {index}, "
                f"but only {len(evaluations)} were captured")
        submission["completed_birth_index"] = evaluations[index][
            "completed_birth_index"]
        submission["particle_slot_pointer"] = evaluations[index][
            "particle_slot_pointer"]
        submission["particle_slot_sha256"] = evaluations[index][
            "particle_slot_sha256"]


def parse_particle_sprite_expansions(
    text: str, expected_expansions: int, point_size: int,
    vertex_size: int, vertex_count: int,
) -> list[dict[str, Any]]:
    vertex_bytes = vertex_size * vertex_count
    pattern = re.compile(
        rf"^{PARTICLE_TRACE_SPRITE_EXPAND_PREFIX} (\d+) "
        rf"(0x[0-9a-f]{{8}}) (0x[0-9a-f]{{8}}) "
        rf"(0x[0-9a-f]{{8}}) (0x[0-9a-f]{{8}}) "
        rf"([0-9a-f]{{{point_size * 2}}}) "
        rf"([0-9a-f]{{{vertex_bytes * 2}}})$")
    expansions = []
    for line in text.splitlines():
        match = pattern.fullmatch(line)
        if match is None:
            continue
        (index, builder, point_pointer, output, output_after,
         point_hex, vertices_hex) = match.groups()
        if int(output_after, 16) - int(output, 16) != vertex_bytes:
            raise ManifestError(
                "particle sprite expansion output cursor did not advance by "
                f"{vertex_bytes} bytes")
        expansions.append({
            "index": int(index),
            "builder": builder,
            "point_pointer": point_pointer,
            "output": output,
            "output_after": output_after,
            "point": {"size": point_size, "hex": point_hex},
            "vertices": {
                "count": vertex_count,
                "stride": vertex_size,
                "size": len(bytes.fromhex(vertices_hex)),
                "hex": vertices_hex,
            },
        })
    if [value["index"] for value in expansions] != list(
            range(expected_expansions)):
        raise ManifestError(
            f"particle trace captured {len(expansions)} ordered sprite "
            f"expansions, expected {expected_expansions}")
    return expansions


def bind_particle_expansions_to_submissions(
    expansions: list[dict[str, Any]], submissions: list[dict[str, Any]],
) -> None:
    for expansion in expansions:
        matches = [
            submission for submission in submissions
            if submission["point_pointer"] == expansion["point_pointer"]
            and submission["point"]["hex"] == expansion["point"]["hex"]
        ]
        expansion["sprite_submission_index"] = (
            matches[-1]["index"] if matches else None)
        expansion["completed_birth_index"] = (
            matches[-1]["completed_birth_index"] if matches else None)
        expansion["particle_slot_pointer"] = (
            matches[-1]["particle_slot_pointer"] if matches else None)
        expansion["particle_slot_sha256"] = (
            matches[-1]["particle_slot_sha256"] if matches else None)


def windows_z_path(path: pathlib.Path) -> str:
    return "Z:" + str(path.resolve()).replace("/", "\\")


def parse_renderdoc_query_probe(data: str) -> dict[str, Any]:
    try:
        value = json.loads(data)
    except json.JSONDecodeError as error:
        raise ManifestError("invalid RenderDoc query probe JSON") from error
    if (not isinstance(value, dict) or
            value.get("schema_version") not in (1, 2)):
        raise ManifestError("RenderDoc query probe schema_version must be 1 or 2")
    if not isinstance(value.get("capture"), str):
        raise ManifestError("RenderDoc query probe capture must be a string")
    probes = value.get("probes")
    if not isinstance(probes, list) or not probes:
        raise ManifestError("RenderDoc query probe must contain probes")
    for index, probe in enumerate(probes):
        where = f"RenderDoc query probe {index}"
        if not isinstance(probe, dict):
            raise ManifestError(f"{where} must be an object")
        for key in ("name", "depth_format"):
            if not isinstance(probe.get(key), str):
                raise ManifestError(f"{where}.{key} must be a string")
        for key in ("event", "depth_resource"):
            if not isinstance(probe.get(key), int):
                raise ManifestError(f"{where}.{key} must be an integer")
        if value["schema_version"] >= 2:
            scope = probe.get("query_scope")
            if not isinstance(scope, dict):
                raise ManifestError(f"{where}.query_scope must be an object")
            for key in ("command_buffer", "query_pool", "query",
                        "begin_chunk", "draw_chunk", "end_chunk"):
                if not isinstance(scope.get(key), int):
                    raise ManifestError(
                        f"{where}.query_scope.{key} must be an integer")
            if not isinstance(scope.get("flags"), str):
                raise ManifestError(
                    f"{where}.query_scope.flags must be a string")
            if not (scope["begin_chunk"] < scope["draw_chunk"] <
                    scope["end_chunk"]):
                raise ManifestError(
                    f"{where}.query_scope chunks are not ordered")
        pixel = probe.get("pixel")
        if (not isinstance(pixel, list) or len(pixel) != 2 or
                any(not isinstance(component, int) for component in pixel)):
            raise ManifestError(f"{where}.pixel must contain two integers")
        modifications = probe.get("modifications")
        if not isinstance(modifications, list) or not modifications:
            raise ManifestError(f"{where} has no matching modification")
        for modification in modifications:
            if (not isinstance(modification, dict) or
                    modification.get("event") != probe["event"] or
                    not isinstance(modification.get("passed"), bool)):
                raise ManifestError(f"{where} has an invalid modification")
            for stage in ("pre", "shader", "post"):
                sample = modification.get(stage)
                if (not isinstance(sample, dict) or
                        not isinstance(sample.get("depth"), (int, float)) or
                        not isinstance(sample.get("stencil"), int)):
                    raise ManifestError(
                        f"{where} has an invalid {stage} sample")
    return value


def parse_native_vulkan_query_trace(data: bytes) -> dict[str, Any]:
    if len(data) < VULKAN_QUERY_TRACE_HEADER.size:
        raise ManifestError("native Vulkan query trace has no complete header")
    header = VULKAN_QUERY_TRACE_HEADER.unpack_from(data)
    magic, version, capacity, count, overflow, *reserved = header
    if magic != VULKAN_QUERY_TRACE_MAGIC or version != VULKAN_QUERY_TRACE_VERSION:
        raise ManifestError("native Vulkan query trace has an invalid header")
    if capacity == 0 or count > capacity or overflow != 0 or any(reserved):
        raise ManifestError("native Vulkan query trace overflowed or is malformed")
    required = (VULKAN_QUERY_TRACE_HEADER.size +
                capacity * VULKAN_QUERY_TRACE_EVENT.size)
    if len(data) != required:
        raise ManifestError(
            f"native Vulkan query trace is {len(data)} bytes, expected {required}")

    kind_counts = {name: 0 for name in VULKAN_QUERY_TRACE_KINDS.values()}
    result_value_counts = {"zero": 0, "one": 0, "other": 0}
    maximum_successful_result = 0
    active: dict[int, dict[str, int]] = {}
    recording_sequences: dict[int, int] = {}
    completed_scopes: list[dict[str, int | str]] = []
    completed_by_recording: dict[
        tuple[int, int], list[dict[str, int | str]]] = {}
    submitted_scopes: list[dict[str, int | str]] = []
    submitted_scope_ids: set[tuple[int, int, int]] = set()
    current_batch: list[dict[str, int | str]] = []
    batches: list[dict[str, Any]] = []
    point_scope_count = 0

    def finish_batch() -> None:
        nonlocal current_batch
        if len(current_batch) == NATIVE_FLARE_POINT_QUERY_COUNT:
            batches.append({
                "begin_sequence": current_batch[0]["begin_sequence"],
                "end_sequence": current_batch[-1]["end_sequence"],
                "pool": current_batch[0]["pool"],
                "command_buffer": current_batch[0]["command_buffer"],
                "queries": [scope["query"] for scope in current_batch],
            })
        current_batch = []

    for index in range(count):
        offset = (VULKAN_QUERY_TRACE_HEADER.size +
                  index * VULKAN_QUERY_TRACE_EVENT.size)
        (sequence, pool, command_buffer, value, kind, query, query_count,
         flags, result, data_size, stride) = \
            VULKAN_QUERY_TRACE_EVENT.unpack_from(data, offset)
        if sequence != index + 1 or kind not in VULKAN_QUERY_TRACE_KINDS:
            raise ManifestError(
                f"native Vulkan query trace event {index} is malformed")
        kind_counts[VULKAN_QUERY_TRACE_KINDS[kind]] += 1
        if kind == 4:
            active[command_buffer] = {
                "pool_value": pool, "query": query, "flags": flags,
                "begin_sequence": sequence, "draw_count": 0,
                "point_draw": 0, "draw_sequence": 0,
                "recording_sequence": recording_sequences.get(
                    command_buffer, 0),
            }
        elif kind == 5:
            scope = active.get(command_buffer)
            if scope is not None and (scope["pool_value"], scope["query"]) == \
                    (pool, query):
                scope["draw_count"] += 1
                if query_count == 1 and data_size == 1:
                    scope["point_draw"] += 1
                    scope["draw_sequence"] = sequence
        elif kind == 6:
            scope = active.pop(command_buffer, None)
            if (scope is not None and
                    (scope["pool_value"], scope["query"]) == (pool, query) and
                    scope["draw_count"] == 1 and scope["point_draw"] == 1):
                point_scope_count += 1
                point_scope: dict[str, int | str] = {
                    "pool": f"0x{pool:016x}",
                    "command_buffer": f"0x{command_buffer:016x}",
                    "query": query,
                    "flags": scope["flags"],
                    "begin_sequence": scope["begin_sequence"],
                    "draw_sequence": scope["draw_sequence"],
                    "end_sequence": sequence,
                    "recording_sequence": scope["recording_sequence"],
                }
                completed_scopes.append(point_scope)
                completed_by_recording.setdefault(
                    (command_buffer, int(scope["recording_sequence"])),
                    []).append(point_scope)
        elif kind == 7 and result == 0:
            maximum_successful_result = max(maximum_successful_result, value)
            key = "zero" if value == 0 else "one" if value == 1 else "other"
            result_value_counts[key] += 1
        elif kind == 8:
            active.pop(command_buffer, None)
            recording_sequences[command_buffer] = sequence
        elif kind == 9 and result == 0:
            recording_sequence = recording_sequences.get(command_buffer, 0)
            for scope in completed_by_recording.get(
                    (command_buffer, recording_sequence), []):
                identity = (command_buffer, recording_sequence,
                            int(scope["begin_sequence"]))
                if identity not in submitted_scope_ids:
                    submitted_scope_ids.add(identity)
                    submitted_scopes.append(scope)
    submission_tracking = kind_counts["queue_submit"] != 0
    selected_scopes = submitted_scopes if submission_tracking \
        else completed_scopes
    for point_scope in selected_scopes:
        if (current_batch and
                point_scope["begin_sequence"] -
                current_batch[-1]["end_sequence"] > 12):
            finish_batch()
        current_batch.append(point_scope)
    finish_batch()
    return {
        "schema_version": 1,
        "event_count": count,
        "kind_counts": kind_counts,
        "successful_result_value_counts": result_value_counts,
        "maximum_successful_result": maximum_successful_result,
        "point_query_scope_count": point_scope_count,
        "submission_tracking": submission_tracking,
        "submitted_point_query_scope_count": len(submitted_scopes),
        "unsubmitted_point_query_scope_count": (
            point_scope_count - len(submitted_scopes)
            if submission_tracking else None),
        "point_query_batches": batches,
    }


def parse_native_flare_capture(data: bytes) -> dict[str, Any]:
    if len(data) < 28:
        raise ManifestError("native flare capture has no complete header")
    (magic, version, install_status, count, submit_count, dropped,
     submit_dropped) = struct.unpack_from("<7I", data)
    if magic != FLARE_CAPTURE_MAGIC or version not in (
            2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18,
            19, 20, 21, 22):
        raise ManifestError("native flare capture has an invalid header")
    header_size = 28
    draw_install_status = 0
    draw_count = 0
    draw_dropped = 0
    if version >= 3:
        if len(data) < 40:
            raise ManifestError("native flare capture has no complete v3 header")
        draw_install_status, draw_count, draw_dropped = struct.unpack_from(
            "<3I", data, 28)
        header_size = 40
    quad_install_status = 0
    quad_count = 0
    quad_dropped = 0
    if version >= 5:
        if len(data) < 52:
            raise ManifestError("native flare capture has no complete v5 header")
        quad_install_status, quad_count, quad_dropped = struct.unpack_from(
            "<3I", data, 40)
        header_size = 52
    query_install_status = 0
    query_count = 0
    query_dropped = 0
    if version >= 8:
        if len(data) < 64:
            raise ManifestError("native flare capture has no complete v8 header")
        query_install_status, query_count, query_dropped = struct.unpack_from(
            "<3I", data, 52)
        header_size = 64
    race2_offset_install_status = 0
    race2_offset_count = 0
    race2_offset_dropped = 0
    if version >= 12:
        if len(data) < 76:
            raise ManifestError("native flare capture has no complete v12 header")
        (race2_offset_install_status, race2_offset_count,
         race2_offset_dropped) = struct.unpack_from("<3I", data, 64)
        header_size = 76
    dxvk_query_snapshot_count = 0
    dxvk_query_snapshot_dropped = 0
    if version >= 20:
        if len(data) < 84:
            raise ManifestError("native flare capture has no complete v20 header")
        (dxvk_query_snapshot_count,
         dxvk_query_snapshot_dropped) = struct.unpack_from("<2I", data, 76)
        header_size = 84
    if install_status != 0:
        raise ManifestError(
            f"native flare hook installation failed with status {install_status}")
    if draw_install_status != 0:
        raise ManifestError(
            "native flare draw hook installation failed with status "
            f"{draw_install_status}")
    if quad_install_status != 0:
        raise ManifestError(
            "native flare quad hook installation failed with status "
            f"{quad_install_status}")
    if query_install_status != 0:
        raise ManifestError(
            "native flare query hook installation failed with status "
            f"{query_install_status}")
    if race2_offset_install_status != 0:
        raise ManifestError(
            "native Race2 offset hook installation failed with status "
            f"{race2_offset_install_status}")
    if dropped != 0 or submit_dropped != 0:
        raise ManifestError(
            f"native flare capture dropped {dropped} states and "
            f"{submit_dropped} submissions")
    if draw_dropped != 0:
        raise ManifestError(
            f"native flare capture dropped {draw_dropped} draws")
    if quad_dropped != 0:
        raise ManifestError(
            f"native flare capture dropped {quad_dropped} quads")
    if query_dropped != 0:
        raise ManifestError(
            f"native flare capture dropped {query_dropped} query events")
    if race2_offset_dropped != 0:
        raise ManifestError(
            f"native flare capture dropped {race2_offset_dropped} Race2 offsets")
    if dxvk_query_snapshot_dropped != 0:
        raise ManifestError(
            "native flare capture dropped "
            f"{dxvk_query_snapshot_dropped} DXVK query snapshots")
    draw_record_size = (FLARE_CAPTURE_DRAW_V4_SIZE if version >= 4 else
                        FLARE_CAPTURE_DRAW_SIZE)
    if version >= 7:
        draw_record_size = FLARE_CAPTURE_DRAW_V7_SIZE
    if version >= 10:
        draw_record_size = FLARE_CAPTURE_DRAW_V10_SIZE
    if version >= 11:
        draw_record_size = FLARE_CAPTURE_DRAW_V11_SIZE
    quad_record_size = (FLARE_CAPTURE_QUAD_SIZE if version >= 6 else
                        FLARE_CAPTURE_QUAD_V5_SIZE)
    if version >= 7:
        quad_record_size = FLARE_CAPTURE_QUAD_V7_SIZE
    state_record_size = (
        FLARE_CAPTURE_RECORD_V9_SIZE if version >= 9 else
        FLARE_CAPTURE_RECORD_V7_SIZE if version >= 7 else
        FLARE_CAPTURE_RECORD_SIZE)
    submission_record_size = (
        FLARE_CAPTURE_SUBMISSION_V7_SIZE if version >= 7 else
        FLARE_CAPTURE_SUBMISSION_SIZE)
    expected_size = (header_size + count * state_record_size +
                     submit_count * submission_record_size +
                     draw_count * draw_record_size +
                     quad_count * quad_record_size +
                     query_count * FLARE_CAPTURE_QUERY_V8_SIZE +
                     race2_offset_count * (
                         FLARE_CAPTURE_RACE2_OFFSET_V19_SIZE
                         if version >= 19 else
                         FLARE_CAPTURE_RACE2_OFFSET_V18_SIZE
                         if version >= 18 else
                         FLARE_CAPTURE_RACE2_OFFSET_V17_SIZE
                         if version >= 17 else
                         FLARE_CAPTURE_RACE2_OFFSET_V16_SIZE
                         if version >= 16 else
                         FLARE_CAPTURE_RACE2_OFFSET_V15_SIZE
                         if version >= 15 else
                         FLARE_CAPTURE_RACE2_OFFSET_V14_SIZE
                         if version >= 14 else
                         FLARE_CAPTURE_RACE2_OFFSET_V13_SIZE
                         if version >= 13 else
                         FLARE_CAPTURE_RACE2_OFFSET_V12_SIZE) +
                     dxvk_query_snapshot_count *
                     (FLARE_CAPTURE_DXVK_QUERY_V22_SIZE
                      if version >= 22 else
                      FLARE_CAPTURE_DXVK_QUERY_V21_SIZE if version >= 21 else
                      FLARE_CAPTURE_DXVK_QUERY_V20_SIZE))
    if len(data) != expected_size:
        raise ManifestError(
            f"native flare capture is {len(data)} bytes, expected {expected_size}")
    state_offset = header_size
    states = []
    for index in range(count):
        values = struct.unpack_from(
            "<22I" if version >= 9 else (
                "<8I" if version >= 7 else "<6I"), data,
            state_offset + index * state_record_size)
        state = {
            "index": index,
            "record_pointer": f"0x{values[0]:08x}",
            "source_pointer": f"0x{values[1]:08x}",
            "race_time_ms": values[2],
            "frame_delta_bits": f"0x{values[3]:08x}",
            "previous_intensity_bits": f"0x{values[4]:08x}",
            "visible_intensity_bits": f"0x{values[5]:08x}",
        }
        if version >= 7:
            state.update(frame_index=values[6], sequence=values[7])
        if version >= 9:
            state["occlusion"] = {
                "initialized": values[8] != 0,
                "accumulated_samples": values[9],
                "generation": values[10],
                "slots": [{
                    "query_index": values[11 + slot],
                    "generation": values[15 + slot],
                } for slot in range(4)],
                "issue_index": values[19],
                "read_index": (
                    None if values[20] == 0xffffffff else values[20]),
                "pending_count": values[21],
            }
        states.append(state)
    submissions = []
    submission_offset = state_offset + count * state_record_size
    for index in range(submit_count):
        values = struct.unpack_from(
            "<11I" if version >= 7 else "<9I", data,
            submission_offset + index * submission_record_size)
        submission = {
            "index": index,
            "record_pointer": f"0x{values[0]:08x}",
            "source_pointer": f"0x{values[1]:08x}",
            "race_time_ms": values[2],
            "record_words_24_38": [
                f"0x{value:08x}" for value in values[3:9]],
        }
        if version >= 7:
            submission.update(frame_index=values[9], sequence=values[10])
        submissions.append(submission)
    draws = []
    draw_offset = (submission_offset +
                   submit_count * submission_record_size)
    for index in range(draw_count):
        values = struct.unpack_from(
            "<26I" if version >= 11 else (
                "<9I" if version >= 10 else (
                "<8I" if version >= 7 else (
                "<6I" if version >= 4 else "<5I"))), data,
            draw_offset + index * draw_record_size)
        draw = {
            "index": index,
            "race_time_ms": values[0],
            "primitive_type": values[1],
            "start_vertex": values[2],
            "primitive_count": values[3],
            "return_address": f"0x{values[4]:08x}",
        }
        if version >= 4:
            draw["parent_return_address"] = (
                None if values[5] == 0xffffffff else f"0x{values[5]:08x}")
        if version >= 7:
            draw.update(frame_index=values[6], sequence=values[7])
        if version >= 10:
            draw["active_query_pointer"] = (
                None if values[8] == 0 else f"0x{values[8]:08x}")
        if version >= 11 and values[8] != 0:
            draw["world_transform_result"] = f"0x{values[9]:08x}"
            draw["world_transform_words"] = [
                f"0x{value:08x}" for value in values[10:26]]
        draws.append(draw)
    quads = []
    quad_offset = draw_offset + draw_count * draw_record_size
    for index in range(quad_count):
        values = struct.unpack_from(
            "<12I" if version >= 7 else (
                "<10I" if version >= 6 else "<9I"), data,
            quad_offset + index * quad_record_size)
        quad = {
            "index": index,
            "race_time_ms": values[0],
            "renderer_pointer": f"0x{values[1]:08x}",
            "output_pointer": f"0x{values[2]:08x}",
            "return_address": f"0x{values[3]:08x}",
            "input_words": [f"0x{value:08x}" for value in values[4:]],
        }
        if version >= 6:
            quad["input_words"] = [f"0x{value:08x}" for value in values[4:9]]
            quad["prepared_color"] = f"0x{values[9]:08x}"
        if version >= 7:
            quad.update(frame_index=values[10], sequence=values[11])
        quads.append(quad)
    queries = []
    query_offset = quad_offset + quad_count * quad_record_size
    query_kinds = ("create", "issue", "get_data")
    for index in range(query_count):
        values = struct.unpack_from(
            "<11I", data,
            query_offset + index * FLARE_CAPTURE_QUERY_V8_SIZE)
        if values[2] >= len(query_kinds):
            raise ManifestError(
                f"native flare query event {index} has invalid kind {values[2]}")
        queries.append({
            "index": index,
            "query_pointer": f"0x{values[0]:08x}",
            "race_time_ms": values[1],
            "kind": query_kinds[values[2]],
            "query_type": values[3],
            "argument": values[4],
            "data_size": values[5],
            "result": f"0x{values[6]:08x}",
            "data_value": (
                None if values[7] == 0xffffffff else values[7]),
            "return_address": f"0x{values[8]:08x}",
            "frame_index": values[9],
            "sequence": values[10],
        })
    race2_offsets = []
    race2_offset_offset = (
        query_offset + query_count * FLARE_CAPTURE_QUERY_V8_SIZE)
    for index in range(race2_offset_count):
        record_size = (
            FLARE_CAPTURE_RACE2_OFFSET_V19_SIZE if version >= 19 else
            FLARE_CAPTURE_RACE2_OFFSET_V18_SIZE if version >= 18 else
            FLARE_CAPTURE_RACE2_OFFSET_V17_SIZE if version >= 17 else
            FLARE_CAPTURE_RACE2_OFFSET_V16_SIZE if version >= 16 else
            FLARE_CAPTURE_RACE2_OFFSET_V15_SIZE if version >= 15 else
            FLARE_CAPTURE_RACE2_OFFSET_V14_SIZE if version >= 14 else
            FLARE_CAPTURE_RACE2_OFFSET_V13_SIZE if version >= 13 else
            FLARE_CAPTURE_RACE2_OFFSET_V12_SIZE)
        values = struct.unpack_from(
            "<41I" if version >= 19 else
            "<38I" if version >= 18 else
            "<35I" if version >= 17 else
            "<30I" if version >= 16 else
            "<25I" if version >= 15 else
            "<21I" if version >= 14 else
            "<19I" if version >= 13 else "<16I", data,
            race2_offset_offset +
            index * record_size)
        as_float = lambda bits: struct.unpack(
            "<f", struct.pack("<I", bits))[0]
        race2_offsets.append({
            "index": index,
            "race_time_ms": values[0],
            "offset": [as_float(values[1]), 0.0, as_float(values[2])],
            "length_squared": as_float(values[3]),
            "tracking": [
                [as_float(value) for value in values[4 + row * 3:
                                                     7 + row * 3]]
                for row in range(3)],
            "distance": as_float(values[13]),
            "frame_index": (values[39] if version >= 19 else
                            values[36] if version >= 18 else
                            values[33] if version >= 17 else
                            values[28] if version >= 16 else
                            values[23] if version >= 15 else
                            values[19] if version >= 14 else
                            values[17] if version >= 13 else values[14]),
            "sequence": (values[40] if version >= 19 else
                         values[37] if version >= 18 else
                         values[34] if version >= 17 else
                         values[29] if version >= 16 else
                         values[24] if version >= 15 else
                         values[20] if version >= 14 else
                         values[18] if version >= 13 else values[15]),
        })
        if version >= 13:
            race2_offsets[-1].update({
                "gas_value": as_float(values[14]),
                "gas_direction": values[15],
                "distance_velocity": as_float(values[16]),
            })
        if version >= 14:
            race2_offsets[-1].update({
                "camera_time_ms": values[17],
                "gas_transition_start_ms": values[18],
            })
        if version >= 15:
            race2_offsets[-1].update({
                "controller_pointer": f"0x{values[19]:08x}",
                "target_id": values[20],
                "cached_target_id": values[21],
                "gas_transition_flag": values[22],
            })
        if version >= 16:
            race2_offsets[-1].update({
                "gas_active": values[23],
                "gas_pre_value": as_float(values[24]),
                "gas_pre_transition_start_ms": values[25],
                "gas_pre_direction": values[26],
                "gas_pre_transition_flag": values[27],
            })
        if version >= 17:
            race2_offsets[-1].update({
                "entry_target_id": values[28],
                "entry_cached_target_id": values[29],
                "entry_gas_transition_start_ms": values[30],
                "entry_gas_direction": values[31],
                "entry_gas_transition_flag": values[32],
            })
        if version >= 18:
            race2_offsets[-1].update({
                "entry_return_address": f"0x{values[33]:08x}",
                "controller_vtable": f"0x{values[34]:08x}",
                "reset_method": f"0x{values[35]:08x}",
            })
        if version >= 19:
            race2_offsets[-1].update({
                "last_reset_race_time_ms": values[36],
                "last_reset_return_address": f"0x{values[37]:08x}",
                "reset_count": values[38],
            })
    dxvk_query_snapshots = []
    race2_record_size = (
        FLARE_CAPTURE_RACE2_OFFSET_V19_SIZE if version >= 19 else
        FLARE_CAPTURE_RACE2_OFFSET_V18_SIZE if version >= 18 else
        FLARE_CAPTURE_RACE2_OFFSET_V17_SIZE if version >= 17 else
        FLARE_CAPTURE_RACE2_OFFSET_V16_SIZE if version >= 16 else
        FLARE_CAPTURE_RACE2_OFFSET_V15_SIZE if version >= 15 else
        FLARE_CAPTURE_RACE2_OFFSET_V14_SIZE if version >= 14 else
        FLARE_CAPTURE_RACE2_OFFSET_V13_SIZE if version >= 13 else
        FLARE_CAPTURE_RACE2_OFFSET_V12_SIZE)
    dxvk_snapshot_offset = (
        race2_offset_offset + race2_offset_count * race2_record_size)
    for index in range(dxvk_query_snapshot_count):
        snapshot_size = (
            FLARE_CAPTURE_DXVK_QUERY_V22_SIZE if version >= 22 else
            FLARE_CAPTURE_DXVK_QUERY_V21_SIZE if version >= 21 else
            FLARE_CAPTURE_DXVK_QUERY_V20_SIZE)
        snapshot_record_offset = dxvk_snapshot_offset + index * snapshot_size
        values = struct.unpack_from(
            "<162I" if version >= 21 else "<121I", data,
            snapshot_record_offset)
        status = values[5]
        vector_capacity = values[6]
        vector_size = values[7]
        gpu_readable_mask = values[8]
        renderdoc_readable_mask = values[9] if version >= 21 else 0
        fixed_offset = 10 if version >= 21 else 9
        d3d_words = values[fixed_offset:fixed_offset + 16]
        dxvk_words = values[fixed_offset + 16:fixed_offset + 56]
        gpu_pointers = values[fixed_offset + 56:fixed_offset + 64]
        gpu_words = values[fixed_offset + 64:fixed_offset + 112]
        renderdoc_words = (
            values[fixed_offset + 112:fixed_offset + 152]
            if version >= 21 else ())
        if version >= 22:
            post_values = struct.unpack_from(
                "<42I", data,
                snapshot_record_offset + FLARE_CAPTURE_DXVK_QUERY_V21_SIZE)
            post_dxvk_words = post_values[:40]
            post_status, post_reserved = post_values[40:]
        else:
            post_dxvk_words = ()
            post_status = 0
            post_reserved = 0
        if status != 0x1f:
            raise ManifestError(
                f"native DXVK query snapshot {index} has incomplete status "
                f"0x{status:08x}")
        if vector_size > 8 or vector_size > vector_capacity:
            raise ManifestError(
                f"native DXVK query snapshot {index} has invalid vector "
                f"size {vector_size} and capacity {vector_capacity}")
        expected_mask = (1 << vector_size) - 1
        if gpu_readable_mask != expected_mask:
            raise ManifestError(
                f"native DXVK query snapshot {index} has unreadable GPU "
                "query allocations")
        if renderdoc_readable_mask & ~expected_mask:
            raise ManifestError(
                f"native DXVK query snapshot {index} has an invalid "
                "RenderDoc wrapper mask")
        if d3d_words[6] != values[4]:
            raise ManifestError(
                f"native DXVK query snapshot {index} changed its query owner")
        if (dxvk_words[30], dxvk_words[31]) != (
                vector_capacity, vector_size):
            raise ManifestError(
                f"native DXVK query snapshot {index} changed its vector header")
        if (vector_capacity <= 8 and
                tuple(dxvk_words[32:32 + vector_size]) !=
                tuple(gpu_pointers[:vector_size])):
            raise ManifestError(
                f"native DXVK query snapshot {index} changed its embedded "
                "vector storage")
        if version >= 22 and (post_status != 1 or post_reserved != 0):
            raise ManifestError(
                f"native DXVK query snapshot {index} has incomplete "
                "post-GetData state")
        if version >= 22 and (
                post_dxvk_words[30] != vector_capacity or
                post_dxvk_words[31] != 0):
            raise ManifestError(
                f"native DXVK query snapshot {index} did not consume its "
                "complete allocation vector")
        allocations = []
        for allocation_index in range(vector_size):
            words = gpu_words[allocation_index * 6:(allocation_index + 1) * 6]
            allocations.append({
                "index": allocation_index,
                "gpu_query_pointer":
                    f"0x{gpu_pointers[allocation_index]:08x}",
                "allocator_pointer": f"0x{words[0]:08x}",
                "next_pointer": f"0x{words[1]:08x}",
                "query_pool": f"0x{words[3]:08x}{words[2]:08x}",
                "query_index": words[4],
                "reference_count": words[5],
            })
            if renderdoc_readable_mask & (1 << allocation_index):
                wrapper = renderdoc_words[
                    allocation_index * 5:(allocation_index + 1) * 5]
                allocations[-1]["renderdoc_wrapper"] = {
                    "real_query_pool":
                        f"0x{wrapper[1]:08x}{wrapper[0]:08x}",
                    "resource_id":
                        f"0x{wrapper[3]:08x}{wrapper[2]:08x}",
                    "record_pointer": f"0x{wrapper[4]:08x}",
                }
        # Frozen i686 DXVK stores the 64-bit occlusion accumulator at +0x20.
        accumulated_before = dxvk_words[8] | dxvk_words[9] << 32
        accumulated_after = (
            post_dxvk_words[8] | post_dxvk_words[9] << 32
            if version >= 22 else None)
        snapshot = {
            "index": index,
            "query_pointer": f"0x{values[0]:08x}",
            "race_time_ms": values[1],
            "frame_index": values[2],
            "sequence": values[3],
            "dxvk_query_pointer": f"0x{values[4]:08x}",
            "vector_capacity": vector_capacity,
            "vector_size": vector_size,
            "allocations": allocations,
            "d3d_query_words": [f"0x{value:08x}" for value in d3d_words],
            "dxvk_query_words": [f"0x{value:08x}" for value in dxvk_words],
        }
        if version >= 22:
            if accumulated_after < accumulated_before:
                raise ManifestError(
                    f"native DXVK query snapshot {index} decreased its "
                    "accumulated sample count")
            snapshot.update({
                "post_vector_size": post_dxvk_words[31],
                "accumulated_samples_before": accumulated_before,
                "accumulated_samples_after": accumulated_after,
                "consumed_samples": accumulated_after - accumulated_before,
                "post_dxvk_query_words": [
                    f"0x{value:08x}" for value in post_dxvk_words],
            })
            if vector_size == 1:
                snapshot["single_allocation_result"] = (
                    accumulated_after - accumulated_before)
        dxvk_query_snapshots.append(snapshot)
    if version >= 22:
        queries_by_sequence = {query["sequence"]: query for query in queries}
        for snapshot in dxvk_query_snapshots:
            query = queries_by_sequence.get(snapshot["sequence"])
            if (query is None or query["kind"] != "get_data" or
                    query["result"] != "0x00000000" or
                    query["data_size"] != 4 or
                    query["data_value"] !=
                    (snapshot["accumulated_samples_after"] & 0xffffffff)):
                raise ManifestError(
                    f"native DXVK query snapshot {snapshot['index']} does "
                    "not match its D3D9 GetData result")
            snapshot["d3d_data_value"] = query["data_value"]
    submission_indices: dict[tuple[int, int], list[int]] = {}
    submissions_by_frame_record: dict[tuple[int, int], list[dict[str, Any]]] = {}
    for submission in submissions:
        key = (
            submission["race_time_ms"],
            int(submission["record_pointer"], 16),
        )
        submission_indices.setdefault(key, []).append(submission["index"])
        if version >= 7:
            frame_key = (
                submission["frame_index"],
                int(submission["record_pointer"], 16),
            )
            submissions_by_frame_record.setdefault(frame_key, []).append(
                submission)
    for quad in quads:
        if int(quad["return_address"], 16) != FLARE_QUAD_RETURN_ADDRESS:
            continue
        record = int(quad["input_words"][1], 16) - 0x28
        key = (quad["race_time_ms"], record)
        matches = submission_indices.get(key, [])
        if version >= 6 and quad["input_words"][0] != quad["prepared_color"]:
            raise ManifestError(
                f"native flare quad {quad['index']} changed its prepared color")
        matching_index = next((
            index for index in matches
            if submissions[index]["record_words_24_38"][0] ==
            quad["input_words"][0]
        ), None)
        if matching_index is not None:
            quad["flare_submission_index"] = matching_index
        quad["flare_record_pointer"] = f"0x{record:08x}"
        quad["packed_color"] = quad["input_words"][0]
        if version >= 7:
            prior_submissions = (
                submission for submission in
                submissions_by_frame_record.get(
                    (quad["frame_index"], record), ())
                if submission["sequence"] < quad["sequence"])
            latest = max(
                prior_submissions,
                key=lambda item: item["sequence"], default=None)
            if latest is not None:
                quad["latest_submission_index"] = latest["index"]
                quad["color_changed_since_submission"] = (
                    latest["record_words_24_38"][0] != quad["packed_color"])
    if len(states) != len(submissions):
        raise ManifestError(
            f"native flare capture has {len(states)} fade states and "
            f"{len(submissions)} submissions")
    for state, submission in zip(states, submissions):
        if (state["record_pointer"], state["source_pointer"],
                state["race_time_ms"]) != (
                    submission["record_pointer"],
                    submission["source_pointer"],
                    submission["race_time_ms"]):
            raise ManifestError(
                f"native flare state/submission mismatch at {state['index']}")
    if version >= 7:
        events = sorted(
            [*states, *submissions, *draws, *quads, *queries,
             *race2_offsets],
            key=lambda item: item["sequence"])
        if len({event["sequence"] for event in events}) != len(events):
            raise ManifestError("native flare capture has duplicate event sequence")
        if any(
                before["frame_index"] > after["frame_index"]
                for before, after in zip(events, events[1:])):
            raise ManifestError("native flare capture frame index moved backwards")
        query_by_sequence = {query["sequence"]: query for query in queries}
        if len({snapshot["sequence"] for snapshot in dxvk_query_snapshots}) != (
                len(dxvk_query_snapshots)):
            raise ManifestError(
                "native flare capture has duplicate DXVK snapshot sequence")
        for snapshot in dxvk_query_snapshots:
            query = query_by_sequence.get(snapshot["sequence"])
            if query is None or query["kind"] != "get_data" or (
                    query["query_pointer"], query["race_time_ms"],
                    query["frame_index"]) != (
                        snapshot["query_pointer"], snapshot["race_time_ms"],
                        snapshot["frame_index"]):
                raise ManifestError(
                    f"native DXVK query snapshot {snapshot['index']} has no "
                    "owning GetData event")
    return {
        "states": states, "submissions": submissions, "draws": draws,
        "quads": quads, "queries": queries,
        "race2_offsets": race2_offsets,
        "dxvk_query_snapshots": dxvk_query_snapshots,
    }


def build_particle_gate_hook(
    repo: pathlib.Path, output: pathlib.Path, verified: list[dict[str, str]],
    trace: dict[str, Any], values: dict[str, str],
) -> dict[str, Any]:
    compiler, compiler_digest = verify_particle_gate_hook_compiler(
        trace, values)
    source_hook = output / "native-particle-gate-hook.c"
    source_injector = output / "native-dll-injector.c"
    shutil.copyfile(repo / "tools/native_particle_gate_hook.c", source_hook)
    shutil.copyfile(repo / "tools/native_dll_injector.c", source_injector)
    hook = output / "native-particle-gate-hook.dll"
    injector = output / "native-dll-injector.exe"
    common = [
        str(compiler), "-std=c11", "-Wall", "-Wextra", "-Werror", "-Os",
        "-static", "-static-libgcc",
    ]
    subprocess.run(
        [*common, "-fno-omit-frame-pointer", "-shared", "-o", str(hook),
         str(source_hook)], check=True, stdout=subprocess.DEVNULL)
    subprocess.run(
        [*common, "-o", str(injector), str(source_injector)],
        check=True, stdout=subprocess.DEVNULL)
    wine = pathlib.Path(next(
        item["path"] for item in verified if item["role"] == "wine_binary"))
    return {
        "wine": wine,
        "injector": injector,
        "dll": hook,
        "dll_windows_path": windows_z_path(hook),
        "log": output / "native-particle-gate-hook.log",
        "compiler_record": {"path": str(compiler), "sha256": compiler_digest},
        "injector_record": {"path": str(injector), "sha256": sha256(injector)},
        "dll_record": {"path": str(hook), "sha256": sha256(hook)},
        "source_records": [
            {"path": str(source_hook), "sha256": sha256(source_hook)},
            {"path": str(source_injector), "sha256": sha256(source_injector)},
        ],
    }


def build_flare_state_hook(
    repo: pathlib.Path, output: pathlib.Path, verified: list[dict[str, str]],
    trace: dict[str, Any], values: dict[str, str],
) -> dict[str, Any]:
    compiler, compiler_digest = verify_flare_hook_compiler(trace, values)
    source_hook = repo / "tools/native_flare_state_hook.c"
    source_injector = repo / "tools/native_dll_injector.c"
    hook = output / "native-flare-state-hook.dll"
    injector = output / "native-dll-injector.exe"
    common = [
        str(compiler), "-std=c11", "-Wall", "-Wextra", "-Werror", "-Os",
        "-static", "-static-libgcc",
    ]
    subprocess.run(
        [*common, "-fno-omit-frame-pointer", "-shared", "-o", str(hook),
         str(source_hook)], check=True, stdout=subprocess.DEVNULL)
    subprocess.run(
        [*common, "-o", str(injector), str(source_injector)],
        check=True, stdout=subprocess.DEVNULL)
    wine = pathlib.Path(next(
        item["path"] for item in verified if item["role"] == "wine_binary"))
    return {
        "wine": wine,
        "injector": injector,
        "dll": hook,
        "dll_windows_path": windows_z_path(hook),
        "log": output / "native-flare-state-capture.bin",
        "wine_prefix": values["tmuf_prefix"],
        "flush_event": FLARE_FLUSH_EVENT,
        "compiler_record": {"path": str(compiler), "sha256": compiler_digest},
        "injector_record": {"path": str(injector), "sha256": sha256(injector)},
        "dll_record": {"path": str(hook), "sha256": sha256(hook)},
        "source_records": [
            {"path": str(source_hook), "sha256": sha256(source_hook)},
            {"path": str(source_injector), "sha256": sha256(source_injector)},
        ],
    }


def build_vulkan_query_trace_layer(
    repo: pathlib.Path, output: pathlib.Path, trace: dict[str, Any],
    values: dict[str, str],
) -> dict[str, Any]:
    compiler, compiler_digest = verify_vulkan_query_trace_compiler(
        trace, values)
    source = repo / "tools/native_vulkan_query_layer.c"
    library = output / "libVkLayer_foreverviewer_query_trace.so"
    subprocess.run([
        str(compiler), "-m32", "-std=c11", "-Wall", "-Wextra", "-Werror",
        "-O2", "-fPIC", "-shared", "-o", str(library), str(source),
    ], check=True, stdout=subprocess.DEVNULL)
    layer_folder = output / "vulkan-implicit-layer"
    layer_folder.mkdir(parents=True, exist_ok=True)
    layer_manifest = layer_folder / "z_foreverviewer_query_trace.32.json"
    layer_manifest.write_text(json.dumps({
        "file_format_version": "1.1.2",
        "layer": {
            "name": "VK_LAYER_FOREVERVIEWER_query_trace",
            "type": "GLOBAL",
            "library_path": str(library),
            "api_version": "1.3.0",
            "implementation_version": "1",
            "description": "ForeverViewer buffered Vulkan occlusion query trace",
            "functions": {
                "vkGetInstanceProcAddr": "FvGetInstanceProcAddr",
                "vkGetDeviceProcAddr": "FvGetDeviceProcAddr",
                "vkNegotiateLoaderLayerInterfaceVersion":
                    "vkNegotiateLoaderLayerInterfaceVersion",
            },
            "enable_environment": {"FV_ENABLE_VULKAN_QUERY_TRACE": "1"},
            "disable_environment": {"FV_DISABLE_VULKAN_QUERY_TRACE": "1"},
        },
    }, indent=2) + "\n", encoding="utf-8")
    return {
        "compiler": {"path": str(compiler), "sha256": compiler_digest},
        "source": {"path": str(source), "sha256": sha256(source)},
        "library": {"path": str(library), "sha256": sha256(library)},
        "layer_manifest": {
            "path": str(layer_manifest), "sha256": sha256(layer_manifest)},
        "layer_manifest_path": layer_manifest,
        "layer_folder": layer_folder,
        "trace": output / "native-vulkan-query-trace.bin",
    }


def start_flare_state_trace(
    trace: dict[str, Any], executable: pathlib.Path,
    tools: dict[str, Any], values: dict[str, str],
) -> dict[str, Any]:
    process_id = wait_for_mapped_process(
        executable, trace["attach_timeout_seconds"])
    injection_environment = os.environ.copy()
    injection_environment["WINEPREFIX"] = values["tmuf_prefix"]
    completed = subprocess.run(
        [str(tools["wine"]), str(tools["injector"]), "TmForever.exe",
         tools["dll_windows_path"]],
        env=injection_environment, stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT, text=True)
    if completed.returncode != 0:
        raise ManifestError(
            f"native flare hook injection failed with status "
            f"{completed.returncode}: {completed.stdout.strip()}")
    return {"process_id": process_id, **tools}


def finish_flare_state_trace(
    state: dict[str, Any], trace: dict[str, Any],
) -> dict[str, Any]:
    environment = os.environ.copy()
    environment["WINEPREFIX"] = state["wine_prefix"]
    completed = subprocess.run(
        [str(state["wine"]), str(state["injector"]), "--event",
         state["flush_event"]],
        env=environment, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        text=True)
    if completed.returncode != 0:
        raise ManifestError(
            f"native flare hook flush failed with status "
            f"{completed.returncode}: {completed.stdout.strip()}")
    log = state["log"]
    deadline = time.monotonic() + trace["attach_timeout_seconds"]
    data = b""
    capture = None
    while time.monotonic() < deadline:
        if log.is_file():
            data = log.read_bytes()
            try:
                capture = parse_native_flare_capture(data)
                break
            except ManifestError:
                pass
        time.sleep(0.05)
    if not log.is_file():
        raise ManifestError("native flare hook produced no log")
    if capture is None:
        capture = parse_native_flare_capture(data)
    if not capture["states"]:
        raise ManifestError("native flare hook captured no states")
    return {
        "process_id": state["process_id"],
        "capture_mechanism": "in_process_hook",
        "compiler": state["compiler_record"],
        "injector": state["injector_record"],
        "hook": state["dll_record"],
        "sources": state["source_records"],
        "log": {"path": str(log), "sha256": sha256(log)},
        **capture,
    }


def start_particle_trace(
    trace: dict[str, Any], executable: pathlib.Path,
    output: pathlib.Path, values: dict[str, str], expected_boundaries: int,
    trace_scheduler_calls: bool, gate_clocks_only: bool = False,
    gate_hook_tools: dict[str, Any] | None = None,
) -> dict[str, Any]:
    if gate_clocks_only:
        if gate_hook_tools is None:
            raise ManifestError("particle gate hook tools were not prepared")
        process_id = wait_for_mapped_process(
            executable, trace["attach_timeout_seconds"])
        injection_environment = os.environ.copy()
        injection_environment["WINEPREFIX"] = values["tmuf_prefix"]
        completed = subprocess.run(
            [str(gate_hook_tools["wine"]),
             str(gate_hook_tools["injector"]), "TmForever.exe",
             gate_hook_tools["dll_windows_path"]],
            env=injection_environment, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, text=True)
        if completed.returncode != 0:
            raise ManifestError(
                f"native particle gate hook injection failed with status "
                f"{completed.returncode}: " +
                completed.stdout.strip())
        return {
            "gate_hook": True,
            "process_id": process_id,
            **gate_hook_tools,
        }
    debugger, debugger_digest = verify_particle_debugger(trace, values)
    process_id = wait_for_mapped_process(
        executable, trace["attach_timeout_seconds"])
    script = output / "native-particle-trace.gdb"
    log = output / "native-particle-trace.log"
    script.write_text(
        particle_trace_gdb_script(
            trace, expected_boundaries, trace_scheduler_calls),
        encoding="ascii")
    stream = log.open("wb")
    process = subprocess.Popen(
        [str(debugger), "-q", "-batch", "-p", str(process_id), "-x", str(script)],
        stdin=subprocess.DEVNULL, stdout=stream, stderr=subprocess.STDOUT,
    )
    return {
        "process": process, "stream": stream, "process_id": process_id,
        "debugger": debugger, "debugger_sha256": debugger_digest,
        "script": script, "log": log,
        "expected_boundaries": expected_boundaries,
        "trace_scheduler_calls": trace_scheduler_calls,
        "gate_clocks_only": gate_clocks_only,
    }


def particle_trace_boundary_count(
    frame_count: int, capture_renderdoc: bool,
) -> int:
    return frame_count + int(capture_renderdoc)


def finish_particle_trace(
    state: dict[str, Any], trace: dict[str, Any],
) -> dict[str, Any]:
    if state.get("gate_hook"):
        log = state["log"]
        deadline = time.monotonic() + trace["attach_timeout_seconds"]
        while ((not log.is_file() or log.stat().st_size == 0) and
               time.monotonic() < deadline):
            time.sleep(0.05)
        if not log.is_file():
            raise ManifestError("native particle gate hook produced no log")
        snapshot = log.with_name("native-particle-gate-capture.log")
        snapshot.write_bytes(log.read_bytes())
        emitter_activations = parse_particle_emitter_activations(
            snapshot.read_text(encoding="utf-8", errors="replace"))
        if not emitter_activations and not state.get("random_state_only"):
            raise ManifestError("native particle gate hook captured no activations")
        mark_gate_updates = particle_mark_gate_updates(
            emitter_activations, allow_trailing_partial=True)
        particle_random_states = parse_particle_random_states(
            snapshot.read_text(encoding="utf-8", errors="replace"))
        if not particle_random_states and state.get("random_state_only"):
            raise ManifestError(
                "native particle gate hook captured no random states")
        result = {
            "process_id": state["process_id"],
            "gate_clocks_only": True,
            "capture_mechanism": "in_process_hook",
            "compiler": state["compiler_record"],
            "injector": state["injector_record"],
            "hook": state["dll_record"],
            "sources": state["source_records"],
            "log": {"path": str(snapshot), "sha256": sha256(snapshot)},
            "particle_emitter_activations": emitter_activations,
            "particle_mark_gate_updates": mark_gate_updates,
            "trailing_partial_gate_activations": len(emitter_activations) -
                18 * len(mark_gate_updates),
            "particle_group_stats": parse_particle_group_stats(
                snapshot.read_text(encoding="utf-8", errors="replace")),
            "particle_birth_params": parse_particle_birth_params(
                snapshot.read_text(encoding="utf-8", errors="replace")),
            "particle_draw_updates": parse_particle_draw_updates(
                snapshot.read_text(encoding="utf-8", errors="replace")),
        }
        if particle_random_states:
            result.update({
                "particle_random_states": particle_random_states,
                "particle_random_state_before_first_birth":
                    particle_random_states[0]["state_before_birth"],
                "particle_random_state_at_call":
                    particle_random_checkpoint(particle_random_states),
            })
        return result
    process = state["process"]
    try:
        return_code = process.wait(timeout=trace["attach_timeout_seconds"])
    except subprocess.TimeoutExpired as error:
        raise ManifestError("native particle trace did not reach its capture boundary") from error
    finally:
        state["stream"].close()
    if return_code != 0:
        raise ManifestError(f"native particle debugger exited with status {return_code}")
    log = state["log"]
    trace_text = log.read_text(encoding="utf-8", errors="replace")
    capture_boundaries = parse_particle_capture_boundaries(
        trace_text, state["expected_boundaries"])
    attach_particle_boundary_slots(trace_text, capture_boundaries)
    scheduler_calls = parse_particle_scheduler_trace(trace_text)
    completed_births = capture_boundaries[-1][
        "completed_prefix_birth_count"]
    if completed_births >= trace["birth_trace_capacity"]:
        raise ManifestError(
            "native particle trace reached its birth capacity before capture")
    births = parse_particle_trace(trace_text, completed_births)
    crt_calls = parse_particle_crt_calls(trace_text)
    emitter_activations = parse_particle_emitter_activations(trace_text)
    if len(emitter_activations) != capture_boundaries[-1][
            "emitter_activation_prefix_count"]:
        raise ManifestError(
            "particle emitter activation trace does not reach its capture "
            "boundary count")
    bind_particle_crt_calls_to_births(crt_calls, births)
    consumers = parse_particle_consumers(
        trace_text,
        capture_boundaries[-1]["evaluated_particle_prefix_count"],
        trace["particle_consumer_output_size"])
    bind_particle_evaluations_to_births(consumers, births)
    sprite_submissions = parse_particle_sprite_submissions(
        trace_text,
        capture_boundaries[-1]["sprite_submission_prefix_count"],
        trace["particle_sprite_point_size"])
    bind_particle_submissions_to_evaluations(sprite_submissions, consumers)
    sprite_expansions = parse_particle_sprite_expansions(
        trace_text,
        capture_boundaries[-1]["sprite_expansion_prefix_count"],
        trace["particle_sprite_point_size"],
        trace["particle_sprite_vertex_size"],
        trace["particle_sprite_vertex_count"])
    bind_particle_expansions_to_submissions(
        sprite_expansions, sprite_submissions)
    scheduler_indices = {call["index"] for call in scheduler_calls}
    if state["trace_scheduler_calls"] and any(
            birth["scheduler_call_index"] not in scheduler_indices
            for birth in births):
        raise ManifestError("particle birth has no enclosing scheduler call")
    return {
        "process_id": state["process_id"],
        "debugger": {
            "path": str(state["debugger"]),
            "sha256": state["debugger_sha256"],
        },
        "group_emit_particles_address": trace["group_emit_particles_address"],
        "group_emit_one_part_address": trace["group_emit_one_part_address"],
        "group_emit_one_part_return_address":
            trace["group_emit_one_part_return_address"],
        "particle_consumer_address": trace["particle_consumer_address"],
        "particle_consumer_return_address":
            trace["particle_consumer_return_address"],
        "particle_consumer_output_size":
            trace["particle_consumer_output_size"],
        "particle_sprite_submit_address":
            trace["particle_sprite_submit_address"],
        "particle_sprite_submit_return_address":
            trace["particle_sprite_submit_return_address"],
        "particle_sprite_expand_address":
            trace["particle_sprite_expand_address"],
        "particle_sprite_expand_return_address":
            trace["particle_sprite_expand_return_address"],
        "particle_sprite_expand_alternate_return_address":
            trace["particle_sprite_expand_alternate_return_address"],
        "particle_sprite_visual_count_offset":
            trace["particle_sprite_visual_count_offset"],
        "particle_sprite_visual_points_offset":
            trace["particle_sprite_visual_points_offset"],
        "particle_sprite_point_size": trace["particle_sprite_point_size"],
        "particle_sprite_expand_output_offset":
            trace["particle_sprite_expand_output_offset"],
        "particle_sprite_vertex_size": trace["particle_sprite_vertex_size"],
        "particle_sprite_vertex_count": trace["particle_sprite_vertex_count"],
        "particle_gap_update_address": trace["particle_gap_update_address"],
        "particle_gap_factory_return_address":
            trace["particle_gap_factory_return_address"],
        "particle_parameter_factory_address":
            trace["particle_parameter_factory_address"],
        "vehicle_visual_update_address":
            trace["vehicle_visual_update_address"],
        "particle_set_active_address": trace["particle_set_active_address"],
        "presentation_timer_manager_address":
            trace["presentation_timer_manager_address"],
        "crt_rand_address": trace["crt_rand_address"],
        "crt_getptd_address": trace["crt_getptd_address"],
        "birth_trace_capacity": trace["birth_trace_capacity"],
        "completed_birth_prefix_length": completed_births,
        "capture_boundary_count": state["expected_boundaries"],
        "capture_boundary_signal": "SIGURG",
        "scheduler_calls_traced": state["trace_scheduler_calls"],
        "script": {"path": str(state["script"]), "sha256": sha256(state["script"])},
        "log": {"path": str(log), "sha256": sha256(log)},
        "capture_boundaries": capture_boundaries,
        "scheduler_calls": scheduler_calls,
        "crt_calls": crt_calls,
        "particle_emitter_activations": emitter_activations,
        "births": births,
        "particle_evaluations": consumers,
        "particle_sprite_submissions": sprite_submissions,
        "particle_sprite_expansions": sprite_expansions,
    }


def execute_menu_actions(native: dict[str, Any], environment: dict[str, str]) -> None:
    title = "TrackMania Modded Forever"
    search = subprocess.run(
        ["xdotool", "search", "--name", title], env=environment,
        check=True, text=True, stdout=subprocess.PIPE,
    )
    window = search.stdout.splitlines()[0]
    subprocess.run(["xdotool", "windowfocus", "--sync", window], env=environment, check=True)
    for index, action in enumerate(native["menu_actions"]):
        kind = action["kind"]
        if kind == "click":
            coordinates = action.get("position")
            if (not isinstance(coordinates, list) or len(coordinates) != 2 or
                    not all(isinstance(value, int) for value in coordinates)):
                raise ManifestError(
                    f"native.menu_actions[{index}].position must contain two integers")
            subprocess.run(
                ["xdotool", "mousemove", str(coordinates[0]), str(coordinates[1])],
                env=environment, check=True,
            )
            time.sleep(0.75)
            subprocess.run(["xdotool", "mousedown", "1"], env=environment, check=True)
            time.sleep(0.15)
            subprocess.run(["xdotool", "mouseup", "1"], env=environment, check=True)
        elif kind == "key":
            key = action.get("key")
            if not isinstance(key, str):
                raise ManifestError(f"native.menu_actions[{index}].key must be a string")
            subprocess.run(["xdotool", "key", key], env=environment, check=True)
        elif kind == "wait":
            pass
        else:
            raise ManifestError(f"unsupported native menu action {kind!r}")
        time.sleep(action["delay_ms"] / 1000.0)


def renderdoc_capture_environment(output: pathlib.Path) -> dict[str, str]:
    # DXVK's capture flag alone does not create the D3D9 annotator. Markers
    # are required to bind native CPU observations to the GPU command list.
    return {
        "ENABLE_VULKAN_RENDERDOC_CAPTURE": "1",
        "DXVK_DEBUG": "markers",
        "RENDERDOC_CAPFILE": str(output / "native-renderdoc"),
    }


def system_config_state_dir() -> pathlib.Path:
    return pathlib.Path.home() / ".local/state/foreverviewer/oracle-system-config"


def durable_write(path: pathlib.Path, data: bytes, mode: int = 0o600) -> None:
    temporary = path.with_name(path.name + ".tmp")
    with temporary.open("wb") as stream:
        os.chmod(temporary, mode)
        stream.write(data)
        stream.flush()
        os.fsync(stream.fileno())
    os.replace(temporary, path)
    descriptor = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(descriptor)
    finally:
        os.close(descriptor)


@contextlib.contextmanager
def system_config_lock(state: pathlib.Path):
    state.mkdir(parents=True, exist_ok=True, mode=0o700)
    with (state / "lock").open("a+b") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError as error:
            raise ManifestError("another oracle is staging a system config") from error
        yield


def restore_system_config(record: dict[str, Any], receipt: pathlib.Path) -> None:
    destination = pathlib.Path(record["destination"])
    backup = record.get("backup")
    if record["original_sha256"] is None:
        destination.unlink(missing_ok=True)
    else:
        if not backup or sha256(pathlib.Path(backup)) != record["original_sha256"]:
            raise ManifestError(f"missing or corrupt owner config backup: {receipt}")
        durable_write(destination, pathlib.Path(backup).read_bytes(), record.get("original_mode", 0o600))
    record["restored_sha256"] = sha256(destination) if destination.exists() else None
    record["restored"] = record["restored_sha256"] == record["original_sha256"]
    encoded = (json.dumps(record, indent=2) + "\n").encode()
    durable_write(receipt, encoded)
    output_receipt = pathlib.Path(record["output_receipt"])
    output_receipt.parent.mkdir(parents=True, exist_ok=True)
    durable_write(output_receipt, encoded)
    if not record["restored"]:
        raise ManifestError("owner system config restoration failed")


def recover_system_configs(state: pathlib.Path | None = None) -> None:
    state = state or system_config_state_dir()
    with system_config_lock(state):
        for receipt in state.glob("stage-*.json"):
            record = json.loads(receipt.read_text())
            if not record["restored"]:
                restore_system_config(record, receipt)


@contextlib.contextmanager
def stage_system_config(source: pathlib.Path, destination: pathlib.Path,
                        output: pathlib.Path, state: pathlib.Path | None = None):
    """Journal exact owner bytes durably before touching the profile."""
    state = state or system_config_state_dir()
    if source.resolve() == destination.resolve():
        raise ManifestError("staged system config must be separate from the profile")
    with system_config_lock(state):
        for receipt in state.glob("stage-*.json"):
            pending = json.loads(receipt.read_text())
            if not pending["restored"]:
                restore_system_config(pending, receipt)
        with _stage_system_config(source, destination, output, state) as record:
            yield record


@contextlib.contextmanager
def _stage_system_config(source, destination, output, state):
    original = destination.read_bytes() if destination.exists() else None
    digest = hashlib.sha256(original).hexdigest() if original is not None else None
    backup = state / (digest + ".original") if digest else None
    if backup is not None:
        durable_write(backup, original)
    record = {
        "source": str(source), "destination": str(destination),
        "sha256": sha256(source),
        "original_sha256": digest,
        "original_mode": destination.stat().st_mode & 0o777 if original is not None else None,
        "backup": str(backup) if backup else None,
        "output_receipt": str((output / "system-config-stage.json").resolve()),
        "restored": False,
    }
    receipt = state / ("stage-" + hashlib.sha256(str(destination.resolve()).encode()).hexdigest() + ".json")
    encoded = (json.dumps(record, indent=2) + "\n").encode()
    durable_write(receipt, encoded)
    durable_write(pathlib.Path(record["output_receipt"]), encoded)
    try:
        destination.parent.mkdir(parents=True, exist_ok=True)
        durable_write(destination, source.read_bytes(), record["original_mode"] or 0o600)
        if sha256(destination) != record["sha256"]:
            raise ManifestError("staged system config identity changed")
        yield record
    finally:
        restore_system_config(record, receipt)


def read_native_runtime_state(memory) -> dict[str, Any]:
    """Read the qualified NF/Loader layout without altering native state."""
    def words(address, count=1):
        memory.seek(address)
        return struct.unpack("<" + "I" * count, memory.read(count * 4))

    main = words(0x00d73300)[0]
    engines = words(main + 36)[0]
    vision = words(engines + 12 * 4)[0]
    viewport = words(words(vision + 40)[0])[0]
    if words(viewport)[0] != 0x00bd10bc:
        raise ManifestError("native runtime witness has an unqualified viewport vtable")
    config = words(viewport + 588)[0]
    display = words(config + (40 if words(config + 32)[0] else 36))[0]
    fields = words(display, 54)
    aa_count, aa_values = words(viewport + 460, 2)
    if not 1 <= aa_count <= 17:
        raise ManifestError("native runtime witness has an invalid AA sample table")
    present = words(viewport + 2496, 14)
    shader_count, shader_array = words(viewport + 1412, 2)
    if shader_count > 100000:
        raise ManifestError("native runtime witness has an invalid shader table")
    shader_names = set()
    shader_name_read_failures = 0
    for shader in words(shader_array, shader_count):
        try:
            fid = words(shader + 8)[0]
            if not fid:
                continue
            fid = words(fid + 48)[0] or fid
            length, characters = words(fid + 116, 2)
            if 0 < length <= 4096 and characters:
                memory.seek(characters)
                shader_names.add(memory.read(length * 2).decode("utf-16-le"))
        except (OSError, UnicodeError, struct.error):
            shader_name_read_failures += 1
    return {
        "layout": "tmnf-2.11.26-tmloader-2.12.0", "viewport": f"0x{viewport:08x}",
        "hardware_device": f"0x{words(0x00d6ea98)[0]:08x}",
        "present_parameters_words": list(present), "actual_aa_samples": present[4],
        "supported_aa_samples": list(words(aa_values, aa_count)),
        "display_words": list(fields), "vehicle_words": list(words(config + 344, 7)),
        "texture_quality": fields[18], "shader_quality": fields[19],
        "anisotropy_quality": fields[20], "shadow_quality": fields[21],
        "lightmap_quality": fields[22], "customize": fields[16], "preset": fields[17],
        "anti_aliasing_quality": fields[9], "motion_blur": bool(fields[28]),
        "viewport_shadow_quality": words(viewport + 584)[0],
        "loaded_shader_count": shader_count, "loaded_shader_names": sorted(shader_names),
        "shader_name_read_failures": shader_name_read_failures,
    }


def capture_native(*args, **kwargs):
    recover_system_configs()
    previous = {value: signal.getsignal(value) for value in (signal.SIGINT, signal.SIGTERM)}

    def interrupted(number, frame):
        # A second signal must not interrupt restoration during unwinding.
        for value in previous:
            signal.signal(value, signal.SIG_IGN)
        raise InterruptedError(f"native capture interrupted by signal {number}")

    try:
        for value in previous:
            signal.signal(value, interrupted)
        return _capture_native(*args, **kwargs)
    finally:
        for value, handler in previous.items():
            signal.signal(value, handler)


def _capture_native(
    manifest_path: pathlib.Path, manifest: dict[str, Any], repo: pathlib.Path,
    output: pathlib.Path, capture_renderdoc: bool = False,
    capture_particle_trace: bool = False,
    trace_particle_scheduler_calls: bool = False,
    trace_particle_gate_clocks_only: bool = False,
    capture_particle_random_state_only: bool = False,
    capture_flare_trace: bool = False,
    capture_vulkan_query_trace: bool = False,
) -> dict[str, Any]:
    values = roots(repo)
    verified = verify_assets(manifest, values)
    plugin = verify_native_helper(manifest, values)
    native = manifest["native"]
    prefix = pathlib.Path(values["tmuf_prefix"])
    destination = expand(native["plugin_destination"], values)
    replay = pathlib.Path(next(item["path"] for item in verified if item["role"] == "replay"))
    # The Wine prefix's user folder (FV_WINE_USER, else the login name).
    wine_user = os.environ.get("FV_WINE_USER", os.environ.get("USER", "user"))
    replay_folder = prefix / "drive_c/users" / wine_user / "Documents/TrackMania/Tracks/Replays"
    script_folder = prefix / "drive_c/users" / wine_user / "Documents/TMInterface/Scripts"
    staged_replay = replay_folder / native["staged_replay"]
    staged_map = None
    if "staged_map" in native:
        name = native["staged_map"]
        if not isinstance(name, str) or pathlib.Path(name).name != name or not name.lower().endswith(".challenge.gbx"):
            raise ManifestError("native.staged_map must be a Challenge.Gbx basename")
        staged_map = replay_folder.parent / "Challenges" / name
    input_script = script_folder / native["input_script"]
    output.mkdir(parents=True, exist_ok=True)
    renderdoc_tools = None
    renderdoc_existing: set[pathlib.Path] = set()
    renderdoc_frame_index = 0
    if capture_renderdoc:
        renderdoc_frame_index = renderdoc_capture_frame_index(
            manifest["renderdoc"], manifest["timeline"]["frames"])
        renderdoc_tools = verify_renderdoc(manifest, values)
        renderdoc_existing = set(output.glob("native-renderdoc*.rdc"))
    particle_trace = native.get("particle_trace") if capture_particle_trace else None
    if capture_particle_trace and particle_trace is None:
        raise ManifestError("capture-particle-trace requires native.particle_trace")
    flare_trace = native.get("flare_trace") if capture_flare_trace else None
    if capture_flare_trace and flare_trace is None:
        raise ManifestError("capture-flare-trace requires native.flare_trace")
    vulkan_query_trace = (
        native.get("vulkan_query_trace") if capture_vulkan_query_trace else None)
    if capture_vulkan_query_trace and vulkan_query_trace is None:
        raise ManifestError(
            "Vulkan query tracing requires native.vulkan_query_trace")
    if capture_vulkan_query_trace and not (
            capture_renderdoc and capture_flare_trace):
        raise ManifestError(
            "Vulkan query tracing requires RenderDoc and flare tracing")
    destination.parent.mkdir(parents=True, exist_ok=True)
    replay_folder.mkdir(parents=True, exist_ok=True)
    script_folder.mkdir(parents=True, exist_ok=True)

    existing_plugin = destination.read_bytes() if destination.exists() else None
    suppressed_plugins = {
        path: path.read_bytes()
        for path in destination.parent.glob("*.as") if path != destination
    }
    existing_replay = staged_replay.read_bytes() if staged_replay.exists() else None
    existing_map = staged_map.read_bytes() if staged_map is not None and staged_map.exists() else None
    existing_script = input_script.read_bytes() if input_script.exists() else None
    mutable_roles = {
        "system_config", "profile", "user_fid_cache", "pipeline_cache",
        "tminterface_builtin", "tminterface_config",
    }
    mutable_assets = {
        pathlib.Path(item["path"]): pathlib.Path(item["path"]).read_bytes()
        for item in verified if item["role"] in mutable_roles and not (
            item["role"] == "system_config" and "system_config_destination" in native)
    }
    xvfb: subprocess.Popen[bytes] | None = None
    lutris: subprocess.Popen[bytes] | None = None
    launch_log = None
    connection: socket.socket | None = None
    particle_trace_state: dict[str, Any] | None = None
    particle_gate_hook_tools: dict[str, Any] | None = None
    flare_trace_state: dict[str, Any] | None = None
    flare_hook_tools: dict[str, Any] | None = None
    vulkan_query_tools: dict[str, Any] | None = None
    staged_vulkan_layer: pathlib.Path | None = None
    existing_vulkan_layer: bytes | None = None
    renderdoc_process_id: int | None = None
    renderdoc_trigger: dict[str, Any] | None = None
    native_quit_sent = False
    display = native["display"]
    environment = os.environ.copy()
    environment.update(native.get("launch_environment", {}))
    environment["DISPLAY"] = f":{display}"
    for key in ("WAYLAND_DISPLAY", "XAUTHORITY", "DBUS_SESSION_BUS_ADDRESS"):
        environment.pop(key, None)
    if trace_particle_gate_clocks_only:
        assert particle_trace is not None
        particle_gate_hook_tools = build_particle_gate_hook(
            repo, output, verified, particle_trace, values)
        environment["FV_PARTICLE_GATE_TRACE_PATH"] = windows_z_path(
            particle_gate_hook_tools["log"])
        if capture_particle_random_state_only:
            environment["FV_PARTICLE_RANDOM_STATE_ONLY"] = "1"
            particle_gate_hook_tools["random_state_only"] = True
    if flare_trace is not None:
        flare_hook_tools = build_flare_state_hook(
            repo, output, verified, flare_trace, values)
        environment["FV_FLARE_STATE_TRACE_PATH"] = windows_z_path(
            flare_hook_tools["log"])
    if vulkan_query_trace is not None:
        vulkan_query_tools = build_vulkan_query_trace_layer(
            repo, output, vulkan_query_trace, values)
        staged_vulkan_layer = (
            pathlib.Path.home() / ".local/share/vulkan/implicit_layer.d" /
            "z_foreverviewer_query_trace.32.json")
        staged_vulkan_layer.parent.mkdir(parents=True, exist_ok=True)
        existing_vulkan_layer = (
            staged_vulkan_layer.read_bytes()
            if staged_vulkan_layer.exists() else None)
        shutil.copyfile(
            vulkan_query_tools["layer_manifest_path"], staged_vulkan_layer)
        environment["FV_ENABLE_VULKAN_QUERY_TRACE"] = "1"
        environment["FV_VULKAN_QUERY_TRACE_PATH"] = str(
            vulkan_query_tools["trace"])
    if capture_renderdoc:
        environment.update(renderdoc_capture_environment(output))
    screen_width, screen_height = native["screen"]
    staging = contextlib.ExitStack()
    staged_system_config = None
    native_process_id = None
    native_record_written = False
    existing_process_ids = {int(path.name) for path in pathlib.Path("/proc").iterdir()
                            if path.name.isdecimal()}
    try:
        if "system_config_destination" in native:
            config = pathlib.Path(next(item["path"] for item in verified
                                       if item["role"] == "system_config"))
            staged_system_config = staging.enter_context(stage_system_config(
                config, expand(native["system_config_destination"], values), output))
        for path in suppressed_plugins:
            path.unlink()
        shutil.copyfile(plugin, destination)
        shutil.copyfile(replay, staged_replay)
        if staged_map is not None:
            staged_map.parent.mkdir(parents=True, exist_ok=True)
            track = next(item["path"] for item in verified if item["role"] == "map")
            shutil.copyfile(track, staged_map)
        input_script.unlink(missing_ok=True)
        xvfb = subprocess.Popen(
            ["Xvfb", f":{display}", "-screen", "0",
             f"{screen_width}x{screen_height}x24", "-nolisten", "tcp", "-s", "0"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )
        time.sleep(0.5)
        if xvfb.poll() is not None:
            raise ManifestError(f"Xvfb display :{display} failed to start")
        launch_command = ["lutris", native["lutris_uri"]]
        with (output / "native-launch.log").open("wb") as launch_log:
            lutris = subprocess.Popen(
                launch_command, cwd=repo, env=environment,
                stdout=launch_log, stderr=subprocess.STDOUT,
            )
        if capture_renderdoc or "device_witness" in native or staged_system_config is not None:
            modded_executable = pathlib.Path(next(
                item["path"] for item in verified
                if item["role"] == "modded_executable"))
            native_process_id = wait_for_mapped_process(
                modded_executable, native["launch_timeout_seconds"],
                excluded_ids=existing_process_ids)
            if capture_renderdoc:
                renderdoc_process_id = native_process_id
        if particle_trace is not None:
            modded_executable = pathlib.Path(next(
                item["path"] for item in verified
                if item["role"] == "modded_executable"))
            particle_trace_state = start_particle_trace(
                particle_trace, modded_executable, output, values,
                particle_trace_boundary_count(
                    len(manifest["timeline"]["frames"]), capture_renderdoc),
                trace_particle_scheduler_calls,
                trace_particle_gate_clocks_only,
                particle_gate_hook_tools)
        if flare_trace is not None:
            assert flare_hook_tools is not None
            modded_executable = pathlib.Path(next(
                item["path"] for item in verified
                if item["role"] == "modded_executable"))
            flare_trace_state = start_flare_state_trace(
                flare_trace, modded_executable, flare_hook_tools, values)
        connection = wait_for_native_plugin(
            native["port"], native["launch_timeout_seconds"])
        connection.settimeout(native["launch_timeout_seconds"])
        buffer = bytearray()

        frames = manifest["timeline"]["frames"]
        renderdoc_time = (
            frames[renderdoc_frame_index]["presentation_time_ms"]
            if capture_renderdoc else None)
        native_command(
            connection, buffer,
            native_capture_request(
                frames, renderdoc_time,
                manifest["renderdoc"].get("capture_presentation", "second"),
                particle_clock_ack=(trace_particle_gate_clocks_only and
                    bool(environment.get("FV_PARTICLE_SCHEDULE_TRACE")))))
        native_command(
            connection, buffer,
            f"cadence {native['presentation_tick_interval_ms']}")
        native_command(connection, buffer, f"camera {native['camera_index']}")
        native_command(connection, buffer, f"speed {native['race_speed']}")
        # TMInterface can replace the vanilla speedometer with velocity
        # magnitude. Never inherit this user preference into native parity.
        native_command(
            connection, buffer, "exec set ingame_real_speed_display false")
        native_command(
            connection, buffer,
            f"interface {1 if race_interface_visible(manifest) else 0}")
        # The plugin socket can precede the game's profile/replay FID scan.
        # Dumping inputs before menu readiness can silently produce no file.
        time.sleep(native["menu_ready_delay_ms"] / 1000.0)
        if "input_script_source" in native:
            source = expand(native["input_script_source"], values)
            if not any(pathlib.Path(item["path"]) == source and
                       item["role"] == "native_input_script" for item in verified):
                raise ManifestError("native.input_script_source must be a verified native_input_script asset")
            shutil.copyfile(source, input_script)
        else:
            native_command(
                connection, buffer,
                f"exec dump_inputs {native['staged_replay']} {native['input_script']}",
            )
        deadline = time.monotonic() + 10.0
        while not input_script.is_file() and time.monotonic() < deadline:
            time.sleep(0.05)
        if not input_script.is_file():
            raise ManifestError("TMInterface did not dump the replay input script")
        input_digest = sha256(input_script)
        # Preserve the authored dump even when bootstrapping a new manifest.
        # A mismatched dump is evidence only; it never authorizes a capture.
        captured_inputs = output / "native-inputs.txt"
        shutil.copyfile(input_script, captured_inputs)
        if input_digest != native["input_script_sha256"]:
            raise ManifestError(
                f"dumped input script hash mismatch: expected "
                f"{native['input_script_sha256']}, got {input_digest}"
            )
        native_command(connection, buffer, f"inputs {native['input_script']}")
        if staged_map is not None:
            native_command(connection, buffer, f"exec map {staged_map.name}")
        execute_menu_actions(native, environment)
        enter_native_target_transfer(connection)

        frame_records = []
        outputs = []
        renderdoc_capture = None
        for frame_index, frame in enumerate(frames):
            capture_this_frame = (
                capture_renderdoc and frame_index == renderdoc_frame_index)
            capture_first_presentation = (
                capture_this_frame and
                manifest["renderdoc"].get(
                    "capture_presentation", "second") == "first")
            if capture_first_presentation:
                ready = receive_line(connection, buffer)
                expected_ready = (
                    f"renderdoc-ready {frame['presentation_time_ms']}")
                if ready != expected_ready:
                    raise ManifestError(
                        f"invalid RenderDoc native boundary: {ready!r}")
                assert renderdoc_tools is not None
                assert renderdoc_process_id is not None
                qrenderdoc = pathlib.Path(next(
                    item["path"] for item in renderdoc_tools
                    if item["role"] == "qrenderdoc"))
                renderdoc_trigger = trigger_renderdoc_capture(
                    repo, qrenderdoc, renderdoc_process_id, output, environment)
                connection.sendall(b"renderdoc-arm\n")
            header = receive_line(connection, buffer)
            fields = header.split()
            if len(fields) != 7 or fields[0] != "frame":
                raise ManifestError(f"invalid native frame header: {header!r}")
            race_time, tick_time, input_load_time, width, height, byte_count = map(
                int, fields[1:])
            if race_time != frame["presentation_time_ms"] or tick_time != race_time:
                raise ManifestError(
                    f"native frame ownership mismatch: race={race_time}, tick={tick_time}, "
                    f"expected={frame['presentation_time_ms']}"
                )
            if input_load_time >= 0:
                raise ManifestError(
                    f"native inputs were not attached during prestart: race={input_load_time}")
            if [width, height] != manifest["display"]["resolution"]:
                raise ManifestError(
                    f"native frame is {width}x{height}, expected "
                    f"{manifest['display']['resolution'][0]}x{manifest['display']['resolution'][1]}"
                )
            if (particle_trace_state is not None and
                    not particle_trace_state.get("gate_hook")):
                os.kill(particle_trace_state["process_id"], signal.SIGURG)
            pixels = receive_exact(connection, buffer, byte_count)
            telemetry = parse_native_telemetry(receive_line(connection, buffer))
            verify_expected_native_state(frame, telemetry)
            presentation = parse_native_presentation(receive_line(connection, buffer))
            camera = parse_native_camera(receive_line(connection, buffer))
            device_witness = None
            if "device_witness" in native:
                witness = native["device_witness"]
                with open(f"/proc/{native_process_id}/mem", "rb", buffering=0) as memory:
                    memory.seek(int(witness["address"], 16))
                    device_word, = struct.unpack("<I", memory.read(4))
                    known_layout = ("runtime_layout" in witness or any(
                        item["role"] == "modded_executable" and item["sha256"] ==
                        "8c5325d04a10d5e6921afb9931770279cca8cdfc7f66425b6365d0a870f5694a"
                        for item in verified))
                    runtime_state = read_native_runtime_state(memory) if known_layout else None
                device_witness = {"process_id": native_process_id,
                                  "address": witness["address"],
                                  "value": f"0x{device_word:08x}",
                                  "runtime_state": runtime_state}
                if device_word != int(witness["expected"], 16):
                    raise ManifestError(f"native device downgraded: {device_witness}")
                for key, expected in witness.get("expected_runtime", {}).items():
                    if runtime_state is None or runtime_state.get(key) != expected:
                        raise ManifestError(f"native runtime {key} differs from {expected}: {runtime_state}")
            wheel_physics = parse_native_wheel_physics(
                receive_line(connection, buffer))
            input_history = parse_native_input_history(
                receive_line(connection, buffer))
            dyna_history = parse_native_dyna_history(
                receive_line(connection, buffer))
            camera_history = parse_native_camera_history(
                receive_line(connection, buffer))
            particle_boundary = None
            if trace_particle_gate_clocks_only and environment.get("FV_PARTICLE_SCHEDULE_TRACE"):
                ready = receive_line(connection, buffer)
                if ready != f"particle-clock-ready {race_time}":
                    raise ManifestError(f"invalid particle clock boundary: {ready!r}")
                assert particle_trace_state is not None
                snapshot = output / f"native-{frame_index:06d}-particle-paints.log"
                snapshot.write_bytes(particle_trace_state["log"].read_bytes())
                from vehicle_particle_presentation_history import read_presentations
                paints, windows = read_presentations(snapshot)
                if not paints or next(reversed(paints)) not in windows:
                    raise ManifestError("capture boundary has no complete particle source window")
                ordinal = next(reversed(paints))
                particle_boundary = {
                    "paint_ordinal": ordinal,
                    "manager_engine_time_ms": paints[ordinal]["manager"],
                    "log": {"path": str(snapshot), "sha256": sha256(snapshot)},
                }
                connection.sendall(b"particle-clock-ack\n")
            if capture_this_frame:
                if not capture_first_presentation:
                    ready = receive_line(connection, buffer)
                    expected_ready = f"renderdoc-ready {race_time}"
                    if ready != expected_ready:
                        raise ManifestError(
                            f"invalid RenderDoc native boundary: {ready!r}")
                    assert renderdoc_tools is not None
                    assert renderdoc_process_id is not None
                    qrenderdoc = pathlib.Path(next(
                        item["path"] for item in renderdoc_tools
                        if item["role"] == "qrenderdoc"))
                    renderdoc_trigger = trigger_renderdoc_capture(
                        repo, qrenderdoc, renderdoc_process_id, output,
                        environment)
                    connection.sendall(b"renderdoc-arm\n")
                renderdoc_capture = wait_for_renderdoc_capture(
                    output, renderdoc_existing,
                    native["launch_timeout_seconds"])
                if (particle_trace_state is not None and
                        not particle_trace_state.get("gate_hook")):
                    os.kill(particle_trace_state["process_id"], signal.SIGURG)
            if presentation["render_race_times_ms"][-2:] != [race_time, race_time]:
                raise ManifestError(
                    "native target tick was not warm-presented immediately before capture")
            destination_frame = (
                output / f"native-{frame['output_frame']:06d}-{frame['name']}.ppm")
            write_bgra_ppm(destination_frame, width, height, pixels)
            output_record = {
                "path": str(destination_frame), "sha256": sha256(destination_frame)}
            outputs.append(output_record)
            frame_records.append({
                "simulation_tick": frame["simulation_tick"],
                "race_time_ms": race_time, "tick_time_ms": tick_time,
                "input_load_race_time_ms": input_load_time,
                "simulation_telemetry": telemetry,
                "presentation_telemetry": presentation,
                "camera_telemetry": camera,
                "device_witness": device_witness,
                "wheel_physics_telemetry": wheel_physics,
                "input_history_telemetry": input_history,
                "dyna_history_telemetry": dyna_history,
                "camera_history_telemetry": camera_history,
                "particle_presentation_boundary": particle_boundary,
                "output": output_record,
            })
        record = {
            "schema_version": 1, "manifest": str(manifest_path.resolve()),
            "manifest_sha256": sha256(manifest_path), "assets": verified,
            "capture_target": manifest["capture"]["target"],
            "launch_command": launch_command, "display": f":{display}",
            "launch_environment": native.get("launch_environment", {}),
            "staged_map": None if staged_map is None else {
                "path": str(staged_map), "sha256": sha256(staged_map)},
            "staged_system_config": staged_system_config,
            "presentation_tick_interval_ms": native[
                "presentation_tick_interval_ms"],
            "plugin": {"path": str(plugin), "sha256": sha256(plugin)},
            "suppressed_plugins": [
                {"path": str(path),
                 "sha256": hashlib.sha256(contents).hexdigest()}
                for path, contents in sorted(
                    suppressed_plugins.items(), key=lambda item: str(item[0]))
            ],
            "input_script": {"path": str(captured_inputs), "sha256": input_digest},
            "frames": frame_records,
            "outputs": outputs,
        }
        if capture_renderdoc:
            assert renderdoc_tools is not None
            assert renderdoc_capture is not None
            assert renderdoc_trigger is not None
            record["renderdoc"] = {
                "version": manifest["renderdoc"]["version"],
                "capture_key": manifest["renderdoc"]["capture_key"],
                "capture_presentation": manifest["renderdoc"].get(
                    "capture_presentation", "second"),
                "capture_frame": {
                    "index": renderdoc_frame_index,
                    "name": frames[renderdoc_frame_index]["name"],
                    "presentation_time_ms": frames[renderdoc_frame_index][
                        "presentation_time_ms"],
                },
                "tools": renderdoc_tools,
                "trigger": renderdoc_trigger,
                "capture": {
                    "path": str(renderdoc_capture),
                    "sha256": sha256(renderdoc_capture),
                },
            }
        if particle_trace is not None:
            assert particle_trace_state is not None
            record["particle_trace"] = finish_particle_trace(
                particle_trace_state, particle_trace)
            if capture_renderdoc:
                record["particle_trace"][
                    "renderdoc_completion_boundary_index"] = len(frames)
            particle_trace_state = None
        if flare_trace is not None:
            assert flare_trace_state is not None
            record["flare_trace"] = finish_flare_state_trace(
                flare_trace_state, flare_trace)
            flare_trace_state = None
        if vulkan_query_tools is not None:
            native_command(connection, buffer, "exec quit")
            native_quit_sent = True
            connection.close()
            connection = None
            assert renderdoc_process_id is not None
            deadline = time.monotonic() + native["launch_timeout_seconds"]
            process_path = pathlib.Path("/proc") / str(renderdoc_process_id)
            while process_path.exists() and time.monotonic() < deadline:
                time.sleep(0.05)
            if process_path.exists():
                raise ManifestError(
                    "native process did not exit before Vulkan trace parsing")
            trace_path = vulkan_query_tools["trace"]
            if not trace_path.is_file():
                raise ManifestError("native Vulkan query trace was not created")
            with trace_path.open("rb") as stream:
                with mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
                    summary = parse_native_vulkan_query_trace(data)
            record["vulkan_query_trace"] = {
                **summary,
                "trace": {"path": str(trace_path), "sha256": sha256(trace_path)},
                "compiler": vulkan_query_tools["compiler"],
                "source": vulkan_query_tools["source"],
                "library": vulkan_query_tools["library"],
                "layer_manifest": vulkan_query_tools["layer_manifest"],
            }
        record["native_speedometer_override"] = False
        (output / "native-run.json").write_text(
            json.dumps(record, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        native_record_written = True
        if not native_quit_sent:
            try:
                native_command(connection, buffer, "exec quit")
                native_quit_sent = True
            except (ManifestError, OSError):
                pass
        return record
    finally:
        if connection is not None:
            if not native_quit_sent:
                try:
                    connection.settimeout(5.0)
                    native_command(connection, bytearray(), "exec quit")
                except (ManifestError, OSError, UnicodeError):
                    pass
            connection.close()
        # Lutris is only the launcher. Wait for our native child before
        # restoring profile bytes it could otherwise overwrite at shutdown.
        if native_process_id is not None:
            process_path = pathlib.Path("/proc") / str(native_process_id)
            for timeout, shutdown_signal in ((10.0, signal.SIGTERM),
                                             (5.0, signal.SIGKILL)):
                deadline = time.monotonic() + timeout
                while process_path.exists() and time.monotonic() < deadline:
                    time.sleep(0.05)
                if not process_path.exists():
                    break
                try:
                    os.kill(native_process_id, shutdown_signal)
                except ProcessLookupError:
                    break
            deadline = time.monotonic() + 5.0
            while process_path.exists() and time.monotonic() < deadline:
                time.sleep(0.05)
        staging.close()
        if native_record_written and staged_system_config is not None:
            (output / "native-run.json").write_text(
                json.dumps(record, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        if particle_trace_state is not None:
            process = particle_trace_state.get("process")
            if process is not None and process.poll() is None:
                process.terminate()
                process.wait(timeout=10)
            stream = particle_trace_state.get("stream")
            if stream is not None and not stream.closed:
                stream.close()
        for process in (lutris, xvfb):
            if process is not None and process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
        if launch_log is not None:
            launch_log.close()
        for path, contents in ((destination, existing_plugin),
                               (staged_replay, existing_replay),
                               (input_script, existing_script)):
            if contents is None:
                path.unlink(missing_ok=True)
            else:
                path.write_bytes(contents)
        if staged_map is not None:
            if existing_map is None:
                staged_map.unlink(missing_ok=True)
            else:
                staged_map.write_bytes(existing_map)
        for path, contents in mutable_assets.items():
            path.write_bytes(contents)
        for path, contents in suppressed_plugins.items():
            path.write_bytes(contents)
        if staged_vulkan_layer is not None:
            if existing_vulkan_layer is None:
                staged_vulkan_layer.unlink(missing_ok=True)
            else:
                staged_vulkan_layer.write_bytes(existing_vulkan_layer)


def capture_viewer(
    manifest_path: pathlib.Path, manifest: dict[str, Any], repo: pathlib.Path,
    output: pathlib.Path, native_record: dict[str, Any] | None = None,
) -> dict[str, Any]:
    values = roots(repo)
    verified = verify_assets(manifest, values)
    commit = verify_viewer(manifest, repo, values)
    output.mkdir(parents=True, exist_ok=True)
    viewer = expand(manifest["viewer"]["binary"], values)
    if not viewer.is_file():
        raise ManifestError(f"missing viewer binary: {viewer}")
    width, height = manifest["display"]["resolution"]
    base_arguments = [str(argument).format_map(values) for argument in manifest["viewer"]["arguments"]]
    commands = []
    outputs = []
    environment = os.environ.copy()
    config = next(item for item in verified if item["role"] == "system_config")
    environment["FOREVERVIEWER_SYSTEM_CONFIG"] = config["path"]
    if not race_interface_visible(manifest):
        environment["FOREVERVIEWER_NO_HUD"] = "1"
    particle_random_state = None
    particle_random_checkpoint_value = None
    particle_random_birth_states = None
    particle_random_birth_state_overrides = environment.get(
        "FOREVERVIEWER_PARTICLE_RANDOM_BIRTH_STATE_OVERRIDES")
    if native_record is not None and "particle_trace" in native_record:
        captured_states = particle_trace_random_birth_states(
            native_record["particle_trace"])
        if captured_states:
            particle_random_birth_states = (
                particle_random_birth_state_stream(captured_states))
        else:
            particle_random_checkpoint_value = native_record[
                "particle_trace"].get("particle_random_state_at_call")
            if particle_random_checkpoint_value is not None:
                environment[
                    "FOREVERVIEWER_PARTICLE_RANDOM_STATE_AT_CALL"
                ] = particle_random_checkpoint_value
            else:
                particle_random_state = native_record["particle_trace"].get(
                    "particle_random_state_before_first_birth")
                if particle_random_state is not None:
                    environment[
                        "FOREVERVIEWER_PARTICLE_RANDOM_STATE_BEFORE_FIRST_BIRTH"
                    ] = particle_random_state
    frame_records = []
    for frame_index, frame in enumerate(manifest["timeline"]["frames"]):
        destination = output / f"viewer-{frame['output_frame']:06d}-{frame['name']}.ppm"
        particle_presentation_times = []
        if native_record is not None:
            native_frame = native_record["frames"][frame_index]
            particle_presentation_times = captured_particle_presentation_times(
                native_frame, frame["presentation_time_ms"])
        hud_presentation_history = []
        frame_environment = environment.copy()
        if native_record is not None and race_interface_visible(manifest):
            hud_presentation_history = captured_race_hud_presentation_history(
                native_record, frame_index)
            if hud_presentation_history:
                frame_environment[
                    "FOREVERVIEWER_RACE_HUD_PRESENTATION_HISTORY"] = ",".join(
                        f"{race_time}:{interface_time}"
                        for race_time, interface_time in
                        hud_presentation_history)
        command = [
            str(viewer), *base_arguments, "--camera", manifest["identity"]["camera"],
            "--width", str(width), "--height", str(height), "--capture", str(destination),
            "--capture-ms", str(frame["presentation_time_ms"]),
        ]
        command.extend(viewer_capture_target_arguments(manifest))
        command.extend(viewer_particle_random_birth_state_arguments(
            particle_random_birth_states,
            particle_random_birth_state_overrides))
        for presentation_time in particle_presentation_times:
            command.extend(["--particle-presentation-ms", str(presentation_time)])
        subprocess.run(command, cwd=repo, env=frame_environment, check=True)
        commands.append(command)
        output_record = {"path": str(destination), "sha256": sha256(destination)}
        outputs.append(output_record)
        frame_records.append({
            "output_frame": frame["output_frame"],
            "particle_presentation_times_ms": particle_presentation_times,
            "race_hud_presentation_count": len(hud_presentation_history),
            "race_hud_presentation_sha256": (
                None if not hud_presentation_history else hashlib.sha256(
                    ",".join(
                        f"{race_time}:{interface_time}"
                        for race_time, interface_time in
                        hud_presentation_history
                    ).encode("ascii")).hexdigest()),
            "particle_random_birth_state_count": (
                0 if particle_random_birth_states is None
                else len(particle_random_birth_states.split(","))),
            "particle_random_birth_state_override_count": (
                0 if particle_random_birth_state_overrides is None
                else len(particle_random_birth_state_overrides.split(","))),
            "output": output_record,
        })

    record = {
        "schema_version": 1, "manifest": str(manifest_path.resolve()),
        "manifest_sha256": sha256(manifest_path), "viewer_commit": commit,
        "capture_target": manifest["capture"]["target"],
        "assets": verified, "commands": commands, "frames": frame_records,
        "particle_random_state_before_first_birth": particle_random_state,
        "particle_random_state_at_call": particle_random_checkpoint_value,
        "particle_random_birth_state_count": (
            0 if particle_random_birth_states is None
            else len(particle_random_birth_states.split(","))),
        "particle_random_birth_states_sha256": (
            None if particle_random_birth_states is None
            else hashlib.sha256(
                particle_random_birth_states.encode("ascii")).hexdigest()),
        "outputs": outputs,
    }
    (output / "viewer-run.json").write_text(
        json.dumps(record, indent=2, sort_keys=True) + "\n", encoding="utf-8"
    )
    return record


def write_pair_record(
    manifest_path: pathlib.Path, output: pathlib.Path,
    native_record: dict[str, Any], viewer_record: dict[str, Any],
) -> dict[str, Any]:
    manifest = load_manifest(manifest_path)
    masks = manifest.get("comparison_masks", [])
    pairs = []
    for frame, native, viewer in zip(
            manifest["timeline"]["frames"], native_record["outputs"],
            viewer_record["outputs"], strict=True):
        frame_masks = [mask for mask in masks if mask["frame"] == frame["name"]]
        comparison = None
        if frame.get("compare", True):
            comparison = compare_ppm(
                pathlib.Path(native["path"]), pathlib.Path(viewer["path"]),
                frame_masks)
        pairs.append({
            "frame": frame["name"],
            "comparison_status": (
                "compared" if frame.get("compare", True) else "prime_only"),
            "native": native,
            "viewer": viewer,
            "comparison_masks": frame_masks,
            "comparison": comparison,
        })
    record = {
        "schema_version": 1,
        "manifest": str(manifest_path.resolve()),
        "manifest_sha256": sha256(manifest_path),
        "capture_target": native_record["capture_target"],
        "native_run_sha256": sha256(output / "native-run.json"),
        "viewer_run_sha256": sha256(output / "viewer-run.json"),
        "pairs": pairs,
    }
    (output / "paired-run.json").write_text(
        json.dumps(record, indent=2, sort_keys=True) + "\n", encoding="utf-8"
    )
    return record


def main(argv: list[str] | None = None) -> int:
    try:
        recover_system_configs()
    except (ManifestError, OSError) as error:
        print(f"race oracle: {error}", file=sys.stderr)
        return 1
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=pathlib.Path)
    subparsers = parser.add_subparsers(dest="command", required=True)
    subparsers.add_parser("verify", help="validate schema, assets, and viewer commit")
    capture = subparsers.add_parser("capture-viewer", help="reproduce all viewer frames")
    capture.add_argument("--output-dir", type=pathlib.Path, required=True)
    capture = subparsers.add_parser(
        "capture-native", help="reproduce all declared native frames")
    capture.add_argument("--output-dir", type=pathlib.Path, required=True)
    capture = subparsers.add_parser(
        "capture-renderdoc", help="capture native render state for one declared frame")
    capture.add_argument("--output-dir", type=pathlib.Path, required=True)
    particle_mode = capture.add_mutually_exclusive_group()
    particle_mode.add_argument(
        "--particle-trace", action="store_true",
        help="bind exact particle births and boundary slots to the render capture")
    particle_mode.add_argument(
        "--particle-gate-trace", action="store_true",
        help="bind guarded in-process particle records without debugger stops")
    capture.add_argument(
        "--flare-trace", action="store_true",
        help="bind exact LensFlareAdd state to the render capture")
    capture.add_argument(
        "--vulkan-query-trace", action="store_true",
        help="bind live Vulkan occlusion outcomes to the render capture")
    capture = subparsers.add_parser(
        "capture-particle-trace",
        help="capture native frames with exact particle-birth state")
    capture.add_argument("--output-dir", type=pathlib.Path, required=True)
    trace_mode = capture.add_mutually_exclusive_group()
    trace_mode.add_argument(
        "--scheduler-calls", action="store_true",
        help="also trace every scheduler call (perturbs presentation cadence)")
    trace_mode.add_argument(
        "--gate-clocks-only", action="store_true",
        help="trace only particle activation gates and their native clocks")
    capture = subparsers.add_parser(
        "capture-flare-trace",
        help="capture native frames with exact lens-flare fade state")
    capture.add_argument("--output-dir", type=pathlib.Path, required=True)
    capture = subparsers.add_parser(
        "capture-pair", help="reproduce all declared native/viewer frame pairs")
    capture.add_argument("--output-dir", type=pathlib.Path, required=True)
    capture.add_argument(
        "--particle-random-state", action="store_true",
        help="transfer a guarded native particle CRT checkpoint to the viewer")
    arguments = parser.parse_args(argv)
    repo = pathlib.Path(__file__).resolve().parents[1]
    try:
        manifest = load_manifest(arguments.manifest)
        validate_schema(manifest)
        if arguments.command == "verify":
            verify_assets(manifest, roots(repo))
            verify_viewer(manifest, repo, roots(repo))
            verify_native_helper(manifest, roots(repo))
            verify_renderdoc(manifest, roots(repo))
            if "particle_trace" in manifest["native"]:
                verify_particle_debugger(
                    manifest["native"]["particle_trace"], roots(repo))
                if "gate_hook_compiler" in manifest["native"]["particle_trace"]:
                    verify_particle_gate_hook_compiler(
                        manifest["native"]["particle_trace"], roots(repo))
            if "flare_trace" in manifest["native"]:
                verify_flare_hook_compiler(
                    manifest["native"]["flare_trace"], roots(repo))
            if "vulkan_query_trace" in manifest["native"]:
                verify_vulkan_query_trace_compiler(
                    manifest["native"]["vulkan_query_trace"], roots(repo))
        elif arguments.command == "capture-native":
            capture_native(arguments.manifest, manifest, repo, arguments.output_dir)
        elif arguments.command == "capture-renderdoc":
            native_record = capture_native(
                arguments.manifest, manifest, repo, arguments.output_dir,
                capture_renderdoc=True,
                capture_particle_trace=arguments.particle_trace or arguments.particle_gate_trace,
                trace_particle_gate_clocks_only=arguments.particle_gate_trace,
                capture_flare_trace=arguments.flare_trace,
                capture_vulkan_query_trace=arguments.vulkan_query_trace)
            extract_renderdoc_passes(
                manifest, repo, arguments.output_dir, native_record)
        elif arguments.command == "capture-particle-trace":
            capture_native(
                arguments.manifest, manifest, repo, arguments.output_dir,
                capture_particle_trace=True,
                trace_particle_scheduler_calls=arguments.scheduler_calls,
                trace_particle_gate_clocks_only=arguments.gate_clocks_only)
        elif arguments.command == "capture-flare-trace":
            capture_native(
                arguments.manifest, manifest, repo, arguments.output_dir,
                capture_flare_trace=True)
        elif arguments.command == "capture-pair":
            particle_gate_trace = arguments.particle_random_state
            native_record = capture_native(
                arguments.manifest, manifest, repo, arguments.output_dir,
                capture_particle_trace=particle_gate_trace,
                trace_particle_gate_clocks_only=particle_gate_trace,
                capture_particle_random_state_only=particle_gate_trace)
            viewer_record = capture_viewer(
                arguments.manifest, manifest, repo, arguments.output_dir,
                native_record)
            write_pair_record(
                arguments.manifest, arguments.output_dir,
                native_record, viewer_record)
        else:
            capture_viewer(arguments.manifest, manifest, repo, arguments.output_dir)
    except (ManifestError, OSError, subprocess.CalledProcessError) as error:
        print(f"race oracle: {error}", file=sys.stderr)
        return 1
    print(f"race oracle: {arguments.command} succeeded for {manifest['id']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
