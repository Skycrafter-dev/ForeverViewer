#!/usr/bin/env python3

import contextlib
import hashlib
import importlib.util
import io
import json
import pathlib
import signal
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock


sys.dont_write_bytecode = True
MODULE_PATH = pathlib.Path(__file__).parents[1] / "tools/race_oracle.py"
SPEC = importlib.util.spec_from_file_location("race_oracle", MODULE_PATH)
race_oracle = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(race_oracle)


def manifest(asset_path: pathlib.Path, digest: str) -> dict:
    return {
        "schema_version": 1, "id": "fixture",
        "identity": {
            "environment": "Stadium", "mood": "Day", "vehicle": "StadiumCar",
            "skin": "Default", "play_mode": "Race", "camera": "race",
        },
        "capture": {"target": "final"},
        "timeline": {"frames": [{
            "name": "start", "simulation_tick": 0,
            "presentation_time_ms": 0, "output_frame": 0,
        }]},
        "display": {
            "resolution": [1280, 960], "aspect_ratio": "4:3", "locale": "en",
            "settings": {key: "fixture" for key in race_oracle.REQUIRED_SETTINGS},
        },
        "runtime": {
            "lutris_game_id": 1, "lutris_config": "fixture", "prefix": "fixture",
            "wine": "fixture", "dxvk": "fixture", "gpu": "fixture", "driver": "fixture",
        },
        "renderdoc": {
            "version": "fixture", "capture_key": "F12",
            "draw_input_pipelines": ["[VS_c3a0b14] [FF FS]"],
            "capture_library": str(asset_path), "capture_library_sha256": digest,
            "layer_manifest": str(asset_path), "layer_manifest_sha256": digest,
            "replay_library": str(asset_path), "replay_library_sha256": digest,
            "qrenderdoc": str(asset_path), "qrenderdoc_sha256": digest,
            "renderdoccmd": str(asset_path), "renderdoccmd_sha256": digest,
        },
        "native": {
            "lutris_uri": "lutris:rungameid/1/profile", "display": 97,
            "screen": [1600, 1000], "port": 39091,
            "launch_timeout_seconds": 120, "menu_ready_delay_ms": 0,
            "presentation_tick_interval_ms": 10,
            "race_speed": 1,
            "camera_index": 1,
            "plugin": str(asset_path),
            "plugin_sha256": digest, "plugin_destination": str(asset_path),
            "staged_replay": "fixture.Replay.Gbx", "input_script": "fixture.txt",
            "input_script_sha256": "0" * 64,
            "menu_actions": [{"kind": "key", "key": "Return", "delay_ms": 0}],
            "particle_trace": {
                "debugger": str(asset_path), "debugger_sha256": digest,
                "gate_hook_compiler": str(asset_path),
                "gate_hook_compiler_sha256": digest,
                "group_emit_particles_address": "0x00564d30",
                "group_emit_one_part_address": "0x00563900",
                "group_emit_one_part_return_address": "0x00563a9b",
                "particle_consumer_address": "0x00563e30",
                "particle_consumer_return_address": "0x00563fc2",
                "particle_consumer_output_size": 92,
                "particle_sprite_submit_address": "0x00564137",
                "particle_sprite_submit_return_address": "0x0056413c",
                "particle_sprite_expand_address": "0x00978d80",
                "particle_sprite_expand_return_address": "0x00979517",
                "particle_sprite_expand_alternate_return_address": "0x00979545",
                "particle_sprite_visual_count_offset": 120,
                "particle_sprite_visual_points_offset": 124,
                "particle_sprite_point_size": 40,
                "particle_sprite_expand_output_offset": 96,
                "particle_sprite_vertex_size": 24,
                "particle_sprite_vertex_count": 4,
                "particle_gap_update_address": "0x00565950",
                "particle_gap_factory_return_address": "0x00565a8b",
                "particle_parameter_factory_address": "0x00563850",
                "vehicle_visual_update_address": "0x007cb8c0",
                "particle_set_active_address": "0x005693d0",
                "presentation_timer_manager_address": "0x00d731e0",
                "crt_rand_address": "0x009c227d",
                "crt_getptd_address": "0x004050a2",
                "birth_trace_capacity": 16, "attach_timeout_seconds": 30,
            },
        },
        "viewer": {
            "commit": "3991a65", "binary": "fixture",
            "binary_sha256": "0" * 64, "arguments": [],
        },
        "assets": [
            {"role": role, "path": str(asset_path), "sha256": digest}
            for role in sorted(race_oracle.REQUIRED_ASSET_ROLES)
        ],
    }


