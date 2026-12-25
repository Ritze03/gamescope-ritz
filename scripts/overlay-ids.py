#!/usr/bin/env python3
"""Fails if two controls of the menu share an ImGui id: they would share their clicks and hover.

Drives a RUNNING gamescope through its own console and walks every page and row, and what a
search for every word of every name finds. Changes no setting, but opens the menu: use an
instance of its own, not one with a game.

    GAMESCOPE_WAYLAND_DISPLAY=gamescope-0 scripts/overlay-ids.py [path/to/gamescopectl]
"""
import re, subprocess, sys, time

CTL = sys.argv[1] if len(sys.argv) > 1 else "build-agent/src/gamescopectl"
total = 0


def ctl(*a):
    o = subprocess.run([CTL, *a], capture_output=True, text=True, timeout=20)
    return re.sub(r"\x1b\[[0-9;]*m", "", o.stdout + o.stderr)


def found(where):
    global total
    o = ctl("overlay_e2_ids", "dump")
    n = re.search(r"(\d+) id conflicts", o)
    if not n:
        sys.exit("no answer from overlay_e2_ids: " + o)
    if int(n[1]):
        total += int(n[1])
        print(where + "\n" + "\n".join(l for l in o.splitlines() if "same id twice" in l))


ctl("settings_overlay_visible", "1")
time.sleep(0.6)
ctl("overlay_e2_ids", "on")

lines = ctl("overlay_e2_dump_keys").splitlines()
first = next(i for i, l in enumerate(lines) if "#area\t" in l)
cols = lines[first][lines[first].index("#") + 1:].split("\t")
rows = []
for l in lines[first + 1:]:
    if "#end" in l:
        break
    f = l.split("\t")
    rows.append(dict(zip(cols, [f[0].split(" ")[-1]] + f[1:])))

for r in rows:
    ctl("overlay_e2_select", "%s %s" % (r["area"], r["id"]))
    time.sleep(0.15)
    found(r["id"])

ctl("overlay_e2_palette", "open")
words = {""}
for r in rows:
    for v in r.values():
        words.update(w.lower() for w in re.findall(r"[A-Za-z]{2,}|[0-9]+", v))
for w in sorted(words):
    ctl("overlay_e2_palette", ("query " + w).strip())
    n = len([l for l in ctl("overlay_e2_palette", "list").splitlines() if "]" in l])
    for i in range(0, n + 1, 8):
        ctl("overlay_e2_palette", "sel %d" % i)
        time.sleep(0.1)
    found("search: " + w)
ctl("overlay_e2_palette", "close")
time.sleep(0.3)

print("%d rows, %d searches, %d conflicts" % (len(rows), len(words), total))
sys.exit(total > 0)
