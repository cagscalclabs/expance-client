#!/usr/bin/env python3
"""Build the test asset pack EXPASSET.8xv. Players make theirs with mkship.py,
which has the pack format; this only adds our own ship and colours.

This is a test "custom pack": its own ship mesh, and its own 64-colour
palette (8 ramps of 8) that the server quantises the player's own view to.
Other players near you see the ship (in their own colours); the palette
changes only your view.

    python3 tools/mkassets.py                 # writes assets/EXPASSET.8xv
    python3 tools/mkassets.py -o out.8xv --archive
    python3 tools/mkassets.py --raw pack.bin  # the bare appvar body as well
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from mkship import (AFT, APPVAR, BLUE, DIM, DORSAL, FORE, GREEN, GREY, MAGIC, ORANGE, PORT, RED,  # noqa: E402,F401
                    STBD, Mesh, encode_pack, encode_palette, to_8xv)


# --------------------------------------------------------------------------- models

def ship_model() -> bytes:
    """Own ship: a solid low-poly interceptor (34 faces). Diamond-section
    fuselage, glass canopy, swept wings with winglets, two engine pods with
    glowing nozzles, two tail fins. Colour 0 faces take the ship's base
    colour (cyan for your own ship). Axes (fwd, right, up)."""
    m = Mesh()
    nose = m.v((64, 0, 0))
    mid = [m.v(p) for p in ((10, 0, 11), (10, 14, 0), (10, 0, -10), (10, -14, 0))]
    aft = [m.v(p) for p in ((-40, 0, 9), (-40, 11, 0), (-40, 0, -8), (-40, -11, 0))]
    core = (0, 0, 0)
    # quadrant i runs from corner i to corner i+1: top->right is the upper
    # starboard panel, right->bottom the lower starboard, ...
    upper = (0, 3)                          # quadrants touching the top corner
    for i in range(4):
        j = (i + 1) % 4
        sec = STBD if i in (0, 1) else PORT
        col = 0 if i in upper else DIM      # light hull above, dark belly
        m.tri(nose, mid[i], mid[j], FORE, col if i in upper else GREY, core)
        m.quad(mid[i], mid[j], aft[j], aft[i], sec if i not in upper else DORSAL,
               col, core)
    m.quad(aft[0], aft[1], aft[2], aft[3], AFT, DIM, core)
    # canopy: a low pyramid on the spine
    cf, cl, cr, cb = m.v((36, 0, 6)), m.v((16, -6, 8)), m.v((16, 6, 8)), m.v((-4, 0, 10))
    ct = m.v((14, 0, 17))
    for a, b in ((cf, cl), (cr, cf), (cl, cb), (cb, cr)):
        m.tri(a, b, ct, DORSAL, BLUE, (15, 0, 8))
    for side, sec in ((1, STBD), (-1, PORT)):
        def p(f, r, u):
            return (f, r * side, u)
        root_f, root_b = mid[1 if side > 0 else 3], aft[1 if side > 0 else 3]
        tip_f, tip_b = m.v(p(-22, 62, 12)), m.v(p(-42, 62, 12))   # dihedral
        winglet = m.v(p(-40, 66, 26))
        m.quad(root_f, tip_f, tip_b, root_b, sec, GREY, two_sided=True)
        m.tri(tip_f, winglet, tip_b, sec, RED if side < 0 else GREEN, two_sided=True)
        # engine pod: a pyramid from a point in front to a triangular nozzle
        front = m.v(p(-12, 22, 1))
        noz = [m.v(p(-52, 22, 7)), m.v(p(-52, 28, -4)), m.v(p(-52, 16, -4))]
        pod_in = p(-40, 22, 0)
        for i in range(3):
            m.tri(front, noz[i], noz[(i + 1) % 3], sec, DIM, pod_in)
        m.tri(noz[0], noz[1], noz[2], AFT, ORANGE, pod_in)
        # tail fin
        fr, ft, fb = m.v(p(-26, 8, 9)), m.v(p(-50, 12, 28)), m.v(p(-46, 9, 8))
        m.tri(fr, ft, fb, DORSAL, 0, two_sided=True)
    return m.encode()


# --------------------------------------------------------------------------- palette

# The pack's palette: 8 ramps of 8 shades, dark to light, at 20 + 8 * ramp + shade.
RAMP_HUES = {          # name: (dark rgb, light rgb)
    "magenta": ((40, 6, 40), (255, 170, 240)),
    "teal":    ((4, 34, 40), (160, 255, 235)),
    "amber":   ((50, 22, 0), (255, 236, 150)),
    "lime":    ((14, 40, 6), (210, 255, 140)),
    "coral":   ((48, 10, 10), (255, 190, 160)),
    "indigo":  ((12, 10, 52), (180, 180, 255)),
    "sand":    ((40, 30, 20), (240, 225, 190)),
    "ice":     ((20, 30, 44), (235, 250, 255)),
}
RAMPS = list(RAMP_HUES)
SHADES = 8


def pack_palette() -> list[tuple[int, int, int]]:
    out = []
    for name in RAMPS:
        (r0, g0, b0), (r1, g1, b1) = RAMP_HUES[name]
        for k in range(SHADES):
            t = k / (SHADES - 1)
            out.append((round(r0 + (r1 - r0) * t), round(g0 + (g1 - g0) * t),
                        round(b0 + (b1 - b0) * t)))
    return out


def build() -> bytes:
    return encode_pack([
        (7, encode_palette(pack_palette())),        # the pack's colours (own view only)
        (0, ship_model()),                   # the player's own ship
    ])


def main() -> int:
    root = Path(__file__).resolve().parent.parent
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-o", "--out", type=Path, default=root / "assets" / "EXPASSET.8xv")
    ap.add_argument("--archive", action="store_true", help="mark the appvar archived")
    ap.add_argument("--raw", type=Path, help="also write the bare appvar body here")
    a = ap.parse_args()
    body = build()
    a.out.parent.mkdir(parents=True, exist_ok=True)
    a.out.write_bytes(to_8xv(APPVAR, body, a.archive))
    if a.raw:
        a.raw.write_bytes(body)
    print(f"{a.out}: {len(body)} bytes of assets")
    return 0


if __name__ == "__main__":
    sys.exit(main())
