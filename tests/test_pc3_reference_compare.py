from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import pc3_reference_compare as compare


class CaseSelectionTests(unittest.TestCase):
    def test_random_input_provenance_does_not_mislabel_pinned_runs(self):
        self.assertTrue(compare.particle_random_provenance({}, []).startswith("not pinned:"))
        for environment, command in (
                ({"FOREVERVIEWER_PARTICLE_RANDOM_STATES_BEFORE_BIRTH": "6/18:0x1"}, []),
                ({}, ["--particle-random-state-before-first-birth", "1"])):
            result = compare.particle_random_provenance(environment, command)
            self.assertTrue(result.startswith("captured/overridden RNG inputs:"))
            self.assertIn("not by itself particle identity certification", result)

    def test_frame_label_is_not_silently_treated_as_case(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "particles-water").mkdir()
            (root / "particles-water/manifest.json").write_text("{}")
            with patch.object(sys, "argv", ["compare", "--references", directory,
                                            "--cases", "particles-water-water-6480"]):
                with self.assertRaisesRegex(ValueError, "unknown reference cases"):
                    compare.main()

    def test_empty_corpus_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            with patch.object(sys, "argv", ["compare", "--references", directory]):
                with self.assertRaisesRegex(ValueError, "no manifests"):
                    compare.main()


if __name__ == "__main__":
    unittest.main()
