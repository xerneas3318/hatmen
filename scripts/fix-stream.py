#!/usr/bin/env python3
"""Point the main account's Remote Play stream at the main account's display.

Both gamescopes publish a video source called "gamescope", and Steam may pick the second account's.
  fix-stream.py          fix the current stream once and say what it shows
  fix-stream.py watch    keep doing it for every new stream
"""
import json
import subprocess
import sys
import time


def main_display(pid):
    try:
        with open(f"/proc/{pid}/cmdline", "rb") as f:
            args = f.read().split(b"\0")
    except OSError:
        return False
    return b"pasta" not in args  # the second account's Steam runs inside pasta


def fix():
    dump = json.loads(subprocess.run(["pw-dump"], capture_output=True, text=True, check=True).stdout)
    info = {x["id"]: x.get("info") or {} for x in dump}
    props = {i: v.get("props") or {} for i, v in info.items()}
    pid = lambda i: props.get(props[i].get("client.id"), {}).get("pipewire.sec.pid")
    want = [i for i, p in props.items() if p.get("node.name") == "gamescope" and main_display(pid(i))]
    streams = [i for i, p in props.items() if p.get("node.name") == "steam" and p.get("media.class") == "Stream/Input/Video"]
    if not want:
        return "the main account's display is not running"
    for s in streams:
        src = [v["output-node-id"] for v in info.values() if v.get("input-node-id") == s]
        if src and src != want[:1]:
            serial = str(props[want[0]]["object.serial"])
            subprocess.run(["pw-metadata", str(s), "target.object", serial, "Spa:Id"], capture_output=True, check=True)
            return f"stream {s} moved from source {src} to {want[0]}"
    return "nothing to fix"


if sys.argv[1:] == ["watch"]:
    while True:
        try:
            r = fix()
            if "moved" in r:
                print(r, flush=True)
        except (subprocess.CalledProcessError, ValueError, KeyError) as e:
            print("skipped:", repr(e), flush=True)
        time.sleep(1)
print(fix())
