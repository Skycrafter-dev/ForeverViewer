import hashlib
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(TOOLS))
spec = importlib.util.spec_from_file_location("world_cold_bake", TOOLS / "world_pc3_cold_bake.py")
cold = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cold)


class CacheRestorationTests(unittest.TestCase):
    def test_each_staging_boundary_recovers(self):
        for state in ("prepared", "hidden", "produced", "restored"):
            with self.subTest(state=state), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                original, backup, journal = root / "cache.zip", root / "cache.backup", root / "journal.json"
                content = b"original cached light map"
                (backup if state in ("hidden", "produced") else original).write_bytes(content)
                if state == "produced":
                    original.write_bytes(b"fresh native bake")
                journal.write_text(json.dumps({"state": state, "original": str(original),
                    "backup": str(backup), "sha256": hashlib.sha256(content).hexdigest()}))
                cold.restore(journal)
                self.assertEqual(original.read_bytes(), content)
                self.assertFalse(backup.exists())
                self.assertEqual(json.loads(journal.read_text())["state"], "restored")
                if state == "produced":
                    self.assertEqual((root / "native-cold-produced.zip").read_bytes(), b"fresh native bake")
                cold.restore(journal)

    def test_changed_backup_is_not_restored(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            original, backup, journal = root / "cache.zip", root / "cache.backup", root / "journal.json"
            original.write_bytes(b"do not overwrite")
            backup.write_bytes(b"changed")
            journal.write_text(json.dumps({"original": str(original), "backup": str(backup),
                                          "sha256": hashlib.sha256(b"original").hexdigest()}))
            with self.assertRaises(RuntimeError):
                cold.restore(journal)
            self.assertEqual(original.read_bytes(), b"do not overwrite")


if __name__ == "__main__":
    unittest.main()
