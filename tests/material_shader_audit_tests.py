#!/usr/bin/env python3
"""Offline coverage checks for the material audit index, not a shader oracle."""

import importlib.util
import json
from pathlib import Path
import re
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("audit", ROOT / "tools/material_shader_audit.py")
AUDIT = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(AUDIT)


class MaterialShaderInventoryTests(unittest.TestCase):
    def test_every_mode_has_one_entry(self):
        families = json.loads((ROOT / "tests/fixtures/material_shader_families.json").read_text())
        self.assertEqual([entry[0] for entry in families], list(range(65)))
        self.assertTrue(all(kind in {"fallback", "pixel", "shader"}
                            for _, _, kind, _ in families))

    def test_no_renderer_assignment_outside_inventory(self):
        source = (ROOT / "src/app/viewer/gl_renderer.cpp").read_text()
        modes = {int(value) for value in re.findall(
            r"(?:materialModes_\[[^\n]+?\]|materialMode)\s*=\s*(\d+)\s*;", source)}
        self.assertTrue(modes)
        self.assertTrue(modes <= set(range(65)))
        self.assertIn(64, modes)

    def test_adjacent_cpp_native_paths(self):
        paths = AUDIT.viewer_shader_paths(ROOT)
        self.assertIn("Techno2\\Media\\Shader\\SoilFixToGen21 PC3.Shader.Gbx", paths)
        self.assertIn("Techno2\\Media\\Shader\\TDiff_Occ TSpec_Nrm CSpecSoft PC3.Shader.Gbx", paths)
        self.assertEqual(len(paths), len(set(paths)))

    def test_same_pixel_does_not_alias_projected_vertex_contract(self):
        def shader(vertex):
            return {"pack": "Stadium", "shader": vertex,
                    "programs": [{"stage": "vertex", "path": vertex},
                                 {"stage": "pixel", "path": "TDiff_Spec_Nrm TOcc CSpecSoft PC3.PHlsl.Txt"}]}
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory)
            AUDIT.inventory(ROOT, output, [
                shader("T2 Diff Spec Nrm Occ CSpecSoft PC3.VHlsl.Txt"),
                shader("PT Diff Spec Nrm Occ CSpecSoft PC3.VHlsl.Txt")])
            records = json.loads((output / "inventory.json").read_text())
            self.assertEqual(len(records[5]["matches"]), 1)
            self.assertEqual(len(records[53]["matches"]), 1)
            self.assertNotEqual(records[5]["matches"], records[53]["matches"])


if __name__ == "__main__":
    unittest.main()
