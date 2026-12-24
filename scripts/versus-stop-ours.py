#!/usr/bin/env python3
"""Close only the HITMAN copies that versus-launch.sh started, and wait until they are gone.

  versus-stop-ours.py record   note the running games (called by versus-launch.sh)
  versus-stop-ours.py          close the noted ones

Each game is noted by process id and start time, so an old note never matches a new process.
"""
import os
import pathlib
import signal
import sys
import time

NOTE = pathlib.Path(os.environ.get("XDG_RUNTIME_DIR", "/tmp")) / "versus-game-pids"


def start_time(pid):
    try:
        stat = pathlib.Path(f"/proc/{pid}/stat").read_text()
    except OSError:
        return None
    name, rest = stat[stat.index("(") + 1 : stat.rindex(")")], stat[stat.rindex(")") + 2 :].split()
    return rest[19] if name == "hitman3.exe" and rest[0] != "Z" else None


def running():
    pids = [int(p.name) for p in pathlib.Path("/proc").iterdir() if p.name.isdigit()]
    return {p: t for p in pids if (t := start_time(p))}


def ours():
    if not NOTE.exists():
        return []
    noted = [line.split() for line in NOTE.read_text().splitlines()]
    return [int(p) for p, t in noted if start_time(int(p)) == t]


if sys.argv[1:] == ["record"]:
    NOTE.write_text("".join(f"{p} {t}\n" for p, t in running().items()))
    sys.exit(0)

for pid in ours():
    os.kill(pid, signal.SIGTERM)
deadline = time.time() + 20
while ours() and time.time() < deadline:
    time.sleep(0.25)
if ours():
    sys.exit(f"still running: {ours()}")
time.sleep(1)
print("closed; other HITMAN copies left alone:", len(running()))
