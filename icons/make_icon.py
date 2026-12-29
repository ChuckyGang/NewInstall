#!/usr/bin/env python3
"""Writes "Installed Software.info", a Workbench project icon that opens
NewInstall's list of installed software (tooltype INSTALLED)."""
import os, struct
W, H = 48, 24
px = [[0] * W for _ in range(H)]                 # 0 grey 1 black 2 white 3 blue
def box(x, y, w, h, c):
    for j in range(y, y + h):
        for i in range(x, x + w): px[j][i] = c
box(6, 2, 36, 20, 1); box(7, 3, 34, 18, 2)       # a window ...
box(7, 3, 34, 3, 3)                              # ... with a title bar
for n, l in enumerate((17, 21, 14, 19)):         # ... and a list with ticks
    y = 8 + 3 * n
    box(10, y, 3, 2, 3); box(16, y, l, 1, 1)
planes = b""
for p in range(2):
    for row in px:
        v = 0
        for c in row: v = v << 1 | (c >> p & 1)
        planes += v.to_bytes(W // 8, "big")
s = lambda t: struct.pack(">I", len(t) + 1) + t.encode("latin-1") + b"\0"
tt = ["INSTALLED"]
gadget = struct.pack(">IhhhhHHHIIIIIHI", 0, 0, 0, W, H + 1, 4, 3, 1, 1, 0, 0, 0, 0, 0, 1)
d = struct.pack(">HH", 0xE310, 1) + gadget
d += struct.pack(">BBIIiiIII", 4, 0, 1, 1, -0x80000000, -0x80000000, 0, 0, 8192)
d += struct.pack(">hhhhhIBBI", 0, 0, W, H, 2, 1, 3, 0, 0) + planes
d += s("Installer") + struct.pack(">I", (len(tt) + 1) * 4) + b"".join(map(s, tt))
open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "Installed Software.info"), "wb").write(d)
