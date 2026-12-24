#!/usr/bin/env python3
"""Print the X display of a player's game: versus-display.py 1|2 (it can change between launches)."""
import pathlib
import sys

for p in pathlib.Path("/proc").iterdir():
    try:
        if not p.name.isdigit() or (p / "comm").read_text().strip() != "hitman3.exe":
            continue
        env = dict(e.split("=", 1) for e in (p / "environ").read_bytes().decode(errors="replace").split("\0") if "=" in e)
        root = (p / "mountinfo").read_text()
    except OSError:
        continue
    player = "2" if ".hitman-player2" in root else "1"
    if sys.argv[1:] == [player]:
        print(env.get("DISPLAY", ""))
        break
    if not sys.argv[1:]:
        print("player", player, "pid", p.name, "display", env.get("DISPLAY"))
