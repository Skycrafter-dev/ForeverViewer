#!/usr/bin/env python3
"""Offline checks for the material reference's identity and raw camera join."""

import copy
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import material_reference_compare as compare


class MaterialReferences(unittest.TestCase):
    def setUp(self):
        self.frame = {"race_time_ms": 8000, "camera_telemetry": {
            "fov": 75.0, "position": [281.342529297, 10.780360222, 518.938842773],
            "rotation_rows": [[0.17073147, 0.19137755, 0.96655333],
                              [0.0, 0.980956137, -0.194229305],
                              [-0.985317588, 0.033161055, 0.167480081]]}}

    def test_camera_preserves_float_words(self):
        camera = self.frame["camera_telemetry"]
        expected = [camera["fov"], *camera["position"], *sum(camera["rotation_rows"], [])]
        actual = [float(value) for value in compare.camera_argument(self.frame).split()]
        self.assertEqual(struct.pack("<13f", *expected), struct.pack("<13f", *actual))

    def test_camera_rejects_wrong_time(self):
        self.frame["race_time_ms"] = 7990
        with self.assertRaises(ValueError):
            compare.camera_argument(self.frame)

    def test_camera_rejects_missing_and_nonfinite_words(self):
        for value in ([], [float("nan"), 1.0, 2.0]):
            self.frame["camera_telemetry"]["position"] = value
            with self.assertRaises(ValueError):
                compare.camera_argument(self.frame)

    def test_config_path_expands_manifest_roots(self):
        manifest = {"assets": [{"role": "system_config", "path": "{tmuf_prefix}/Config.Gbx"}]}
        with patch.object(compare.oracle, "roots", return_value={"tmuf_prefix": "/isolated prefix"}):
            environment = compare.viewer_environment(manifest, Path("/repo"))
        self.assertEqual(environment["FOREVERVIEWER_SYSTEM_CONFIG"], "/isolated prefix/Config.Gbx")

    def test_receipt_rejects_replaced_manifest_image_and_hud(self):
        with tempfile.TemporaryDirectory() as directory:
            manifest, image = [Path(directory) / name for name in ("manifest.json", "image.ppm")]
            manifest.write_text("{}\n")
            image.write_bytes(b"pinned image")
            self.frame["output"] = {"path": str(image), "sha256": compare.oracle.sha256(image)}
            native = {"manifest_sha256": compare.oracle.sha256(manifest),
                      "capture_target": "scene_before_hud", "frames": [self.frame]}
            self.assertIs(compare.verify_reference(manifest, native), self.frame)
            for key, value in (("manifest_sha256", "0" * 64), ("capture_target", "final")):
                changed = copy.deepcopy(native)
                changed[key] = value
                with self.assertRaises(ValueError):
                    compare.verify_reference(manifest, changed)
            image.write_bytes(b"replaced image")
            with self.assertRaises(ValueError):
                compare.verify_reference(manifest, native)


if __name__ == "__main__":
    unittest.main()
