import json
import os
import pathlib
import sys

import renderdoc as rd


def main() -> int:
    expected_pid = int(os.environ["FOREVERVIEWER_RENDERDOC_TARGET_PID"])
    output = pathlib.Path(os.environ["FOREVERVIEWER_RENDERDOC_TRIGGER_PATH"])

    rd.InitialiseReplay(rd.GlobalEnvironment(), [])
    target = None
    try:
        ident = rd.EnumerateRemoteTargets("", 0)
        while ident != 0:
            candidate = rd.CreateTargetControl(
                "", ident, "ForeverViewer exact-frame capture", False)
            if candidate is not None:
                if candidate.GetPID() == expected_pid:
                    target = candidate
                    break
                candidate.Shutdown()
            ident = rd.EnumerateRemoteTargets("", ident)
        if target is None:
            raise RuntimeError(
                f"RenderDoc target process {expected_pid} was not available")
        target.TriggerCapture(1)
        output.write_text(json.dumps({
            "api": target.GetAPI(),
            "ident": ident,
            "pid": target.GetPID(),
            "target": target.GetTarget(),
        }, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        return 0
    finally:
        if target is not None:
            target.Shutdown()
        rd.ShutdownReplay()


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as error:
        print(f"RenderDoc capture trigger: {error}", file=sys.stderr)
        raise SystemExit(1)
