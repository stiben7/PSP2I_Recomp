#!/usr/bin/env python3
"""Writes port/host/mods_builtin.c from the mods/ folder: the mods every build carries.
Run it after changing a file in mods/:  python3 port/host/embed_mods.py"""
import os
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
# folder in mods/  ->  folder name on the device (kept as the names players already have)
MODS = [("Additional-PA-for-melee-and-range", "Additional PA for melee and range"),
        ("Boost-Photon-Colors", "Boost-Photon-Colors"),
        ("Developer-Test-Missions", "Developer-Test-Missions"),
        ("Unlock-Costumes", "Unlock-Costumes"),
        ("Unlock-Room-Items", "Unlock-Room-Items"),
        ("Unlock-Open-Missions", "Unlock-Open-Missions"),
        ("Unlock-Story-Missions", "Unlock-Story-Missions")]
def cstr(b):
    out = '"'
    for c in b:
        if c == 10: out += '\\n"\n    "'
        elif c in (34, 92): out += '\\' + chr(c)
        elif 32 <= c < 127: out += chr(c)
        else: out += '\\%03o' % c
    return out + '"'
lines = ["/* Written by port/host/embed_mods.py from mods/: change the files there, then run it. */",
         "#include \"mods_builtin.h\"", "", "const builtin_file BUILTIN_MODS[] = {"]
for src, dev in MODS:
    d = os.path.join(ROOT, "mods", src)
    for f in sorted(os.listdir(d)):
        data = open(os.path.join(d, f), "rb").read()
        lines.append('  { "%s", "%s", %d,\n    %s },' % (dev, f, len(data), cstr(data)))
lines += ["  { 0, 0, 0, 0 }", "};", ""]
open(os.path.join(ROOT, "port", "host", "mods_builtin.c"), "w").write("\n".join(lines))
print("wrote mods_builtin.c")
