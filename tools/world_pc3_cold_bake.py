#!/usr/bin/env python3
"""Stage one native cache aside, capture a cold bake, and durably restore it.

Run under heavy.lock. A journal and same-directory backup permit recovery
after a host interruption; --restore only performs that recovery. The native
oracle is never terminated by this wrapper once it has started.
"""

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import race_oracle as oracle


def sync_directory(path):
    descriptor = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(descriptor)
    finally:
        os.close(descriptor)


def restore(journal):
    receipt = json.loads(journal.read_text())
    original, backup = Path(receipt["original"]), Path(receipt["backup"])
    if backup.exists():
        if oracle.sha256(backup) != receipt["sha256"]:
            raise RuntimeError("staged native cache backup changed")
        if original.exists():
            shutil.copy2(original, journal.parent / "native-cold-produced.zip")
        os.replace(backup, original)
        sync_directory(original.parent)
    if not original.exists() or oracle.sha256(original) != receipt["sha256"]:
        raise RuntimeError("original native cache was not restored")
    receipt["state"] = "restored"
    oracle.durable_write(journal, (json.dumps(receipt, indent=2) + "\n").encode())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--journal", type=Path, required=True)
    parser.add_argument("--restore", action="store_true")
    parser.add_argument("--cache", type=Path)
    parser.add_argument("--manifest", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    journal = args.journal.resolve()
    if args.restore:
        restore(journal)
        return
    if not all((args.cache, args.manifest, args.output)):
        parser.error("--cache, --manifest and --output required for capture")
    original = args.cache.resolve()
    backup = original.with_name(original.name + ".world-round4-staged")
    if journal.exists() or backup.exists() or not original.is_file():
        raise RuntimeError("cache staging paths are not fresh; recover the old journal first")
    journal.parent.mkdir(parents=True, exist_ok=True)
    receipt = {"schema_version": 1, "state": "prepared", "original": str(original),
               "backup": str(backup), "sha256": oracle.sha256(original)}
    oracle.durable_write(journal, (json.dumps(receipt, indent=2) + "\n").encode())
    try:
        os.replace(original, backup)
        sync_directory(original.parent)
        receipt["state"] = "hidden"
        oracle.durable_write(journal, (json.dumps(receipt, indent=2) + "\n").encode())
        subprocess.run([sys.executable, str(Path(__file__).with_name("race_oracle.py")),
                        str(args.manifest.resolve()), "capture-renderdoc", "--output-dir",
                        str(args.output.resolve())], check=True)
    finally:
        restore(journal)


if __name__ == "__main__":
    main()
