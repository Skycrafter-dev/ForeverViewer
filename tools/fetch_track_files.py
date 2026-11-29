#!/usr/bin/env python3
"""Downloads the files tracks name with a download address.

  fetch_track_files.py OUT_DIR TRACK.Challenge.Gbx|REPLAY.Replay.Gbx ...

A TMNF/TMUF track lists its custom files (signs, skins, mods, videos,
music) in its header as <dep file="Skins\\..." url="http://..."/>; the game
downloads them when it loads the track. This stores each one under OUT_DIR
by its game path (OUT_DIR/Skins/Any/Advertisement/X.zip), the layout the
renderer reads as its download folder (embed Options::downloadDirectory,
--downloads). Files already there are kept. Prints one line per file and
writes OUT_DIR/fetch-log.json with what failed.
"""
import json
import os
import re
import sys
import urllib.error
import urllib.parse
import urllib.request

DEP = re.compile(rb'<dep\s+file="([^"]*)"(?:\s+url="([^"]*)")?\s*/>')
# Music and sounds do not affect images.
SKIP_EXTENSIONS = {".ogg", ".mux", ".wav", ".mp3"}


def safe_relative(game_path):
    parts = [p for p in re.split(r"[\\/]+", game_path) if p not in ("", ".")]
    if not parts or any(p == ".." or ":" in p for p in parts):
        return None
    return os.path.join(*parts)


def fetch(url, timeout=15):
    request = urllib.request.Request(url, headers={"User-Agent": "ForeverViewer"})
    with urllib.request.urlopen(request, timeout=timeout) as response:
        return response.read()


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    out = argv[1]
    os.makedirs(out, exist_ok=True)
    log_path = os.path.join(out, "fetch-log.json")
    try:
        with open(log_path) as file:
            log = json.load(file)
    except (OSError, ValueError):
        log = {}
    for track in argv[2:]:
        with open(track, "rb") as file:
            data = file.read(1 << 20)
        for game_path, url in DEP.findall(data):
            game_path = game_path.decode("utf-8", "replace")
            url = url.decode("utf-8", "replace") if url else ""
            relative = safe_relative(game_path)
            if relative is None or not url:
                continue
            if os.path.splitext(relative)[1].lower() in SKIP_EXTENSIONS:
                continue
            target = os.path.join(out, relative)
            if os.path.exists(target):
                continue
            try:
                body = fetch(urllib.parse.quote(url, safe=":/?&=%#+~@!$,;'()*[]"))
                if not body:
                    raise ValueError("empty response")
                os.makedirs(os.path.dirname(target), exist_ok=True)
                with open(target + ".part", "wb") as file:
                    file.write(body)
                os.replace(target + ".part", target)
                log[game_path] = {"url": url, "bytes": len(body)}
                print(f"ok    {game_path} ({len(body)} bytes)")
            except (urllib.error.URLError, OSError, ValueError) as failure:
                log[game_path] = {"url": url, "error": str(failure)[:200]}
                print(f"fail  {game_path}: {failure}")
    with open(log_path, "w") as file:
        json.dump(log, file, indent=1, sort_keys=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