class RaceOracleTests(unittest.TestCase):
    def test_live_runtime_layout_records_effective_aa_and_quality_words(self):
        memory = io.BytesIO(bytes(0x00d73304))
        def put(address, *values):
            memory.seek(address)
            memory.write(struct.pack("<" + "I" * len(values), *values))
        put(0x00d73300, 0x1000)
        put(0x1000 + 36, 0x2000)
        put(0x2000 + 48, 0x3000)
        put(0x3000 + 40, 0x4000)
        put(0x4000, 0x5000)
        put(0x5000, 0x00bd10bc)
        put(0x5000 + 588, 0x7000)
        put(0x7000 + 36, 0x8000)
        fields = [0] * 54
        fields[16:23] = [1, 0, 3, 4, 5, 5, 3]
        fields[9], fields[28] = 5, 1
        put(0x8000, *fields)
        put(0x5000 + 460, 4, 0x9000)
        put(0x9000, 0, 2, 4, 8)
        put(0x5000 + 2496, 1280, 960, 21, 1, 8, *([0] * 9))
        put(0x5000 + 584, 5)
        put(0x00d6ea98, 0x00031004)
        put(0x5000 + 1412, 1, 0xa000)
        put(0xa000, 0xb000)
        put(0xb000 + 8, 0xc000)
        name = "GrassPC3.Shader.Gbx"
        put(0xc000 + 116, len(name), 0xd000)
        memory.seek(0xd000)
        memory.write(name.encode("utf-16-le"))
        result = race_oracle.read_native_runtime_state(memory)
        self.assertEqual(result["actual_aa_samples"], 8)
        self.assertEqual(result["supported_aa_samples"], [0, 2, 4, 8])
        self.assertEqual(result["shader_quality"], 4)
        self.assertEqual(result["shadow_quality"], 5)
        self.assertEqual(result["lightmap_quality"], 3)
        self.assertEqual(result["anti_aliasing_quality"], 5)
        self.assertTrue(result["motion_blur"])
        self.assertEqual(result["loaded_shader_names"], [name])
        put(0x8000 + 9 * 4, 0)
        put(0x8000 + 28 * 4, 0)
        result = race_oracle.read_native_runtime_state(memory)
        self.assertEqual(result["anti_aliasing_quality"], 0)
        self.assertFalse(result["motion_blur"])
        put(0x5000, 0xdeadbeef)
        with self.assertRaisesRegex(race_oracle.ManifestError, "vtable"):
            race_oracle.read_native_runtime_state(memory)

    def test_device_witness_schema_rejects_unqualified_layout_and_words(self):
        value = manifest(pathlib.Path("unused"), "0" * 64)
        value["native"]["device_witness"] = {"address": "0x00d123b8", "expected": "0x00031003"}
        race_oracle.validate_schema(value)
        value["native"]["device_witness"]["runtime_layout"] = "unknown"
        with self.assertRaisesRegex(race_oracle.ManifestError, "runtime_layout"):
            race_oracle.validate_schema(value)
        value["native"]["device_witness"] = {"address": "bad", "expected": "0x00031003"}
        with self.assertRaisesRegex(race_oracle.ManifestError, "hex word"):
            race_oracle.validate_schema(value)

    def test_system_config_staging_restores_original_on_success_and_failure(self):
        for fail in (False, True):
            for exists in (False, True):
                with self.subTest(fail=fail, exists=exists), tempfile.TemporaryDirectory() as folder:
                    root = pathlib.Path(folder)
                    source, destination = root / "pinned.Gbx", root / "owner.Gbx"
                    source.write_bytes(b"PC3 pinned\x00\xff")
                    original = b"owner exact\x00\xfe\r\n"
                    if exists:
                        destination.write_bytes(original)
                        destination.chmod(0o640)
                    try:
                        with race_oracle.stage_system_config(source, destination, root, root / "state") as record:
                            self.assertEqual(destination.read_bytes(), source.read_bytes())
                            self.assertEqual(record["sha256"], race_oracle.sha256(source))
                            destination.write_bytes(b"native rewrote the staged file")
                            if fail:
                                raise RuntimeError("capture failed")
                    except RuntimeError:
                        self.assertTrue(fail)
                    self.assertEqual(destination.read_bytes() if exists else destination.exists(),
                                     original if exists else False)
                    if exists:
                        self.assertEqual(destination.stat().st_mode & 0o777, 0o640)
                    self.assertEqual(source.read_bytes(), b"PC3 pinned\x00\xff")
                    receipt = json.loads((root / "system-config-stage.json").read_text())
                    self.assertTrue(receipt["restored"])

    def test_system_config_cannot_stage_over_itself(self):
        with tempfile.TemporaryDirectory() as folder:
            path = pathlib.Path(folder) / "config.Gbx"
            path.write_bytes(b"owner")
            with self.assertRaisesRegex(race_oracle.ManifestError, "separate"):
                with race_oracle.stage_system_config(path, path, pathlib.Path(folder)):
                    self.fail("must not enter")

    def test_system_config_persistent_recovery_after_abrupt_exit(self):
        with tempfile.TemporaryDirectory() as folder:
            root = pathlib.Path(folder)
            source, destination, state = root / "pinned", root / "owner", root / "state"
            source.write_bytes(b"pinned")
            destination.write_bytes(b"original exact\x00\xff\r\n")
            script = f"""
import sys, os
sys.path.insert(0, {str(MODULE_PATH.parent)!r})
import race_oracle as oracle
from pathlib import Path
with oracle.stage_system_config(Path({str(source)!r}), Path({str(destination)!r}),
                                Path({str(root)!r}), Path({str(state)!r})):
    os._exit(7)
"""
            result = subprocess.run([sys.executable, "-B", "-c", script], check=False)
            self.assertEqual(result.returncode, 7)
            self.assertEqual(destination.read_bytes(), b"pinned")
            receipt = json.loads((root / "system-config-stage.json").read_text())
            self.assertFalse(receipt["restored"])
            self.assertEqual(pathlib.Path(receipt["backup"]).read_bytes(), b"original exact\x00\xff\r\n")
            # Even verify with an invalid manifest must recover before loading it.
            with mock.patch.object(race_oracle, "system_config_state_dir", return_value=state):
                self.assertEqual(race_oracle.main([str(root / "missing.json"), "verify"]), 1)
            self.assertEqual(destination.read_bytes(), b"original exact\x00\xff\r\n")
            self.assertTrue(json.loads((root / "system-config-stage.json").read_text())["restored"])
            race_oracle.recover_system_configs(state)
            self.assertEqual(destination.read_bytes(), b"original exact\x00\xff\r\n")

    def test_system_config_signal_unwinds_capture_before_restoring(self):
        for interruption in (signal.SIGINT, signal.SIGTERM):
            with self.subTest(signal=interruption), tempfile.TemporaryDirectory() as folder:
                root = pathlib.Path(folder)
                source, destination, state = root / "pinned", root / "owner", root / "state"
                source.write_bytes(b"pinned")
                destination.write_bytes(b"owner exact\x00\xff")
                script = f"""
import sys, time
sys.path.insert(0, {str(MODULE_PATH.parent)!r})
import race_oracle as oracle
from pathlib import Path
oracle.system_config_state_dir = lambda: Path({str(state)!r})
def capture():
    with oracle.stage_system_config(Path({str(source)!r}), Path({str(destination)!r}), Path({str(root)!r})):
        print('READY', flush=True)
        time.sleep(60)
oracle._capture_native = capture
try:
    oracle.capture_native()
except InterruptedError:
    pass
"""
                process = subprocess.Popen([sys.executable, "-B", "-c", script], stdout=subprocess.PIPE)
                try:
                    self.assertEqual(process.stdout.readline(), b"READY\n")
                    process.send_signal(interruption)
                    self.assertEqual(process.wait(timeout=10), 0)
                finally:
                    if process.poll() is None:
                        process.kill()
                        process.wait()
                    process.stdout.close()
                self.assertEqual(destination.read_bytes(), b"owner exact\x00\xff")
                self.assertTrue(json.loads((root / "system-config-stage.json").read_text())["restored"])

    def test_system_config_corrupt_backup_fails_closed(self):
        with tempfile.TemporaryDirectory() as folder:
            root = pathlib.Path(folder)
            destination, backup = root / "owner", root / "backup"
            destination.write_bytes(b"staged")
            backup.write_bytes(b"corrupt")
            record = {"destination": str(destination), "backup": str(backup),
                      "original_sha256": "0" * 64, "restored": False}
            with self.assertRaisesRegex(race_oracle.ManifestError, "corrupt"):
                race_oracle.restore_system_config(record, root / "receipt")
            self.assertEqual(destination.read_bytes(), b"staged")

    def test_cli_recovers_even_before_help(self):
        with mock.patch.object(race_oracle, "recover_system_configs") as recovery:
            with contextlib.redirect_stdout(io.StringIO()), self.assertRaises(SystemExit) as stopped:
                race_oracle.main(["--help"])
            self.assertEqual(stopped.exception.code, 0)
            recovery.assert_called_once_with()

    def test_native_launch_environment_is_explicit_string_data(self):
        value = manifest(pathlib.Path("unused"), "0" * 64)
        value["native"]["launch_environment"] = {"MESA_VK_WSI_DEBUG": "sw", "PROTON_USE_XALIA": "0"}
        race_oracle.validate_schema(value)
        for invalid in ({"BAD=KEY": "value"}, {"A": 1}, {"A": "bad\0value"}, []):
            value["native"]["launch_environment"] = invalid
            with self.assertRaisesRegex(race_oracle.ManifestError, "launch_environment"):
                race_oracle.validate_schema(value)

    def test_input_discovery_remains_fail_closed_and_restores_staged_map(self):
        source = MODULE_PATH.read_text(encoding="utf-8")
        self.assertLess(source.index('shutil.copyfile(input_script, captured_inputs)'),
                        source.index('if input_digest != native["input_script_sha256"]:'))
        self.assertIn('raise ManifestError(\n                f"dumped input script hash mismatch', source)
        self.assertIn('staged_map.write_bytes(existing_map)', source)
        self.assertIn('staged_map.unlink(missing_ok=True)', source)
        self.assertEqual(source.count('staged_map.write_bytes(existing_map)'), 1)
        self.assertIn('connection.settimeout(5.0)', source)

    def test_wait_action_does_not_press_a_key_before_map_loading(self):
        with mock.patch.object(race_oracle.subprocess, "run") as run, mock.patch.object(race_oracle.time, "sleep") as sleep:
            run.return_value.stdout = "123\n"
            race_oracle.execute_menu_actions({"menu_actions": [{"kind": "wait", "delay_ms": 60000}]}, {})
            self.assertEqual(run.call_count, 2)  # Window discovery and focus only.
            sleep.assert_called_once_with(60.0)

    def test_group_birth_statistics_decode_float_words_offline(self):
        records = race_oracle.parse_particle_group_stats(
            "FV_PARTICLE_GROUP_STATS 0 0x10000000 0x20000000 2 7000 5000 1200 4 "
            "40000000 3f000000 3e19999a 3f800000 40000000 40400000 3f800000\n")
        self.assertEqual(records[0]["life_mean"], 2.0)
        self.assertEqual(records[0]["emitter_position"], [1.0,2.0,3.0])
        self.assertEqual(records[0]["alive_before_birth"], 1200)
        self.assertEqual(records[0]["emitter_intensity"], 1.0)

    def test_group_birth_statistics_reject_truncation_and_missing_records(self):
        with self.assertRaises(race_oracle.ManifestError):
            race_oracle.parse_particle_group_stats("FV_PARTICLE_GROUP_STATS 0")
        with self.assertRaises(race_oracle.ManifestError):
            race_oracle.parse_particle_group_stats(
                "FV_PARTICLE_GROUP_STATS 1 0x10000000 0x20000000 2 7000 5000 1200 4 "
                "40000000 3f000000 3e19999a 3f800000 40000000 40400000 3f800000")

    def test_particle_birth_parameters_preserve_all_native_words(self):
        words = [f"{index:08x}" for index in range(37)]
        line = "FV_PARTICLE_BIRTH_PARAMS 0 " + " ".join(words)
        self.assertEqual(race_oracle.parse_particle_birth_params(line),
                         [{"index": 0, "part_words_hex": words}])
        self.assertEqual(race_oracle.parse_particle_birth_params("other log"), [])
        for invalid in (line.rsplit(" ", 1)[0], line.replace(" 0 ", " 1 ", 1),
                        line.replace("00000024", "not-hex!")):
            with self.assertRaises(race_oracle.ManifestError):
                race_oracle.parse_particle_birth_params(invalid)

    def test_particle_draw_updates_keep_clock_repeats_and_native_group(self):
        line = "FV_PARTICLE_DRAW_UPDATE 1234abcd 9070 400 3 0"
        records = race_oracle.parse_particle_draw_updates(line + "\n" + line)
        self.assertEqual(len(records), 2)
        self.assertEqual(records[0], dict(group="0x1234abcd", clock_ms=9070,
                                         capacity=400, emission_mode=3, type_word_10=0))
        with self.assertRaises(race_oracle.ManifestError):
            race_oracle.parse_particle_draw_updates(line.rsplit(" ", 1)[0])

    def test_renderdoc_gate_trace_uses_in_process_capture(self):
        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(race_oracle, "recover_system_configs"), \
                mock.patch.object(race_oracle, "load_manifest", return_value={"id": "test"}), \
                mock.patch.object(race_oracle, "validate_schema"), \
                mock.patch.object(race_oracle, "capture_native", return_value={}) as capture, \
                mock.patch.object(race_oracle, "extract_renderdoc_passes"):
            self.assertEqual(race_oracle.main(["unused", "capture-renderdoc", "--output-dir",
                                              directory, "--particle-gate-trace"]), 0)
            self.assertTrue(capture.call_args.kwargs["capture_renderdoc"])
            self.assertTrue(capture.call_args.kwargs["capture_particle_trace"])
            self.assertTrue(capture.call_args.kwargs["trace_particle_gate_clocks_only"])

    def test_renderdoc_gate_trace_does_not_require_debugger_boundaries(self):
        with tempfile.TemporaryDirectory() as directory:
            output = pathlib.Path(directory)
            (output / "renderdoc-passes.json").write_text('{"passes": []}')
            record = {"renderdoc": {"tools": [{"role": "qrenderdoc", "path": "unused"}],
                                     "capture": {"path": "unused"}},
                      "particle_trace": {"gate_clocks_only": True}}
            with mock.patch.object(race_oracle.subprocess, "run") as run, \
                    mock.patch.object(race_oracle, "finalize_renderdoc_passes", return_value={"passes": []}):
                run.return_value.returncode = 0
                run.return_value.stdout = ""
                race_oracle.extract_renderdoc_passes(
                        {"display": {"resolution": [1280, 960]},
                         "renderdoc": {"draw_input_pipelines": []}},
                        MODULE_PATH.parents[1], output, record)
            self.assertNotIn("particle_vertex_bindings", record["renderdoc"])
            self.assertIn("particle_vertex_binding_limitation", record["renderdoc"])

    def test_exact_native_target_transfer_has_no_wall_clock_deadline(self):
        class SocketFixture:
            def __init__(self):
                self.timeout = 120

            def settimeout(self, timeout):
                self.timeout = timeout

        connection = SocketFixture()
        race_oracle.enter_native_target_transfer(connection)
        self.assertIsNone(connection.timeout)

    def test_checked_start_oracle_preserves_early_acceleration_sequence(self):
        path = (MODULE_PATH.parents[1] / "artifacts/oracle/manifests" /
                "a01-start-scene-b0a7115.json")
        if not path.exists():
            self.skipTest("oracle manifest not in this checkout")
        value = race_oracle.load_manifest(path)
        race_oracle.validate_schema(value)
        self.assertEqual(value["capture"]["target"], "scene_before_hud")
        self.assertEqual(
            [frame["presentation_time_ms"] for frame in
             value["timeline"]["frames"]],
            [0, 10, 100, 250, 500, 750, 1000, 1500, 2000])
        self.assertEqual(
            value["renderdoc"]["capture_frame"], "acceleration-01000")

    def test_checked_prestart_oracle_preserves_native_cue_boundaries(self):
        path = (MODULE_PATH.parents[1] / "artifacts/oracle/manifests" /
                "a01-prestart-final-b6179f2.json")
        if not path.exists():
            self.skipTest("oracle manifest not in this checkout")
        value = race_oracle.load_manifest(path)
        race_oracle.validate_schema(value)
        self.assertEqual(
            [frame["presentation_time_ms"] for frame in
             value["timeline"]["frames"]],
            [-2600, -2100, -2050, -2000, -1700, -1200, -1150, -1100,
             -800, -200, -150, -110, -100, -90, 0, 400, 450, 500])
        self.assertFalse(value["timeline"]["frames"][0]["compare"])
        self.assertTrue(all(
            frame.get("compare", True)
            for frame in value["timeline"]["frames"][1:]))
        self.assertEqual(
            value["renderdoc"]["capture_frame"],
            "countdown-one-empty-minus-00100")
        self.assertEqual(
            value["native"]["presentation_tick_interval_ms"], 10)
        masks = value["comparison_masks"]
        self.assertEqual(
            [mask["frame"] for mask in masks],
            ["countdown-one-empty-minus-00100"] * 2)
        self.assertEqual(
            [sum(x_end - x_begin for _, x_begin, x_end in
                 mask.get("spans", [])) +
             sum((x_end - x_begin) * (y_end - y_begin)
                 for x_begin, y_begin, x_end, y_end in
                 mask.get("rectangles", []))
             for mask in masks],
            [21772, 9043])

    def test_race_hud_history_excludes_target_transfer_warm_paints(self):
        native_record = {"frames": [
            {"presentation_telemetry": {
                "render_race_times_ms": [-860, -850, -850],
                "render_plugin_times_ms": [100, 140, 180],
            }},
            {"presentation_telemetry": {
                "render_race_times_ms":
                    [-860, -850, -850, -850, -840, -840],
                "render_plugin_times_ms": [100, 140, 180, 220, 240, 260],
            }},
        ]}
        self.assertEqual(
            race_oracle.captured_race_hud_presentation_history(
                native_record, 1),
            [(-860, 100), (-850, 220), (-850, 260)])

    def test_checked_slide_oracle_preserves_particle_history_sequence(self):
        root = MODULE_PATH.parents[1] / "artifacts/oracle/manifests"
        if not (root / "a01-slide-3991a65.json").exists():
            self.skipTest("oracle manifests not in this checkout")
        values = [race_oracle.load_manifest(root / name) for name in (
            "a01-slide-3991a65.json", "a01-slide-final-3991a65.json")]
        for value in values:
            race_oracle.validate_schema(value)
            self.assertEqual(
                [frame["presentation_time_ms"] for frame in
                 value["timeline"]["frames"]],
                [9710, 9730])
            self.assertEqual(
                value["renderdoc"]["capture_frame"], "smoke-09730")
            self.assertEqual(
                value["native"]["presentation_tick_interval_ms"], 10)
        self.assertEqual(
            values[0]["native"]["plugin_sha256"],
            values[1]["native"]["plugin_sha256"])
        self.assertEqual(
            [value["viewer"]["commit"] for value in values],
            ["f2713a9", "f2713a9"])
        self.assertEqual(
            [value["viewer"]["binary_sha256"] for value in values],
            ["4d18cf365ffbf317c46a872aba577dfac0c8eaca2b221c72bf754bad57979f21"] * 2)
        self.assertEqual(
            values[0]["native"]["particle_trace"]["birth_trace_capacity"], 512)
        masks = values[1]["comparison_masks"]
        cards = masks[:2]
        sidebars = masks[2:]
        self.assertEqual(
            [mask["frame"] for mask in cards],
            ["smoke-prime-09710", "smoke-09730"])
        self.assertEqual(
            [sum(x_end - x_begin for _, x_begin, x_end in mask["spans"])
             for mask in cards],
            [21772, 21772])
        self.assertEqual(cards[0]["spans"], cards[1]["spans"])
        self.assertEqual(
            [mask["native_evidence"]["state_events"] for mask in cards],
            [[3684, 3700, 3709, 3724], [3686, 3702, 3711, 3726]])
        self.assertEqual(
            [sum(x_end - x_begin for _, x_begin, x_end in mask["spans"]) +
             sum((x_end - x_begin) * (y_end - y_begin)
                 for x_begin, y_begin, x_end, y_end in mask["rectangles"])
             for mask in sidebars],
            [9046, 9046])
        self.assertEqual(
            [mask["native_evidence"]["draw_events"] for mask in sidebars],
            [[3742, 3745], [3744, 3747]])

    def test_native_helper_presents_target_tick_before_capture(self):
        helper = (MODULE_PATH.parent / "tmi/FVParityAutoload.as").read_text(
            encoding="ascii")
        self.assertEqual(helper.count("Graphics::ForceGameRender();"), 3)
        self.assertEqual(helper.count("simManager.Resync();"), 3)
        arm = helper[helper.index("void FvWaitRenderDocArm()"):
                     helper.index("void FvHandleRequest(")]
        self.assertGreater(arm.index("captureSim.Resync();"),
                           arm.index('while (arm != "renderdoc-arm\\n")'))
        self.assertLess(
            helper.index("simManager.Resync();"),
            helper.index("Graphics::ForceGameRender();"))
        warmup = helper.index("if (fvCaptureRenderPass == 0)")
        capture = helper.index("Graphics::CaptureScreenshot(size)")
        self.assertLess(warmup, capture)
        self.assertIn(
            "fvRenderPluginTimes[renderIndex] = Time::Now;", helper)
        self.assertLess(
            helper.index("Text::FormatInt(fvRenderRaceTimes[i])"),
            helper.index("Text::FormatUInt(fvRenderPluginTimes[i])"))
        self.assertIn("simManager.RaceTime % fvPresentationTickInterval", helper)
        cadence = helper.index(
            "simManager.RaceTime % fvPresentationTickInterval")
        self.assertNotIn("simManager.RaceTime >= 0", helper[cadence - 160:cadence])
        self.assertIn(
            'SetVariable("speed", Text::ParseFloat(request.Substr(6)))',
            helper)

    def test_requires_native_race_speed_for_input_playback(self):
        value = manifest(pathlib.Path("unused"), "0" * 64)
        value["native"]["race_speed"] = 5
        with self.assertRaisesRegex(race_oracle.ManifestError, "race_speed must be 1"):
            race_oracle.validate_schema(value)

    def test_sets_native_race_speed_before_dumping_inputs(self):
        source = MODULE_PATH.read_text(encoding="utf-8")
        self.assertLess(
            source.index('f"speed {native[\'race_speed\']}"'),
            source.index('f"exec dump_inputs {native[\'staged_replay\']}'))

    def test_disables_modded_speedometer_before_loading_inputs(self):
        source = MODULE_PATH.read_text(encoding="utf-8")
        self.assertLess(
            source.index('"exec set ingame_real_speed_display false"'),
            source.index('f"inputs {native[\'input_script\']}"'))
        self.assertIn('record["native_speedometer_override"] = False', source)

    def test_rejects_non_tick_native_presentation_cadence(self):
        value = manifest(pathlib.Path("unused"), "0" * 64)
        value["native"]["presentation_tick_interval_ms"] = 16
        with self.assertRaisesRegex(race_oracle.ManifestError, "native 10 ms"):
            race_oracle.validate_schema(value)

    def test_accepts_natural_native_paints(self):
        value = manifest(pathlib.Path("unused"), "0" * 64)
        value["native"]["presentation_tick_interval_ms"] = 0
        race_oracle.validate_schema(value)

    def test_queues_all_native_frame_targets_before_race(self):
        frames = [
            {"presentation_time_ms": 9730},
            {"presentation_time_ms": 9740},
        ]
        self.assertEqual(
            race_oracle.native_capture_request(frames), "capture 9730,9740")
        self.assertEqual(
            race_oracle.native_capture_request(frames, 9740),
            "capture 9730,9740;renderdoc=9740")
        self.assertEqual(
            race_oracle.native_capture_request(frames, 9740, "first"),
            "capture 9730,9740;renderdoc=9740:first")
        self.assertEqual(
            race_oracle.native_capture_request(frames, 9740, "first", particle_clock_ack=True),
            "capture 9730,9740;renderdoc=9740:first;particle-clock-ack")

    def test_scene_target_hides_native_race_interface(self):
        value = manifest(pathlib.Path("unused"), "0" * 64)
        value["capture"]["target"] = "scene_before_hud"
        self.assertFalse(race_oracle.race_interface_visible(value))
        self.assertEqual(
            race_oracle.viewer_capture_target_arguments(value), ["--no-hud"])

    def test_final_target_retains_viewer_race_interface(self):
        value = manifest(pathlib.Path("unused"), "0" * 64)
        self.assertEqual(value["capture"]["target"], "final")
        self.assertEqual(race_oracle.viewer_capture_target_arguments(value), [])

    def test_rejects_unknown_capture_target(self):
        value = manifest(pathlib.Path("unused"), "0" * 64)
        value["capture"]["target"] = "opaque_car"
        with self.assertRaisesRegex(race_oracle.ManifestError, "capture.target"):
            race_oracle.validate_schema(value)

    def test_rejects_nondefault_renderdoc_capture_key(self):
        value = manifest(pathlib.Path("unused"), "0" * 64)
        value["renderdoc"]["capture_key"] = "F11"
        with self.assertRaisesRegex(race_oracle.ManifestError, "must be F12"):
            race_oracle.validate_schema(value)

    def test_renderdoc_capture_targets_pid_before_triggering_next_frame(self):
        with tempfile.TemporaryDirectory() as directory:
            output = pathlib.Path(directory)

            def run(command, *, env, stdout, stderr):
                self.assertEqual(command[1], "--python")
                self.assertEqual(env["FOREVERVIEWER_RENDERDOC_TARGET_PID"], "1234")
                pathlib.Path(
                    env["FOREVERVIEWER_RENDERDOC_TRIGGER_PATH"]
                ).write_text(json.dumps({
                    "api": "Vulkan", "ident": 38920, "pid": 1234,
                    "target": "wine_preloader",
                }), encoding="utf-8")
                return mock.Mock(returncode=0)

            with mock.patch.object(
                    race_oracle.subprocess, "run", side_effect=run):
                record = race_oracle.trigger_renderdoc_capture(
                    MODULE_PATH.parents[1], pathlib.Path("/checked/qrenderdoc"),
                    1234, output, {"DISPLAY": ":999"})
            self.assertEqual(record["pid"], 1234)
            self.assertEqual(record["ident"], 38920)

        source = (MODULE_PATH.parent / "renderdoc_trigger_capture.py").read_text(
            encoding="utf-8")
        self.assertIn("candidate.GetPID() == expected_pid", source)
        self.assertIn("target.TriggerCapture(1)", source)

    def test_renderdoc_capture_enables_native_dxvk_annotations(self):
        with tempfile.TemporaryDirectory(prefix="native capture ") as directory:
            output = pathlib.Path(directory)
            original = {"DISPLAY": ":98", "WINEPREFIX": "isolated-prefix",
                        "DXVK_CONFIG_FILE": "audited-config", "DXVK_DEBUG": "capture"}
            environment = original.copy()
            overrides = race_oracle.renderdoc_capture_environment(output)
            environment.update(overrides)
            self.assertEqual(overrides, {
                "ENABLE_VULKAN_RENDERDOC_CAPTURE": "1",
                "DXVK_DEBUG": "markers",
                "RENDERDOC_CAPFILE": str(output / "native-renderdoc"),
            })
            for key in ("DISPLAY", "WINEPREFIX", "DXVK_CONFIG_FILE"):
                self.assertEqual(environment[key], original[key])
            self.assertEqual(original["DXVK_DEBUG"], "capture")


    def test_accepts_complete_manifest_and_verifies_hashes(self):
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "asset"
            path.write_bytes(b"native evidence")
            digest = hashlib.sha256(path.read_bytes()).hexdigest()
            value = manifest(path, digest)
            race_oracle.validate_schema(value)
            verified = race_oracle.verify_assets(value, {})
            self.assertEqual(len(verified), len(race_oracle.REQUIRED_ASSET_ROLES))
            renderdoc = race_oracle.verify_renderdoc(value, {})
            self.assertEqual(len(renderdoc), len(race_oracle.RENDERDOC_FILES))
            debugger, debugger_digest = race_oracle.verify_particle_debugger(
                value["native"]["particle_trace"], {})
            self.assertEqual(debugger, path)
            self.assertEqual(debugger_digest, digest)
            compiler, compiler_digest = (
                race_oracle.verify_particle_gate_hook_compiler(
                    value["native"]["particle_trace"], {}))
            self.assertEqual(compiler, path)
            self.assertEqual(compiler_digest, digest)

    def test_rejects_unversioned_particle_trace_address(self):
        value = manifest(pathlib.Path("unused"), "0" * 64)
        value["native"]["particle_trace"]["group_emit_one_part_address"] = "563900"
        with self.assertRaisesRegex(race_oracle.ManifestError, "eight-digit hex"):
            race_oracle.validate_schema(value)

    def test_rejects_unversioned_particle_gate_hook_compiler(self):
        value = manifest(pathlib.Path("unused"), "0" * 64)
        value["native"]["particle_trace"][
            "gate_hook_compiler_sha256"] = "unknown"
        with self.assertRaisesRegex(race_oracle.ManifestError, "lowercase SHA-256"):
            race_oracle.validate_schema(value)

    def test_rejects_incomplete_particle_consumer_output(self):
        value = manifest(pathlib.Path("unused"), "0" * 64)
        value["native"]["particle_trace"]["particle_consumer_output_size"] = 91
        with self.assertRaisesRegex(race_oracle.ManifestError, "must be 92"):
            race_oracle.validate_schema(value)

    def test_rejects_inexact_particle_sprite_layout(self):
        value = manifest(pathlib.Path("unused"), "0" * 64)
        value["native"]["particle_trace"]["particle_sprite_point_size"] = 36
        with self.assertRaisesRegex(race_oracle.ManifestError, "must be 40"):
            race_oracle.validate_schema(value)
        value = manifest(pathlib.Path("unused"), "0" * 64)
        value["native"]["particle_trace"]["particle_sprite_vertex_count"] = 6
        with self.assertRaisesRegex(race_oracle.ManifestError, "must be 4"):
            race_oracle.validate_schema(value)

    def test_particle_trace_script_records_entry_abi_and_pre_birth_seed(self):
        trace = manifest(pathlib.Path("unused"), "0" * 64)["native"][
            "particle_trace"]
        script = race_oracle.particle_trace_gdb_script(trace, 2, True)
        self.assertIn("catch signal SIGURG", script)
        self.assertIn("FV_PARTICLE_CAPTURE_BOUNDARY", script)
        self.assertIn("FV_PARTICLE_BOUNDARY_SLOT", script)
        self.assertIn("break *0x00564d30", script)
        self.assertIn("break *0x00563900", script)
        self.assertIn("break *0x00563a9b", script)
        self.assertIn("break *0x00563e30", script)
        self.assertIn("break *0x00563fc2", script)
        self.assertIn("read_memory(output, 92)", script)
        self.assertIn("break *0x00564137", script)
        self.assertIn("break *0x0056413c", script)
        self.assertIn("break *0x00978d80", script)
        self.assertIn("break *0x00979517", script)
        self.assertIn("break *0x00979545", script)
        self.assertIn("break *0x00565950", script)
        self.assertIn("break *0x00563850", script)
        self.assertIn("break *0x009c227d", script)
        self.assertIn("FV_PARTICLE_CRT_CALL", script)
        self.assertIn("if $_thread == $fv_particle_thread", script)
        self.assertIn("enable 5 6 7 8", script)
        self.assertIn("enable 9 10 11", script)
        self.assertIn("point_index * 40, 40", script)
        self.assertIn("read_memory(output, 96)", script)
        self.assertIn("((void* (*)())0x004050a2)()", script)
        self.assertIn("*(unsigned int*)($esp+4)", script)
        self.assertIn("*(unsigned int*)($esp+12)", script)
        self.assertIn("set $fv_parameters = *(unsigned int*)($esp+16)", script)
        self.assertIn("*(float*)($fv_parameters+44)", script)
        self.assertIn("FV_PARTICLE_BIRTH_CONTEXT", script)
        self.assertIn("inferior.read_memory(edi + 0x7c, 4)", script)
        self.assertIn("inferior.read_memory(esi + 0x3c, 4)", script)
        self.assertIn("except (gdb.MemoryError, OverflowError)", script)
        self.assertIn("$fv_ptd[5]", script)
        self.assertIn("if $fv_completed_birth_count == 16", script)
        self.assertIn("$fv_capture_boundary_count == 2", script)

    def test_birth_only_trace_omits_scheduler_breakpoint(self):
        trace = manifest(pathlib.Path("unused"), "0" * 64)["native"][
            "particle_trace"]
        script = race_oracle.particle_trace_gdb_script(trace, 1, False)
        self.assertNotIn("break *0x00564d30", script)
        self.assertIn("break *0x00563900", script)
        self.assertIn("FV_PARTICLE_BIRTH_PRE %u %d", script)

    def test_extracts_first_four_native_mark_gates_from_visual_update(self):
        activations = []
        for index in range(18):
            activations.append({
                "visual_update_index": 7,
                "vehicle": "0x01020304",
                "visual_time_ms": 12260,
                "state_sample_time_ms": 12260,
                "wheel_index": index if index < 4 else 0,
                "active": index in (0, 1, 2, 4),
            })
        self.assertEqual(
            race_oracle.particle_mark_gate_updates(activations), [{
                "visual_update_index": 7,
                "vehicle": "0x01020304",
                "visual_time_ms": 12260,
                "state_sample_time_ms": 12260,
                "active_wheels": [0, 1, 2],
            }])

    def test_rejects_incomplete_native_particle_gate_update(self):
        with self.assertRaisesRegex(race_oracle.ManifestError, "expected 18"):
            race_oracle.particle_mark_gate_updates([{
                "visual_update_index": 1,
                "wheel_index": 0,
            }])

    def test_gate_hook_snapshot_only_omits_partial_tail(self):
        tail = [{"visual_update_index": 2, "wheel_index": 0}]
        self.assertEqual(race_oracle.particle_mark_gate_updates(
            tail, allow_trailing_partial=True), [])
        with self.assertRaisesRegex(race_oracle.ManifestError, "expected 18"):
            race_oracle.particle_mark_gate_updates(
                [{"visual_update_index": 1, "wheel_index": 0}] + tail,
                allow_trailing_partial=True)

    def test_parses_particle_capture_boundaries(self):
        boundaries = race_oracle.parse_particle_capture_boundaries(
            "noise\n"
            "FV_PARTICLE_CAPTURE_BOUNDARY 0 2574 1 3 2 1 10 18\n"
            "FV_PARTICLE_CAPTURE_BOUNDARY 1 2601 2 5 4 3 20 36\n", 2)
        self.assertEqual(
            [value["scheduler_call_count"] for value in boundaries],
            [2574, 2601])
        self.assertEqual(
            [value["completed_prefix_birth_count"] for value in boundaries],
            [1, 2])
        self.assertEqual(
            [value["evaluated_particle_prefix_count"] for value in boundaries],
            [3, 5])
        self.assertEqual(
            [value["sprite_submission_prefix_count"] for value in boundaries],
            [2, 4])
        self.assertEqual(
            [value["sprite_expansion_prefix_count"] for value in boundaries],
            [1, 3])
        self.assertEqual(
            [value["crt_call_prefix_count"] for value in boundaries],
            [10, 20])
        self.assertEqual(
            [value["emitter_activation_prefix_count"] for value in boundaries],
            [18, 36])
        with self.assertRaisesRegex(race_oracle.ManifestError, "expected 2"):
            race_oracle.parse_particle_capture_boundaries(
                "FV_PARTICLE_CAPTURE_BOUNDARY 0 2574 1 3 2 1 10 18\n", 2)

    def test_attaches_complete_particle_slots_at_capture_boundaries(self):
        slot = "01" * 148
        boundaries = race_oracle.parse_particle_capture_boundaries(
            "FV_PARTICLE_CAPTURE_BOUNDARY 0 0 2 0 0 0 20 0\n", 1)
        race_oracle.attach_particle_boundary_slots(
            "FV_PARTICLE_BOUNDARY_SLOT 0 0 0x29000000 " + slot + "\n" +
            "FV_PARTICLE_BOUNDARY_SLOT 0 1 0x29000094 " + slot + "\n",
            boundaries)
        self.assertEqual(
            [value["pointer"] for value in boundaries[0]["particle_slots"]],
            ["0x29000000", "0x29000094"])
        self.assertEqual(boundaries[0]["particle_slots"][0]["size"], 148)
        with self.assertRaisesRegex(race_oracle.ManifestError, "1 completed slots"):
            race_oracle.attach_particle_boundary_slots(
                "FV_PARTICLE_BOUNDARY_SLOT 0 0 0x29000000 " + slot + "\n",
                boundaries)

    def test_parses_particle_scheduler_calls(self):
        calls = race_oracle.parse_particle_scheduler_trace(
            "noise\n"
            "FV_PARTICLE_SCHEDULER 0 0x27bf1d10 0 12221 0x00568724\n"
            "FV_PARTICLE_SCHEDULER 1 0x27bf1d10 1 12221 0x00568724\n")
        self.assertEqual([call["group_index"] for call in calls], [0, 1])
        self.assertEqual([call["visual_time_ms"] for call in calls], [12221, 12221])
        self.assertEqual({call["caller"] for call in calls}, {"0x00568724"})

    def test_parses_particle_consumer_evaluations(self):
        slot = "01" * 148
        output = "02" * 92
        consumers = race_oracle.parse_particle_consumers(
            f"FV_PARTICLE_CONSUMER 0 12196 0x29000000 {slot} {output}\n",
            1, 92)
        self.assertEqual(consumers[0]["visual_time_ms"], 12196)
        self.assertEqual(consumers[0]["particle_slot"]["size"], 148)
        self.assertEqual(consumers[0]["evaluated_state"]["size"], 92)
        with self.assertRaisesRegex(race_oracle.ManifestError, "expected 2"):
            race_oracle.parse_particle_consumers(
                f"FV_PARTICLE_CONSUMER 0 12196 0x29000000 {slot} {output}\n",
                2, 92)

    def test_binds_particle_evaluation_to_exact_birth_slot(self):
        slot = {"pointer": "0x29000000", "size": 148, "hex": "01" * 148}
        evaluations = [{"particle_slot": dict(slot)}]
        race_oracle.bind_particle_evaluations_to_births(
            evaluations, [{"index": 4, "particle_slot": dict(slot)}])
        self.assertEqual(evaluations[0]["completed_birth_index"], 4)
        self.assertEqual(evaluations[0]["particle_slot_pointer"], "0x29000000")
        self.assertEqual(
            evaluations[0]["particle_slot_sha256"],
            hashlib.sha256(bytes.fromhex(slot["hex"])).hexdigest())
        self.assertEqual(
            [value["offset"] for value in
             evaluations[0]["birth_slot_bookkeeping"]],
            [132, 140])
        mutated = bytearray(bytes.fromhex(slot["hex"]))
        mutated[132:136] = (2).to_bytes(4, "little")
        mutated[140:144] = (0).to_bytes(4, "little")
        evaluations[0]["particle_slot"]["hex"] = mutated.hex()
        race_oracle.bind_particle_evaluations_to_births(
            evaluations, [{"index": 4, "particle_slot": dict(slot)}])
        self.assertEqual(evaluations[0]["completed_birth_index"], 4)
        self.assertEqual(
            evaluations[0]["birth_slot_bookkeeping"], [{
                "offset": 132,
                "birth_value": 0x01010101,
                "evaluation_value": 2,
            }, {
                "offset": 140,
                "birth_value": 0x01010101,
                "evaluation_value": 0,
            }])
        evaluations[0]["particle_slot"]["hex"] = "02" * 148
        race_oracle.bind_particle_evaluations_to_births(
            evaluations, [{"index": 4, "particle_slot": dict(slot)}])
        self.assertIsNone(evaluations[0]["completed_birth_index"])
        self.assertIsNone(evaluations[0]["birth_slot_bookkeeping"])

    def test_rejects_invalid_particle_birth_payload_size(self):
        with self.assertRaisesRegex(race_oracle.ManifestError, "expected 148"):
            race_oracle.particle_birth_payload("00")

    def test_parses_and_binds_particle_sprite_submission(self):
        point = "03" * 40
        submissions = race_oracle.parse_particle_sprite_submissions(
            f"FV_PARTICLE_SPRITE_SUBMIT 0 1 0x27000000 0x29000000 4 "
            f"{point}\n", 1, 40)
        evaluations = [{
            "completed_birth_index": 3,
            "particle_slot_pointer": "0x28000000",
            "particle_slot_sha256": "01" * 32,
        }, {
            "completed_birth_index": 5,
            "particle_slot_pointer": "0x29000000",
            "particle_slot_sha256": "02" * 32,
        }]
        race_oracle.bind_particle_submissions_to_evaluations(
            submissions, evaluations)
        self.assertEqual(submissions[0]["particle_evaluation_index"], 1)
        self.assertEqual(submissions[0]["point_index"], 4)
        self.assertEqual(submissions[0]["point_pointer"], "0x290000a0")
        self.assertEqual(submissions[0]["point"]["size"], 40)
        self.assertEqual(submissions[0]["completed_birth_index"], 5)
        self.assertEqual(submissions[0]["particle_slot_pointer"], "0x29000000")
        self.assertEqual(submissions[0]["particle_slot_sha256"], "02" * 32)
        submissions[0]["particle_evaluation_index"] = 2
        with self.assertRaisesRegex(race_oracle.ManifestError, "only 2"):
            race_oracle.bind_particle_submissions_to_evaluations(
                submissions, evaluations)

    def test_parses_and_binds_particle_sprite_expansion(self):
        point = "03" * 40
        vertices = "04" * 96
        expansions = race_oracle.parse_particle_sprite_expansions(
            "FV_PARTICLE_SPRITE_EXPAND 0 0x27000000 0x290000a0 "
            f"0x2a000000 0x2a000060 {point} {vertices}\n",
            1, 40, 24, 4)
        submissions = [{
            "index": 7,
            "point_pointer": "0x290000a0",
            "point": {"size": 40, "hex": point},
            "completed_birth_index": 5,
            "particle_slot_pointer": "0x29000000",
            "particle_slot_sha256": "02" * 32,
        }]
        race_oracle.bind_particle_expansions_to_submissions(
            expansions, submissions)
        self.assertEqual(expansions[0]["vertices"]["count"], 4)
        self.assertEqual(expansions[0]["vertices"]["stride"], 24)
        self.assertEqual(expansions[0]["vertices"]["size"], 96)
        self.assertEqual(expansions[0]["sprite_submission_index"], 7)
        self.assertEqual(expansions[0]["completed_birth_index"], 5)
        self.assertEqual(expansions[0]["particle_slot_pointer"], "0x29000000")
        self.assertEqual(expansions[0]["particle_slot_sha256"], "02" * 32)
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "advance by 96"):
            race_oracle.parse_particle_sprite_expansions(
                "FV_PARTICLE_SPRITE_EXPAND 0 0x27000000 0x290000a0 "
                f"0x2a000000 0x2a00005c {point} {vertices}\n",
                1, 40, 24, 4)

    def test_parses_exact_particle_birth_sequence(self):
        slot = "00" * 148
        births = race_oracle.parse_particle_trace(
            "noise\n"
            "FV_PARTICLE_BIRTH_PRE 0 17 0x27bf1d10 0 0 12221 0x0116fd54 0x0f064620 "
            "1 0 0 0 1 0 0 0 1 -1.25 2.5 3.75\n"
            "FV_PARTICLE_BIRTH_CONTEXT 0 0x00564f96 0x28000000 0x28100000 "
            "1 4 0x2810abcd 1 -2.0 -3.0 -4.0\n"
            "FV_PARTICLE_BIRTH_POST 0 0xd94a8ea2\n"
            f"FV_PARTICLE_SLOT 0 0x29000000 {slot}\n"
            "FV_PARTICLE_BIRTH_PRE 1 17 0x27bf1d10 0 1 12221 0x0116fd54 0xd94a8ea2 "
            "1 0 0 0 1 0 0 0 1 1.25 2.5 3.75\n"
            "FV_PARTICLE_BIRTH_CONTEXT 1 0x00564f96 0x28000000 0x28100000 "
            "1 4 0x2810dcba 1 2.0 3.0 4.0\n"
            "FV_PARTICLE_BIRTH_POST 1 0x413d4874\n"
            f"FV_PARTICLE_SLOT 1 0x29000094 {slot}\n",
            2)
        self.assertEqual([birth["emitter_index"] for birth in births], [0, 1])
        self.assertEqual([birth["scheduler_call_index"] for birth in births], [17, 17])
        self.assertEqual([birth["birth_time_ms"] for birth in births], [12221, 12221])
        self.assertEqual(
            [birth["crt_seed_before_birth"] for birth in births],
            ["0x0f064620", "0xd94a8ea2"])
        self.assertEqual([birth["crt_calls"] for birth in births], [10, 10])
        self.assertEqual(
            [birth["emitter_transform"][9] for birth in births],
            [-1.25, 1.25])
        self.assertEqual([birth["emission_mode"] for birth in births], [4, 4])
        self.assertEqual({birth["caller"] for birth in births}, {"0x00564f96"})
        self.assertEqual(
            [birth["activation_pending"] for birth in births], [True, True])
        self.assertEqual(
            births[0]["previous_emitter_position"], [-2.0, -3.0, -4.0])
        self.assertEqual(births[0]["particle_slot"]["size"], 148)
        birth_only = race_oracle.parse_particle_trace(
            "FV_PARTICLE_BIRTH_PRE 0 -1 0x27bf1d10 0 0 12221 "
            "0x0116fd54 0x0f064620 1 0 0 0 1 0 0 0 1 -1.25 2.5 3.75\n"
            "FV_PARTICLE_BIRTH_CONTEXT 0 0x00564f96 0x00000001 0x28100000 "
            "0 0 0x00000000 0 0 0 0\n"
            "FV_PARTICLE_BIRTH_POST 0 0xd94a8ea2\n"
            f"FV_PARTICLE_SLOT 0 0x29000000 {slot}\n", 1)
        self.assertIsNone(birth_only[0]["scheduler_call_index"])
        self.assertFalse(birth_only[0]["caller_context_valid"])
        self.assertIsNone(birth_only[0]["emission_mode"])
        with self.assertRaisesRegex(race_oracle.ManifestError, "expected 2"):
            race_oracle.parse_particle_trace(
                "FV_PARTICLE_BIRTH_PRE 0 17 0x27bf1d10 0 0 12221 "
                "0x0116fd54 0x0f064620 1 0 0 0 1 0 0 0 1 -1.25 2.5 3.75\n"
                "FV_PARTICLE_BIRTH_CONTEXT 0 0x00564f96 0x28000000 0x28100000 "
                "1 4 0x2810abcd 1 -2.0 -3.0 -4.0\n"
                "FV_PARTICLE_BIRTH_POST 0 0xd94a8ea2\n"
                f"FV_PARTICLE_SLOT 0 0x29000000 {slot}\n", 2)

    def test_finds_process_by_exact_mapped_executable(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            executable = root / "TmForever.exe"
            executable.write_bytes(b"native")
            process = root / "proc" / "1234"
            process.mkdir(parents=True)
            (process / "maps").write_text(
                f"00400000-00401000 r--p 00000000 00:00 1 {executable.resolve()}\n",
                encoding="utf-8")
            self.assertEqual(
                race_oracle.wait_for_mapped_process(
                    executable, 1, root / "proc"),
                1234)
            other = root / "proc" / "5678"
            other.mkdir()
            (other / "maps").write_text((process / "maps").read_text())
            self.assertEqual(race_oracle.wait_for_mapped_process(
                executable, 1, root / "proc", excluded_ids={1234}), 5678)

    def test_counts_msvc_crt_calls_between_captured_birth_states(self):
        self.assertEqual(
            race_oracle.msvc_crt_call_count("0xf9afd669", "0x3df1acd3"),
            10)
        with self.assertRaisesRegex(race_oracle.ManifestError, "not reachable"):
            race_oracle.msvc_crt_call_count("0x00000001", "0x00000001", 4)

    def test_parses_and_binds_particle_crt_call_ownership(self):
        states = [0x12345678]
        for _ in range(34):
            states.append((states[-1] * 214013 + 2531011) & 0xffffffff)
        trace = "\n".join(
            f"FV_PARTICLE_CRT_CALL {index} {index // 20} 0x27aae318 12150 "
            f"{index // 10} 0x00563980 4294967295 0x00000000 "
            f"4294967295 0x00000000 "
            f"0x27aae318 0x0116fd54 {12150 + index // 10} 0x28000000 "
            f"0x{0x00563a00 + index:08x} 0x{state:08x}"
            for index, state in enumerate(states))
        calls = race_oracle.parse_particle_crt_calls(trace)
        births = [{
            "crt_seed_before_birth": f"0x{states[0]:08x}",
            "crt_seed_after_birth": f"0x{states[10]:08x}",
            "crt_calls": 10,
        }, {
            "crt_seed_before_birth": f"0x{states[20]:08x}",
            "crt_seed_after_birth": f"0x{states[30]:08x}",
            "crt_calls": 10,
        }]
        race_oracle.bind_particle_crt_calls_to_births(calls, births)
        self.assertEqual(
            [birth["crt_call_index_before_birth"] for birth in births],
            [0, 20])
        self.assertEqual(
            [birth["parameter_factory_call_index"] for birth in births],
            [0, 2])
        self.assertEqual(
            {birth["parameter_factory_caller"] for birth in births},
            {"0x00563980"})
        self.assertEqual(
            [birth["parameter_factory_time_ms"] for birth in births],
            [12150, 12152])
        self.assertEqual(
            {birth["parameter_factory_source"] for birth in births},
            {"0x0116fd54"})
        self.assertEqual(
            {birth["parameter_factory_owner"] for birth in births},
            {"0x27aae318"})
        self.assertEqual(calls[11]["caller"], "0x00563a0b")
        self.assertEqual(calls[11]["parameter_factory_call_index"], 1)
        self.assertEqual(calls[11]["gap_update_index"], 0)
        self.assertEqual(calls[21]["gap_update_index"], 1)
        self.assertEqual(calls[21]["gap_update_time_ms"], 12150)
        self.assertIsNone(calls[11]["gap_entry_index"])
        self.assertIsNone(calls[11]["gap_entry"])
        self.assertEqual(
            calls[11]["parameter_factory_caller"], "0x00563980")
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "state sequence"):
            race_oracle.parse_particle_crt_calls(
                trace.replace(f"0x{states[1]:08x}", "0x00000000", 1))

    def test_parses_native_particle_emitter_activation_ownership(self):
        trace = "\n".join([
            "FV_PARTICLE_EMITTER_ACTIVE 0 1 0x27100000 0x27200000 "
            "0x27300000 5 0 1 12320 12310 12320 2097152",
            "FV_PARTICLE_EMITTER_ACTIVE 1 1 0x27100000 0x27200080 "
            "0x27300080 5 1 0 12320 12310 12320 2097152",
            "FV_PARTICLE_EMITTER_ACTIVE 2 2 0x27100000 0x27200100 "
            "0x27300100 5 0 0 12330 12320 12330 2097152",
        ])
        activations = race_oracle.parse_particle_emitter_activations(trace)
        self.assertEqual(
            [entry["visual_update_index"] for entry in activations],
            [1, 1, 2])
        self.assertEqual(
            [entry["wheel_index"] for entry in activations], [0, 1, 0])
        self.assertEqual(
            [entry["active"] for entry in activations], [True, False, False])
        self.assertEqual(
            [entry["visual_time_ms"] for entry in activations],
            [12320, 12320, 12330])
        self.assertEqual(
            activations[0]["state_sample_time_ms"], 12310)
        self.assertEqual(activations[0]["prediction_sample_time_ms"], 12320)
        self.assertEqual(activations[0]["sample_window_flags"], 2097152)
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "not contiguous"):
            race_oracle.parse_particle_emitter_activations(
                trace.replace("ACTIVE 1 ", "ACTIVE 3 "))
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "inconsistent clocks"):
            race_oracle.parse_particle_emitter_activations(
                trace.replace("1 0 12320 12310", "1 0 12321 12310"))

    def test_parses_native_particle_random_state_boundary(self):
        trace = "\n".join([
            "FV_PARTICLE_RANDOM_STATE 0 0x8ec788b1",
            "FV_PARTICLE_RANDOM_STATE 1 0xd4d2a75b",
        ])
        states = race_oracle.parse_particle_random_states(trace)
        self.assertEqual(
            [entry["state_before_birth"] for entry in states],
            ["0x8ec788b1", "0xd4d2a75b"])
        self.assertEqual(
            race_oracle.particle_random_checkpoint(states),
            "10:0xd4d2a75b")
        self.assertEqual(
            race_oracle.particle_random_birth_state_stream(states),
            "0x8ec788b1,0xd4d2a75b")
        grouped = race_oracle.parse_particle_random_states("\n".join([
            "FV_PARTICLE_RANDOM_STATE 0 0x8ec788b1 0x23753850 "
            "0x28065908 0x00000001",
            "FV_PARTICLE_RANDOM_STATE 1 0xd4d2a75b 0x23753850 "
            "0x28065908 0x00000001",
            "FV_PARTICLE_RANDOM_STATE 2 0x7ab0f7ed 0x0ba63d40 "
            "0x28065908 0x00000000",
        ]))
        self.assertEqual(
            [entry["capture_group_object"] for entry in grouped],
            ["0x23753850", "0x23753850", "0x0ba63d40"])
        self.assertTrue(all(
            entry["global_birth_order"] for entry in grouped))
        self.assertEqual(
            race_oracle.particle_random_birth_state_stream(grouped),
            "*:0x8ec788b1,*:0xd4d2a75b,*:0x7ab0f7ed")
        detailed = race_oracle.particle_trace_random_birth_states({
            "births": [{
                "index": 0,
                "group_index": 1,
                "emitter_index": 2,
                "emission_mode": 4,
                "crt_seed_before_birth": "0x8ec788b1",
            }, {
                "index": 1,
                "group_index": 1,
                "emitter_index": 2,
                "emission_mode": None,
                "crt_seed_before_birth": "0xd4d2a75b",
            }, {
                "index": 2,
                "group_index": 0,
                "emitter_index": 3,
                "emission_mode": None,
                "crt_seed_before_birth": "0x7ab0f7ed",
            }],
        })
        self.assertEqual(
            race_oracle.particle_random_birth_state_stream(detailed),
            "1/2:0x8ec788b1,1/2:0xd4d2a75b,0:0x7ab0f7ed")
        stream = "1/0:0x8ec788b1,1/1:0xd4d2a75b"
        self.assertEqual(
            race_oracle.viewer_particle_random_birth_state_arguments(
                stream, "84:0xd4d2a75b,89:0x262eff1d"),
            ["--particle-random-states-before-birth", stream,
             "--particle-random-birth-state-overrides",
             "84:0xd4d2a75b,89:0x262eff1d"])
        self.assertEqual(
            race_oracle.viewer_particle_random_birth_state_arguments(None),
            [])
        self.assertEqual(grouped[0]["owner"], "0x28065908")
        self.assertEqual(grouped[2]["argument"], "0x00000000")
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "not contiguous"):
            race_oracle.particle_random_birth_state_stream([
                {"index": 1, "state_before_birth": "0xd4d2a75b"}])
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "not contiguous"):
            race_oracle.parse_particle_random_states(
                trace.replace("STATE 1 ", "STATE 2 "))

    def test_parses_exact_native_flare_fade_and_submission_state(self):
        capture = struct.pack(
            "<22I", race_oracle.FLARE_CAPTURE_MAGIC, 2, 0, 1, 1, 0, 0,
            0x28624ccc, 0x23cb8408, 250, 0x3c23d70a,
            0x3e3851ec, 0x3e70a3d7,
            0x28624ccc, 0x23cb8408, 250, 0x3f000000,
            0x3e800000, 0x3e900000, 0x3ea00000, 0x3eb00000,
            0x3e70a3d7)
        parsed = race_oracle.parse_native_flare_capture(capture)
        self.assertEqual(parsed["states"], [{
            "index": 0,
            "record_pointer": "0x28624ccc",
            "source_pointer": "0x23cb8408",
            "race_time_ms": 250,
            "frame_delta_bits": "0x3c23d70a",
            "previous_intensity_bits": "0x3e3851ec",
            "visible_intensity_bits": "0x3e70a3d7",
        }])
        self.assertEqual(parsed["submissions"], [{
            "index": 0,
            "record_pointer": "0x28624ccc",
            "source_pointer": "0x23cb8408",
            "race_time_ms": 250,
            "record_words_24_38": [
                "0x3f000000", "0x3e800000", "0x3e900000",
                "0x3ea00000", "0x3eb00000", "0x3e70a3d7",
            ],
        }])
        mismatch = bytearray(capture)
        struct.pack_into("<I", mismatch, 28 + 24 + 8, 251)
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "state/submission mismatch"):
            race_oracle.parse_native_flare_capture(bytes(mismatch))
        with self.assertRaisesRegex(race_oracle.ManifestError, "dropped 1"):
            race_oracle.parse_native_flare_capture(
                struct.pack("<7I", race_oracle.FLARE_CAPTURE_MAGIC,
                            2, 0, 0, 0, 1, 0))

        draw_capture = struct.pack(
            "<15I", race_oracle.FLARE_CAPTURE_MAGIC, 3, 0, 0, 0, 0, 0,
            0, 1, 0, 100, 4, 0, 44, 0x0097c8ed)
        self.assertEqual(
            race_oracle.parse_native_flare_capture(draw_capture)["draws"],
            [{
                "index": 0,
                "race_time_ms": 100,
                "primitive_type": 4,
                "start_vertex": 0,
                "primitive_count": 44,
                "return_address": "0x0097c8ed",
            }])
        draw_capture_v4 = struct.pack(
            "<16I", race_oracle.FLARE_CAPTURE_MAGIC, 4, 0, 0, 0, 0, 0,
            0, 1, 0, 100, 4, 0, 44, 0x0098cdce, 0x0097e140)
        self.assertEqual(
            race_oracle.parse_native_flare_capture(draw_capture_v4)["draws"][
                0]["parent_return_address"],
            "0x0097e140")
        quad_capture_v5 = struct.pack(
            "<37I", race_oracle.FLARE_CAPTURE_MAGIC, 5, 0, 1, 1, 0, 0,
            0, 0, 0, 0, 1, 0,
            0x28001000, 0x27000000, 100, 1, 2, 3,
            0x28001000, 0x27000000, 100,
            0x7fffffff, 1, 2, 3, 4, 5,
            100, 0x28000000, 0x29000000, 0x009a3f8e,
            0x7fffffff, 0x28001028, 2, 3, 4)
        self.assertEqual(
            race_oracle.parse_native_flare_capture(quad_capture_v5)["quads"],
            [{
                "index": 0,
                "race_time_ms": 100,
                "renderer_pointer": "0x28000000",
                "output_pointer": "0x29000000",
                "return_address": "0x009a3f8e",
                "input_words": [
                    "0x7fffffff", "0x28001028", "0x00000002",
                    "0x00000003", "0x00000004"],
                "flare_submission_index": 0,
                "flare_record_pointer": "0x28001000",
                "packed_color": "0x7fffffff",
            }])
        quad_capture_v6 = bytearray(quad_capture_v5)
        struct.pack_into("<I", quad_capture_v6, 4, 6)
        quad_capture_v6.extend(struct.pack("<I", 0x7fffffff))
        parsed_v6 = race_oracle.parse_native_flare_capture(
            bytes(quad_capture_v6))["quads"][0]
        self.assertEqual(parsed_v6["prepared_color"], "0x7fffffff")
        struct.pack_into("<I", quad_capture_v6, len(quad_capture_v6) - 4, 0)
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "changed its prepared color"):
            race_oracle.parse_native_flare_capture(bytes(quad_capture_v6))

        quad_capture_v7 = struct.pack(
            "<44I", race_oracle.FLARE_CAPTURE_MAGIC, 7, 0, 1, 1, 0, 0,
            0, 0, 0, 0, 1, 0,
            0x28001000, 0x27000000, 100, 1, 2, 3, 5, 0,
            0x28001000, 0x27000000, 100,
            0x7fffffff, 1, 2, 3, 4, 5, 5, 1,
            100, 0x28000000, 0x29000000, 0x009a3f8e,
            0x7fffffff, 0x28001028, 2, 3, 4, 0x7fffffff, 5, 2)
        parsed_v7 = race_oracle.parse_native_flare_capture(
            quad_capture_v7)["quads"][0]
        self.assertEqual(parsed_v7["frame_index"], 5)
        self.assertEqual(parsed_v7["sequence"], 2)
        self.assertEqual(parsed_v7["latest_submission_index"], 0)
        self.assertFalse(parsed_v7["color_changed_since_submission"])
        duplicate_sequence = bytearray(quad_capture_v7)
        struct.pack_into("<I", duplicate_sequence,
                         len(duplicate_sequence) - 4, 1)
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "duplicate event sequence"):
            race_oracle.parse_native_flare_capture(bytes(duplicate_sequence))

        query_capture_v8 = bytearray(quad_capture_v7)
        struct.pack_into("<I", query_capture_v8, 4, 8)
        query_capture_v8[52:52] = struct.pack("<3I", 0, 3, 0)
        query_capture_v8.extend(struct.pack(
            "<33I",
            0x28100000, 0xffffffff, 0, 9, 0, 0, 0, 0xffffffff,
            0x00912345, 5, 3,
            0x28100000, 100, 1, 9, 1, 0, 0, 0xffffffff,
            0x00922345, 5, 4,
            0x28100000, 100, 2, 9, 0, 4, 0, 17,
            0x00932345, 6, 5))
        parsed_v8 = race_oracle.parse_native_flare_capture(
            bytes(query_capture_v8))["queries"]
        self.assertEqual([event["kind"] for event in parsed_v8],
                         ["create", "issue", "get_data"])
        self.assertIsNone(parsed_v8[0]["data_value"])
        self.assertEqual(parsed_v8[2]["data_value"], 17)
        self.assertEqual(parsed_v8[2]["return_address"], "0x00932345")

        query_capture_v9 = bytearray(query_capture_v8)
        struct.pack_into("<I", query_capture_v9, 4, 9)
        query_capture_v9[64 + race_oracle.FLARE_CAPTURE_RECORD_V7_SIZE:
                         64 + race_oracle.FLARE_CAPTURE_RECORD_V7_SIZE] = (
            struct.pack(
                "<14I", 1, 17, 0x4455,
                10, 11, 12, 13,
                0x4400, 0x4401, 0x4402, 0x4403,
                2, 1, 3))
        occlusion = race_oracle.parse_native_flare_capture(
            bytes(query_capture_v9))["states"][0]["occlusion"]
        self.assertTrue(occlusion["initialized"])
        self.assertEqual(occlusion["accumulated_samples"], 17)
        self.assertEqual(occlusion["generation"], 0x4455)
        self.assertEqual(
            [slot["query_index"] for slot in occlusion["slots"]],
            [10, 11, 12, 13])
        self.assertEqual(occlusion["issue_index"], 2)
        self.assertEqual(occlusion["read_index"], 1)
        self.assertEqual(occlusion["pending_count"], 3)

        query_draw_capture_v10 = struct.pack(
            "<25I", race_oracle.FLARE_CAPTURE_MAGIC, 10, 0, 0, 0, 0, 0,
            0, 1, 0, 0, 0, 0, 0, 0, 0,
            100, 1, 0, 1, 0x00984a01, 0x009849ff, 5, 3, 0x28100000)
        parsed_draw_v10 = race_oracle.parse_native_flare_capture(
            query_draw_capture_v10)["draws"][0]
        self.assertEqual(parsed_draw_v10["active_query_pointer"],
                         "0x28100000")

        query_draw_capture_v11 = struct.pack(
            "<42I", race_oracle.FLARE_CAPTURE_MAGIC, 11, 0, 0, 0, 0, 0,
            0, 1, 0, 0, 0, 0, 0, 0, 0,
            100, 1, 0, 1, 0x00984d81, 0x00984a01, 5, 3, 0x28100000, 0,
            *range(16))
        parsed_draw_v11 = race_oracle.parse_native_flare_capture(
            query_draw_capture_v11)["draws"][0]
        self.assertEqual(parsed_draw_v11["world_transform_result"],
                         "0x00000000")
        self.assertEqual(parsed_draw_v11["world_transform_words"][-1],
                         "0x0000000f")

        race2_capture_v12 = struct.pack(
            "<19I", race_oracle.FLARE_CAPTURE_MAGIC, 12, 0, 0, 0, 0, 0,
            0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0) + struct.pack(
                "<Ifff9ffII", 80, 0.000034625, -5.00938416,
                25.0939293, *range(9), 0.125, 7, 9)
        race2_offset = race_oracle.parse_native_flare_capture(
            race2_capture_v12)["race2_offsets"][0]
        self.assertEqual(race2_offset["race_time_ms"], 80)
        self.assertAlmostEqual(race2_offset["offset"][0], 0.000034625)
        self.assertEqual(race2_offset["tracking"][2], [6.0, 7.0, 8.0])
        self.assertEqual(race2_offset["distance"], 0.125)
        self.assertEqual(race2_offset["frame_index"], 7)
        self.assertEqual(race2_offset["sequence"], 9)

        race2_capture_v13 = bytearray(race2_capture_v12)
        struct.pack_into("<I", race2_capture_v13, 4, 13)
        race2_capture_v13[-8:-8] = struct.pack("<fIf", 0.25, 1, 1.0)
        race2_offset_v13 = race_oracle.parse_native_flare_capture(
            bytes(race2_capture_v13))["race2_offsets"][0]
        self.assertEqual(race2_offset_v13["gas_value"], 0.25)
        self.assertEqual(race2_offset_v13["gas_direction"], 1)
        self.assertEqual(race2_offset_v13["distance_velocity"], 1.0)

        race2_capture_v14 = bytearray(race2_capture_v13)
        struct.pack_into("<I", race2_capture_v14, 4, 14)
        race2_capture_v14[-8:-8] = struct.pack("<2I", 80, 10)
        race2_offset_v14 = race_oracle.parse_native_flare_capture(
            bytes(race2_capture_v14))["race2_offsets"][0]
        self.assertEqual(race2_offset_v14["camera_time_ms"], 80)
        self.assertEqual(race2_offset_v14["gas_transition_start_ms"], 10)

        race2_capture_v15 = bytearray(race2_capture_v14)
        struct.pack_into("<I", race2_capture_v15, 4, 15)
        race2_capture_v15[-8:-8] = struct.pack(
            "<4I", 0x12345678, 4, 3, 1)
        race2_offset_v15 = race_oracle.parse_native_flare_capture(
            bytes(race2_capture_v15))["race2_offsets"][0]
        self.assertEqual(race2_offset_v15["controller_pointer"], "0x12345678")
        self.assertEqual(race2_offset_v15["target_id"], 4)
        self.assertEqual(race2_offset_v15["cached_target_id"], 3)
        self.assertEqual(race2_offset_v15["gas_transition_flag"], 1)

        race2_capture_v16 = bytearray(race2_capture_v15)
        struct.pack_into("<I", race2_capture_v16, 4, 16)
        race2_capture_v16[-8:-8] = struct.pack("<If3I", 1, 0.125, 70, 0, 0)
        race2_offset_v16 = race_oracle.parse_native_flare_capture(
            bytes(race2_capture_v16))["race2_offsets"][0]
        self.assertEqual(race2_offset_v16["gas_active"], 1)
        self.assertEqual(race2_offset_v16["gas_pre_value"], 0.125)
        self.assertEqual(race2_offset_v16["gas_pre_transition_start_ms"], 70)
        self.assertEqual(race2_offset_v16["gas_pre_direction"], 0)
        self.assertEqual(race2_offset_v16["gas_pre_transition_flag"], 0)

        race2_capture_v17 = bytearray(race2_capture_v16)
        struct.pack_into("<I", race2_capture_v17, 4, 17)
        race2_capture_v17[-8:-8] = struct.pack("<5I", 6, 5, 60, 1, 1)
        race2_offset_v17 = race_oracle.parse_native_flare_capture(
            bytes(race2_capture_v17))["race2_offsets"][0]
        self.assertEqual(race2_offset_v17["entry_target_id"], 6)
        self.assertEqual(race2_offset_v17["entry_cached_target_id"], 5)
        self.assertEqual(race2_offset_v17["entry_gas_transition_start_ms"], 60)
        self.assertEqual(race2_offset_v17["entry_gas_direction"], 1)
        self.assertEqual(race2_offset_v17["entry_gas_transition_flag"], 1)

        race2_capture_v18 = bytearray(race2_capture_v17)
        struct.pack_into("<I", race2_capture_v18, 4, 18)
        race2_capture_v18[-8:-8] = struct.pack(
            "<3I", 0x00401234, 0x00abc000, 0x00405678)
        race2_offset_v18 = race_oracle.parse_native_flare_capture(
            bytes(race2_capture_v18))["race2_offsets"][0]
        self.assertEqual(race2_offset_v18["entry_return_address"], "0x00401234")
        self.assertEqual(race2_offset_v18["controller_vtable"], "0x00abc000")
        self.assertEqual(race2_offset_v18["reset_method"], "0x00405678")

        race2_capture_v19 = bytearray(race2_capture_v18)
        struct.pack_into("<I", race2_capture_v19, 4, 19)
        race2_capture_v19[-8:-8] = struct.pack(
            "<3I", 90, 0x0040789a, 12)
        race2_offset_v19 = race_oracle.parse_native_flare_capture(
            bytes(race2_capture_v19))["race2_offsets"][0]
        self.assertEqual(race2_offset_v19["last_reset_race_time_ms"], 90)
        self.assertEqual(
            race2_offset_v19["last_reset_return_address"], "0x0040789a")
        self.assertEqual(race2_offset_v19["reset_count"], 12)

        race2_capture_v20 = bytearray(race2_capture_v19)
        struct.pack_into("<I", race2_capture_v20, 4, 20)
        race2_capture_v20[76:76] = struct.pack("<2I", 1, 0)
        struct.pack_into("<I", race2_capture_v20, 56, 1)
        race2_capture_v20[84:84] = struct.pack(
            "<11I", 0x28100000, 100, 2, 9, 0, 4, 0, 0,
            0x00932345, 7, 10)
        d3d_words = [0] * 16
        d3d_words[6] = 0x28200000
        dxvk_words = [0] * 40
        dxvk_words[30] = 8
        dxvk_words[31] = 2
        dxvk_words[32:34] = [0x28300000, 0x28300100]
        gpu_pointers = [0x28300000, 0x28300100] + [0] * 6
        gpu_words = [
            0x28400000, 0, 0x11112222, 0x33334444, 145, 2,
            0x28400000, 0, 0x55556666, 0x77778888, 201, 2,
        ] + [0] * 36
        race2_capture_v20.extend(struct.pack(
            "<121I", 0x28100000, 100, 7, 10, 0x28200000,
            0x1f, 8, 2, 3, *d3d_words, *dxvk_words,
            *gpu_pointers, *gpu_words))
        snapshot = race_oracle.parse_native_flare_capture(
            bytes(race2_capture_v20))["dxvk_query_snapshots"][0]
        self.assertEqual(snapshot["query_pointer"], "0x28100000")
        self.assertEqual(snapshot["dxvk_query_pointer"], "0x28200000")
        self.assertEqual(snapshot["vector_size"], 2)
        self.assertEqual(
            [allocation["query_pool"] for allocation in
             snapshot["allocations"]],
            ["0x3333444411112222", "0x7777888855556666"])
        self.assertEqual(
            [allocation["query_index"] for allocation in
             snapshot["allocations"]], [145, 201])
        race2_capture_v21 = bytearray(race2_capture_v20)
        struct.pack_into("<I", race2_capture_v21, 4, 21)
        snapshot_offset = 84 + 44 + 164
        race2_capture_v21[snapshot_offset + 9 * 4:
                          snapshot_offset + 9 * 4] = struct.pack("<I", 3)
        struct.pack_into(
            "<I", race2_capture_v21,
            snapshot_offset + (10 + 16 + 40 + 8 + 3) * 4,
            0xffffffff)
        race2_capture_v21.extend(struct.pack(
            "<40I",
            0xaaaabbbb, 0xccccdddd, 0x11112222, 0x33334444,
            0x28500000,
            0xeeeeffff, 0x12345678, 0x55556666, 0x77778888,
            0x28500100,
            *([0] * 30)))
        allocations_v21 = race_oracle.parse_native_flare_capture(
            bytes(race2_capture_v21))["dxvk_query_snapshots"][0][
                "allocations"]
        self.assertEqual(
            allocations_v21[0]["query_pool"],
            "0xffffffff11112222")
        self.assertEqual(
            allocations_v21[0]["renderdoc_wrapper"]["real_query_pool"],
            "0xccccddddaaaabbbb")
        self.assertEqual(
            allocations_v21[1]["renderdoc_wrapper"]["resource_id"],
            "0x7777888855556666")
        race2_capture_v22 = bytearray(race2_capture_v21)
        struct.pack_into("<I", race2_capture_v22, 4, 22)
        post_dxvk_words = list(dxvk_words)
        post_dxvk_words[31] = 0
        race2_capture_v22.extend(struct.pack(
            "<42I", *post_dxvk_words, 1, 0))
        snapshot_v22 = race_oracle.parse_native_flare_capture(
            bytes(race2_capture_v22))["dxvk_query_snapshots"][0]
        self.assertEqual(snapshot_v22["post_vector_size"], 0)
        self.assertEqual(snapshot_v22["accumulated_samples_before"], 0)
        self.assertEqual(snapshot_v22["accumulated_samples_after"], 0)
        self.assertEqual(snapshot_v22["consumed_samples"], 0)
        self.assertEqual(snapshot_v22["d3d_data_value"], 0)
        self.assertNotIn("single_allocation_result", snapshot_v22)
        single_allocation = bytearray(race2_capture_v22)
        struct.pack_into("<3I", single_allocation,
                         snapshot_offset + 7 * 4, 1, 1, 1)
        struct.pack_into(
            "<I", single_allocation,
            snapshot_offset + (10 + 16 + 31) * 4, 1)
        parsed_single = race_oracle.parse_native_flare_capture(
            bytes(single_allocation))["dxvk_query_snapshots"][0]
        self.assertEqual(parsed_single["single_allocation_result"], 0)
        incomplete_post = bytearray(race2_capture_v22)
        struct.pack_into(
            "<I", incomplete_post,
            len(incomplete_post) - 2 * 4, 0)
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "incomplete post-GetData"):
            race_oracle.parse_native_flare_capture(bytes(incomplete_post))
        incomplete_snapshot = bytearray(race2_capture_v20)
        struct.pack_into(
            "<I", incomplete_snapshot, 84 + 44 + 164 + 5 * 4, 0x0f)
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "incomplete status"):
            race_oracle.parse_native_flare_capture(bytes(incomplete_snapshot))

    def test_parses_native_wheel_physics_ticks(self):
        samples = race_oracle.parse_native_wheel_physics(
            "wheelphysics 2 9660 15 6 16 16 16 16 "
            "9670 15 7 16 16 16 16")
        self.assertEqual(
            [sample["race_time_ms"] for sample in samples], [9660, 9670])
        self.assertEqual(
            [sample["sliding_mask"] for sample in samples], [6, 7])
        self.assertEqual(samples[0]["contact_material_ids"], [16] * 4)
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "not 10 ms ticks"):
            race_oracle.parse_native_wheel_physics(
                "wheelphysics 2 9660 15 6 16 16 16 16 "
                "9680 15 7 16 16 16 16")
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "exceeds four wheels"):
            race_oracle.parse_native_wheel_physics(
                "wheelphysics 1 9660 16 6 16 16 16 16")

    def test_parses_renderdoc_query_probe(self):
        value = race_oracle.parse_renderdoc_query_probe(json.dumps({
            "schema_version": 2,
            "capture": "/tmp/native.rdc",
            "probes": [{
                "name": "record-25",
                "event": 2720,
                "pixel": [816, 248],
                "depth_resource": 220,
                "depth_format": "D24S8",
                "query_scope": {
                    "command_buffer": 859,
                    "query_pool": 264,
                    "query": 202,
                    "flags": "VK_QUERY_CONTROL_PRECISE_BIT",
                    "begin_chunk": 189237,
                    "draw_chunk": 189239,
                    "end_chunk": 189240,
                },
                "modifications": [{
                    "event": 2720,
                    "passed": True,
                    "pre": {"depth": 0.9, "stencil": 0},
                    "shader": {"depth": 0.8, "stencil": 0},
                    "post": {"depth": 0.8, "stencil": 0},
                }],
            }],
        }))
        self.assertTrue(value["probes"][0]["modifications"][0]["passed"])
        self.assertEqual(value["probes"][0]["query_scope"]["query"], 202)

        value["probes"][0]["modifications"] = []
        with self.assertRaises(race_oracle.ManifestError):
            race_oracle.parse_renderdoc_query_probe(json.dumps(value))

    def test_parses_native_vulkan_query_trace_batch(self):
        events = []
        pool = 0x1234
        command_buffer = 0x5678

        def event(kind, query, *, value=0, count=1, flags=0,
                  result=0, data_size=0, stride=0, command=0):
            events.append(race_oracle.VULKAN_QUERY_TRACE_EVENT.pack(
                len(events) + 1, pool, command, value, kind, query, count,
                flags, result, data_size, stride))

        unsubmitted_command_buffer = 0x9abc
        event(8, 0, command=unsubmitted_command_buffer)
        event(4, 999, flags=1, command=unsubmitted_command_buffer)
        event(5, 999, count=1, flags=1, data_size=1,
              command=unsubmitted_command_buffer)
        event(6, 999, command=unsubmitted_command_buffer)
        event(8, 0, command=command_buffer)
        for query in range(race_oracle.NATIVE_FLARE_POINT_QUERY_COUNT):
            event(3, query)
            event(4, query, flags=1, command=command_buffer)
            event(5, query, count=1, flags=1, data_size=1,
                  command=command_buffer)
            event(6, query, command=command_buffer)
            event(7, query, value=query % 2, flags=1, data_size=88, stride=88)
        event(9, 0, count=1, data_size=1, command=command_buffer)
        capacity = len(events)
        data = (race_oracle.VULKAN_QUERY_TRACE_HEADER.pack(
            race_oracle.VULKAN_QUERY_TRACE_MAGIC,
            race_oracle.VULKAN_QUERY_TRACE_VERSION,
            capacity, capacity, 0, 0, 0, 0) + b"".join(events))
        value = race_oracle.parse_native_vulkan_query_trace(data)
        self.assertEqual(value["event_count"], 536)
        self.assertEqual(
            value["point_query_scope_count"],
            race_oracle.NATIVE_FLARE_POINT_QUERY_COUNT + 1)
        self.assertEqual(value["successful_result_value_counts"], {
            "zero": 53, "one": 53, "other": 0})
        self.assertEqual(value["maximum_successful_result"], 1)
        self.assertTrue(value["submission_tracking"])
        self.assertEqual(
            value["submitted_point_query_scope_count"],
            race_oracle.NATIVE_FLARE_POINT_QUERY_COUNT)
        self.assertEqual(value["unsubmitted_point_query_scope_count"], 1)
        self.assertEqual(len(value["point_query_batches"]), 1)
        self.assertEqual(
            value["point_query_batches"][0]["queries"],
            list(range(race_oracle.NATIVE_FLARE_POINT_QUERY_COUNT)))

        malformed = bytearray(data)
        struct.pack_into("<I", malformed, 16, 1)
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "overflowed or is malformed"):
            race_oracle.parse_native_vulkan_query_trace(malformed)

    def test_parses_native_dyna_history(self):
        samples = race_oracle.parse_native_dyna_history(
            "dynahistory 2 "
            "80 171.242767334 90.117121887 688.000061035 "
            "1 0 0 0 1 0 0 0 1 "
            "90 171.255386353 90.096946716 687.999572754 "
            "0 -1 0 1 0 0 0 0 1")
        self.assertEqual([sample["race_time_ms"] for sample in samples],
                         [80, 90])
        self.assertEqual(samples[0]["position"],
                         [171.242767334, 90.117121887, 688.000061035])
        self.assertEqual(samples[1]["rotation"],
                         [[0.0, -1.0, 0.0],
                          [1.0, 0.0, 0.0],
                          [0.0, 0.0, 1.0]])
        with self.assertRaisesRegex(race_oracle.ManifestError, "not 10 ms"):
            race_oracle.parse_native_dyna_history(
                "dynahistory 2 "
                "80 1 2 3 1 0 0 0 1 0 0 0 1 "
                "100 4 5 6 1 0 0 0 1 0 0 0 1")

    def test_parses_native_camera_history(self):
        samples = race_oracle.parse_native_camera_history(
            "camerahistory 2 "
            "90 166.2 93.5 688 1 0 0 0 1 0 0 0 1 "
            "90 166.24 93.42 688 0 -1 0 1 0 0 0 0 1")
        self.assertEqual([sample["race_time_ms"] for sample in samples],
                         [90, 90])
        self.assertEqual(samples[1]["position"],
                         [166.24, 93.42, 688.0])
        with self.assertRaisesRegex(race_oracle.ManifestError,
                                    "moved backwards"):
            race_oracle.parse_native_camera_history(
                "camerahistory 2 "
                "100 1 2 3 1 0 0 0 1 0 0 0 1 "
                "90 4 5 6 1 0 0 0 1 0 0 0 1")

    def test_rejects_divergent_expected_native_state(self):
        frame = {
            "name": "slide",
            "expected_native_state": {
                "position": [1.0, 2.0, 3.0],
                "linear_speed": [4.0, 5.0, 6.0],
                "input": {"gas": 0, "steer": 0, "up": True},
                "input_event_count": 94,
            },
        }
        telemetry = {
            "target": {
                "position": [1.0, 2.0, 3.0],
                "linear_speed": [4.0, 5.0, 6.0],
                "input": {"gas": 0, "steer": 0, "up": True},
            },
            "target_input_event_count": 94,
        }
        race_oracle.verify_expected_native_state(frame, telemetry)
        telemetry["target"]["input"]["up"] = False
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "native state diverged at slide"):
            race_oracle.verify_expected_native_state(frame, telemetry)

    def test_rejects_divergent_start_input_event_count(self):
        frame = {
            "name": "start-00250",
            "expected_native_state": {
                "position": [171.632202148, 90.008102417, 687.994445801],
                "linear_speed": [3.768392801, -0.119142532, -0.069581687],
                "input": {"gas": 0, "steer": -9830, "up": True},
                "input_event_count": 13,
            },
        }
        telemetry = {
            "target": {
                "position": [171.632202148, 90.008102417, 687.994445801],
                "linear_speed": [3.768392801, -0.119142532, -0.069581687],
                "input": {"gas": 0, "steer": -9830, "up": True},
            },
            "target_input_event_count": 14,
        }
        with self.assertRaisesRegex(
                race_oracle.ManifestError,
                "native state diverged at start-00250"):
            race_oracle.verify_expected_native_state(frame, telemetry)

    def test_parses_native_input_history_ticks(self):
        samples = race_oracle.parse_native_input_history(
            "inputhistory 2 9660 0 0 1 94 9670 0 0 0 95")
        self.assertEqual(
            [sample["race_time_ms"] for sample in samples], [9660, 9670])
        self.assertEqual([sample["up"] for sample in samples], [True, False])
        self.assertEqual(
            [sample["input_event_count"] for sample in samples], [94, 95])
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "not 10 ms ticks"):
            race_oracle.parse_native_input_history(
                "inputhistory 2 9660 0 0 1 94 9680 0 0 0 95")

    def test_selects_exactly_one_new_renderdoc_capture(self):
        old = pathlib.Path("old.rdc")
        new = pathlib.Path("new.rdc")
        self.assertEqual(
            race_oracle.select_new_renderdoc_capture({old, new}, {old}), new)
        with self.assertRaisesRegex(race_oracle.ManifestError, "multiple captures"):
            race_oracle.select_new_renderdoc_capture(
                {old, pathlib.Path("a.rdc"), pathlib.Path("b.rdc")}, {old})

    def test_renderdoc_capture_selects_one_named_sequence_frame(self):
        frames = [{"name": "prime"}, {"name": "target"}]
        self.assertEqual(
            race_oracle.renderdoc_capture_frame_index(
                {"capture_frame": "target"}, frames),
            1)
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "requires renderdoc.capture_frame"):
            race_oracle.renderdoc_capture_frame_index({}, frames)
        with self.assertRaisesRegex(
                race_oracle.ManifestError, "matches 0 timeline frames"):
            race_oracle.renderdoc_capture_frame_index(
                {"capture_frame": "missing"}, frames)
        self.assertEqual(
            race_oracle.renderdoc_capture_frame_index({}, [{"name": "only"}]),
            0)

    def test_particle_trace_keeps_post_renderdoc_boundary(self):
        self.assertEqual(race_oracle.particle_trace_boundary_count(2, True), 3)
        self.assertEqual(race_oracle.particle_trace_boundary_count(2, False), 2)

    def test_binds_exact_particle_vertices_to_renderdoc_draw(self):
        vertices = bytes(range(96))
        with tempfile.TemporaryDirectory() as directory:
            vertex_path = pathlib.Path(directory) / "vertices.bin"
            vertex_path.write_bytes(b"x" * 48 + vertices + b"y" * 48)
            metadata = {"passes": [{
                "name": "Render pass 12",
                "pipeline_groups": [{
                    "pipeline": "[VS_c3a0b14] [FF FS]",
                    "draws": [{
                        "event": 2359,
                        "input_buffers": {"vertex_buffers": [{
                            "binding": 0,
                            "byte_offset": 2000,
                            "byte_stride": 24,
                            "first_vertex": 80,
                            "output": str(vertex_path),
                        }]},
                    }],
                }],
            }]}
            expansions = [{
                "index": 12,
                "sprite_submission_index": 9,
                "completed_birth_index": 4,
                "particle_slot_pointer": "0x29000000",
                "particle_slot_sha256": "03" * 32,
                "vertices": {
                    "count": 4, "stride": 24, "size": 96,
                    "hex": vertices.hex(),
                },
            }]
            bindings = race_oracle.bind_particle_expansions_to_renderdoc(
                expansions, metadata)
        self.assertEqual(len(bindings), 1)
        self.assertEqual(bindings[0]["particle_expansion_index"], 12)
        self.assertEqual(bindings[0]["completed_birth_index"], 4)
        self.assertEqual(bindings[0]["particle_slot_pointer"], "0x29000000")
        self.assertEqual(bindings[0]["particle_slot_sha256"], "03" * 32)
        self.assertEqual(bindings[0]["draw_event"], 2359)
        self.assertEqual(bindings[0]["extracted_byte_offset"], 48)
        self.assertEqual(bindings[0]["source_byte_offset"], 2048)
        self.assertEqual(bindings[0]["first_vertex"], 82)

    def test_finalizes_renderdoc_pass_hashes_and_event_bounds(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            image = root / "pass.png"
            image.write_bytes(b"exact pass")
            index_input = root / "index.bin"
            index_input.write_bytes(b"\x00\x00\x01\x00")
            vertex_input = root / "vertex.bin"
            vertex_input.write_bytes(b"exact vertex input")
            texture_input = root / "texture-mip-0.bin"
            texture_input.write_bytes(b"exact BC3 blocks")
            metadata_path = root / "passes.json"
            metadata_path.write_text(json.dumps({
                "schema_version": 1,
                "passes": [{
                    "name": "Render pass 11", "begin_event": 638,
                    "end_event": 1499, "resource_id": 206,
                    "width": 1280, "height": 960, "format": "B8G8R8A8_UNORM",
                    "samples": 1, "mips": 1, "array_size": 1,
                    "output": str(image),
                    "pipeline_groups": [{
                        "pipeline": "[VS_c3a0b14] [FF FS]",
                        "state_event": 2344, "first_draw_event": 2348,
                        "last_draw_event": 2348,
                        "draws": [{
                            "event": 2348, "name": "vkCmdDrawIndexed()",
                            "count": 12, "instances": 1, "base_vertex": 0,
                            "index_offset": 0, "vertex_offset": 0,
                            "instance_offset": 0, "indexed": True,
                            "input_buffers": {
                                "index_buffer": {
                                    "resource_id": 247, "byte_offset": 851968,
                                    "byte_stride": 2, "byte_size": 4,
                                    "indices": [0, 1], "output": str(index_input),
                                },
                                "vertex_buffers": [{
                                    "binding": 0, "resource_id": 240,
                                    "byte_offset": 1769472, "byte_stride": 24,
                                    "byte_size": len(vertex_input.read_bytes()),
                                    "first_vertex": 0, "vertex_count": 1,
                                    "output": str(vertex_input),
                                }],
                            },
                            "descriptors": [{
                                "stage": 4, "type": 4, "descriptor_store": 203,
                                "byte_offset": 558720, "byte_size": 4,
                                "index": 0, "array_element": 0,
                                "descriptor": {
                                    "type": 4, "resource_id": 12991,
                                },
                                "texture": {
                                    "resource_id": 12991, "width": 4,
                                    "height": 4, "depth": 1, "array_size": 1,
                                    "samples": 1, "mips": 1,
                                    "format": "BC3_UNORM",
                                    "subresources": [{
                                        "mip": 0,
                                        "byte_size": len(texture_input.read_bytes()),
                                        "output": str(texture_input),
                                    }],
                                },
                            }],
                        }],
                        "pipeline_state": {
                            "input_assembly": {}, "rasterizer": {},
                            "depth_stencil": {}, "blends": [],
                        },
                        "output": str(image),
                    }],
                }],
            }), encoding="utf-8")
            value = race_oracle.finalize_renderdoc_passes(metadata_path)
            self.assertEqual(
                value["passes"][0]["output_sha256"],
                hashlib.sha256(b"exact pass").hexdigest())
            self.assertEqual(
                value["passes"][0]["pipeline_groups"][0]["output_sha256"],
                hashlib.sha256(b"exact pass").hexdigest())
            buffers = value["passes"][0]["pipeline_groups"][0]["draws"][0][
                "input_buffers"]
            self.assertEqual(
                buffers["index_buffer"]["output_sha256"],
                hashlib.sha256(index_input.read_bytes()).hexdigest())
            self.assertEqual(
                buffers["vertex_buffers"][0]["output_sha256"],
                hashlib.sha256(vertex_input.read_bytes()).hexdigest())
            subresource = value["passes"][0]["pipeline_groups"][0]["draws"][0][
                "descriptors"][0]["texture"]["subresources"][0]
            self.assertEqual(
                subresource["output_sha256"],
                hashlib.sha256(texture_input.read_bytes()).hexdigest())

            draw = value["passes"][0]["pipeline_groups"][0]["draws"][0]
            draw["input_buffers"]["index_buffer"] = None
            metadata_path.write_text(json.dumps(value), encoding="utf-8")
            with self.assertRaisesRegex(
                    race_oracle.ManifestError, "index_buffer must be dict"):
                race_oracle.finalize_renderdoc_passes(metadata_path)

            draw["indexed"] = False
            draw["name"] = "vkCmdDraw()"
            metadata_path.write_text(json.dumps(value), encoding="utf-8")
            value = race_oracle.finalize_renderdoc_passes(metadata_path)
            self.assertIsNone(value["passes"][0]["pipeline_groups"][0][
                "draws"][0]["input_buffers"]["index_buffer"])

            value["passes"][0]["end_event"] = 637
            metadata_path.write_text(json.dumps(value), encoding="utf-8")
            with self.assertRaisesRegex(race_oracle.ManifestError, "reversed"):
                race_oracle.finalize_renderdoc_passes(metadata_path)

    def test_rejects_missing_display_setting(self):
        value = manifest(pathlib.Path("unused"), "0" * 64)
        del value["display"]["settings"]["particle"]
        with self.assertRaisesRegex(race_oracle.ManifestError, "particle"):
            race_oracle.validate_schema(value)

    def test_rejects_nonincreasing_native_frame_times(self):
        value = manifest(pathlib.Path("unused"), "0" * 64)
        value["timeline"]["frames"].append({
            "name": "duplicate", "simulation_tick": 0,
            "presentation_time_ms": 0, "output_frame": 1,
        })
        with self.assertRaisesRegex(race_oracle.ManifestError, "strictly increasing"):
            race_oracle.validate_schema(value)

    def test_rejects_asset_hash_mismatch(self):
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "asset"
            path.write_bytes(b"changed")
            value = manifest(path, "0" * 64)
            race_oracle.validate_schema(value)
            with self.assertRaisesRegex(race_oracle.ManifestError, "hash mismatch"):
                race_oracle.verify_assets(value, {})

    def test_converts_native_bgra_frame_without_channel_or_row_changes(self):
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "frame.ppm"
            race_oracle.write_bgra_ppm(
                path, 2, 1,
                bytes([3, 2, 1, 255, 30, 20, 10, 128]),
            )
            self.assertEqual(path.read_bytes(), b"P6\n2 1\n255\n\x01\x02\x03\x0a\x14\x1e")

    def test_pair_record_binds_both_run_records_and_frame_hashes(self):
        with tempfile.TemporaryDirectory() as directory:
            output = pathlib.Path(directory)
            manifest_path = output / "manifest.json"
            manifest_path.write_text(json.dumps({
                "schema_version": 1,
                "timeline": {"frames": [{"name": "zero"}, {"name": "one"}]},
            }), encoding="ascii")
            (output / "native-run.json").write_text("native\n", encoding="ascii")
            (output / "viewer-run.json").write_text("viewer\n", encoding="ascii")
            for name, color in (("native-0.ppm", 1), ("native-1.ppm", 3),
                                ("viewer-0.ppm", 2), ("viewer-1.ppm", 4)):
                (output / name).write_bytes(
                    b"P6\n1 1\n255\n" + bytes([color, color, color]))
            native = {"capture_target": "final", "outputs": [
                {"path": str(output / "native-0.ppm"), "sha256": "1" * 64},
                {"path": str(output / "native-1.ppm"), "sha256": "3" * 64},
            ]}
            viewer = {"outputs": [
                {"path": str(output / "viewer-0.ppm"), "sha256": "2" * 64},
                {"path": str(output / "viewer-1.ppm"), "sha256": "4" * 64},
            ]}

            record = race_oracle.write_pair_record(
                manifest_path, output, native, viewer)

            self.assertEqual(record["pairs"][0]["frame"], "zero")
            self.assertEqual(record["pairs"][0]["comparison_status"], "compared")
            self.assertEqual(record["pairs"][0]["native"], native["outputs"][0])
            self.assertEqual(record["pairs"][0]["viewer"], viewer["outputs"][0])
            self.assertEqual(record["pairs"][0]["comparison"]["different_pixel_count"], 1)
            self.assertEqual(
                record["native_run_sha256"],
                hashlib.sha256(b"native\n").hexdigest())
            self.assertEqual(record["capture_target"], "final")
            self.assertTrue((output / "paired-run.json").is_file())

    def test_pair_record_retains_nondeterministic_prime_without_comparing_it(self):
        with tempfile.TemporaryDirectory() as directory:
            output = pathlib.Path(directory)
            manifest_path = output / "manifest.json"
            manifest_path.write_text(json.dumps({
                "schema_version": 1,
                "timeline": {"frames": [{"name": "prime", "compare": False}]},
            }), encoding="ascii")
            (output / "native-run.json").write_text("native\n", encoding="ascii")
            (output / "viewer-run.json").write_text("viewer\n", encoding="ascii")
            native = {"capture_target": "final", "outputs": [{
                "path": "intentionally-absent-native.ppm", "sha256": "1" * 64,
            }]}
            viewer = {"outputs": [{
                "path": "intentionally-absent-viewer.ppm", "sha256": "2" * 64,
            }]}

            record = race_oracle.write_pair_record(
                manifest_path, output, native, viewer)

            self.assertEqual(record["pairs"][0]["comparison_status"], "prime_only")
            self.assertIsNone(record["pairs"][0]["comparison"])

    def test_pair_comparison_applies_exact_native_draw_spans(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            native = root / "native.ppm"
            viewer = root / "viewer.ppm"
            native.write_bytes(b"P6\n3 1\n255\n" + bytes(range(9)))
            viewer.write_bytes(b"P6\n3 1\n255\n" + b"\xff\xff\xff" + bytes(range(3, 9)))
            comparison = race_oracle.compare_ppm(native, viewer, [{
                "resolution": [3, 1], "spans": [[0, 0, 1]],
                "rectangles": [[1, 0, 2, 1]],
            }])
            self.assertEqual(comparison["masked_pixel_count"], 2)
            self.assertEqual(comparison["compared_pixel_count"], 1)
            self.assertEqual(comparison["different_pixel_count"], 0)
            self.assertEqual(comparison["maximum_channel_delta"], 0)
            self.assertEqual(
                comparison["native_unmasked_sha256"],
                hashlib.sha256(bytes(range(6, 9))).hexdigest())

    def test_rejects_overlapping_comparison_mask_spans(self):
        value = manifest(pathlib.Path("unused"), "0" * 64)
        value["comparison_masks"] = [{
            "name": "card", "frame": "start",
            "kind": "native_renderdoc_draw_delta", "resolution": [1280, 960],
            "spans": [[3, 0, 10], [3, 9, 12]],
            "native_evidence": {
                "capture_sha256": "0" * 64,
                "before_output_sha256": "1" * 64,
                "after_output_sha256": "2" * 64,
                "pass_index": 1, "before_pipeline_group": 42,
                "after_pipeline_group": 46,
                "state_events": [3686], "draw_events": [3690],
            },
        }]
        with self.assertRaisesRegex(race_oracle.ManifestError, "disjoint"):
            race_oracle.validate_schema(value)

    def test_parses_native_start_and_target_telemetry(self):
        value = race_oracle.parse_native_telemetry(
            "telemetry 1 2 3 4 5 6 65536 -1005 1 "
            "7 8 9 10 11 12 65536 -65536 1 109")
        self.assertEqual(value["start"]["position"], [1.0, 2.0, 3.0])
        self.assertEqual(value["start"]["input"]["steer"], -1005)
        self.assertEqual(value["target"]["linear_speed"], [10.0, 11.0, 12.0])
        self.assertEqual(value["target_input_event_count"], 109)

    def test_particle_hook_receipt_owns_the_compiled_source_snapshot(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = pathlib.Path(temporary)
            repo, output = root / "repo", root / "capture"
            (repo / "tools").mkdir(parents=True)
            output.mkdir()
            for name in ("native_particle_gate_hook.c", "native_dll_injector.c"):
                (repo / "tools" / name).write_text("int original;\n")

            def compile_stub(command, **kwargs):
                pathlib.Path(command[command.index("-o") + 1]).write_bytes(b"binary")

            with mock.patch.object(race_oracle, "verify_particle_gate_hook_compiler",
                                   return_value=(pathlib.Path("/compiler"), "compiler-hash")), \
                 mock.patch.object(race_oracle.subprocess, "run", side_effect=compile_stub):
                result = race_oracle.build_particle_gate_hook(
                        repo, output, [{"role": "wine_binary", "path": "/wine"}], {}, {})
            (repo / "tools/native_particle_gate_hook.c").write_text("int changed;\n")
            for record in result["source_records"]:
                path = pathlib.Path(record["path"])
                self.assertEqual(path.parent, output)
                self.assertEqual(path.read_text(), "int original;\n")
                self.assertEqual(record["sha256"], race_oracle.sha256(path))

    def test_parses_native_input_store_without_changing_legacy_telemetry(self):
        base = "telemetry 1 2 3 4 5 6 65536 -1005 1 7 8 9 10 11 12 65536 -65536 1 2"
        value = race_oracle.parse_native_telemetry(base + " 100000 0 1 104750 1 0")
        self.assertEqual(value["target_input_store"], [
            {"time_ms": 100000, "event_index": 0, "value": 1},
            {"time_ms": 104750, "event_index": 1, "value": 0}])
        with self.assertRaises(race_oracle.ManifestError):
            race_oracle.parse_native_telemetry(base + " 100000 0 1")

    def test_parses_native_presentation_history(self):
        value = race_oracle.parse_native_presentation(
            "presentation 288 9720 9730 123456 5 "
            "9690 40000 9710 40016 9720 40032 9730 40048 9730 40064")
        self.assertEqual(value["display_speed"], 288)
        self.assertEqual(value["previous_race_time_ms"], 9720)
        self.assertEqual(
            value["render_race_times_ms"], [9690, 9710, 9720, 9730, 9730])
        self.assertEqual(
            value["render_plugin_times_ms"],
            [40000, 40016, 40032, 40048, 40064])

    def test_excludes_capture_callback_from_particle_presentations(self):
        native_frame = {"presentation_telemetry": {
            "render_race_times_ms": [-1, 9690, 9730, 9730],
        }}
        self.assertEqual(
            race_oracle.captured_particle_presentation_times(
                native_frame, 9730),
            [9690, 9730])

    def test_rejects_truncated_native_presentation_history(self):
        with self.assertRaisesRegex(race_oracle.ManifestError, "declares 3 renders"):
            race_oracle.parse_native_presentation(
                "presentation 288 9720 9730 123456 3 9720 40000 9730 40016")

    def test_parses_native_camera_transform(self):
        value = race_oracle.parse_native_camera(
            "camera Race 1.04719758 1 2 3 1 0 0 0 1 0 0 0 1")
        self.assertEqual(value, {
            "name": "Race", "fov": 1.04719758, "position": [1.0, 2.0, 3.0],
            "rotation_rows": [[1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0]],
        })

    def test_parses_missing_native_camera(self):
        self.assertIsNone(race_oracle.parse_native_camera("camera null"))


if __name__ == "__main__":
    unittest.main()
