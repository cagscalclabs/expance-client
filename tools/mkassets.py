#!/usr/bin/env python3
"""Build the test asset pack EXPASSET.8xv (stdlib only).

Layout (PROTOCOL.md, "Asset packs"):
    "ExpanCEASSETS" then TLV entries {u8 tag, u16 len LE, value}
    value[0] = 1 wireframe: u8 nverts, u8 nedges, nverts x {i8 fwd, right, up},
                            nedges x {u8 a, b, section (0-5, 255 none), colour (0 default)}
    value[0] = 2 texture:   u8 w, u8 h, w*h palette indices, 255 transparent
    value[0] = 4 palette:   u8 count, count x {r, g, b}  (palette 20, 21, ...)
    value[0] = 3 mesh:      u8 nverts, u8 nfaces, u8 nedges, verts,
                            nfaces x {u8 a, b, c, section, colour (0x80 = two-sided)},
                            nedges x {u8 a, b, section, colour}

Tags: 0 own ship (mesh, model or texture), 7 palette. Players customise
only their own ship; stations, stars, planets, asteroids, nebulae and the
Vex are always the server's default art (tags 1-6 are retired).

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
import struct
import sys
from pathlib import Path

MAGIC = b"ExpanCEASSETS"
APPVAR = b"EXPASSET"
FMT_MODEL, FMT_TEXTURE, FMT_MESH, FMT_PALETTE = 1, 2, 3, 4
MAX_VERTS, MAX_EDGES, MAX_TEX, NUM_COLORS = 64, 128, 64, 20
MAX_FACES, MAX_MESH_EDGES, TWO_SIDED = 96, 64, 0x80
T = 255  # transparent

# client palette (src/render.c)
SPACE, WHITE, DIM, GREY, YELLOW, ORANGE, RED, GREEN, CYAN, BLUE, PURPLE, PANEL, \
    DKRED, DKGREEN, BROWN, PINK, DKBLUE, DKCYAN, LTBLUE, DKPURPLE = range(20)
FORE, AFT, PORT, STBD, DORSAL, VENTRAL, NOSEC = 0, 1, 2, 3, 4, 5, 255


# --------------------------------------------------------------------------- encoders

def model(verts, edges) -> bytes:
    assert 1 <= len(verts) <= MAX_VERTS and 1 <= len(edges) <= MAX_EDGES
    out = bytearray([FMT_MODEL, len(verts), len(edges)])
    for v in verts:
        assert all(-128 <= c <= 127 for c in v), v
        out += struct.pack("<bbb", *v)
    for a, b, sec, col in edges:
        assert a < len(verts) and b < len(verts) and (sec <= 5 or sec == NOSEC) and col < NUM_COLORS
        out += bytes((a, b, sec, col))
    return bytes(out)


class Mesh:
    """Builds a solid model. tri() orients each face so it points away from
    `inside` (a point inside that part), which is what the server's back-face
    test expects: (b - a) x (c - a) on the (fwd, right, up) triples points
    outward."""

    def __init__(self) -> None:
        self.verts: list[tuple[int, int, int]] = []
        self.faces: list[tuple[int, int, int, int, int]] = []
        self.edges: list[tuple[int, int, int, int]] = []

    def v(self, p) -> int:
        p = tuple(int(round(c)) for c in p)
        assert all(-128 <= c <= 127 for c in p), p
        self.verts.append(p)
        return len(self.verts) - 1

    def tri(self, a, b, c, sec, col=0, inside=None, two_sided=False) -> None:
        if inside is not None:
            pa, pb, pc = self.verts[a], self.verts[b], self.verts[c]
            u = [pb[i] - pa[i] for i in range(3)]
            w = [pc[i] - pa[i] for i in range(3)]
            n = (u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0])
            out = [(pa[i] + pb[i] + pc[i]) / 3 - inside[i] for i in range(3)]
            if sum(n[i] * out[i] for i in range(3)) < 0:
                b, c = c, b
        self.faces.append((a, b, c, sec, col | (TWO_SIDED if two_sided else 0)))

    def quad(self, a, b, c, d, sec, col=0, inside=None, two_sided=False) -> None:
        self.tri(a, b, c, sec, col, inside, two_sided)
        self.tri(a, c, d, sec, col, inside, two_sided)

    def edge(self, a, b, sec, col=0) -> None:
        self.edges.append((a, b, sec, col))

    def encode(self) -> bytes:
        nv, nf, ne = len(self.verts), len(self.faces), len(self.edges)
        assert 1 <= nv <= MAX_VERTS and 1 <= nf <= MAX_FACES and ne <= MAX_MESH_EDGES
        out = bytearray([FMT_MESH, nv, nf, ne])
        for p in self.verts:
            out += struct.pack("<bbb", *p)
        for a, b, c, sec, col in self.faces:
            assert max(a, b, c) < nv and (sec <= 5 or sec == NOSEC)
            assert (col & 0x1F) < NUM_COLORS and not col & 0x60
            out += bytes((a, b, c, sec, col))
        for a, b, sec, col in self.edges:
            assert max(a, b) < nv and col < NUM_COLORS
            out += bytes((a, b, sec, col))
        assert 2 + len(out) <= 1024, "a model must fit one frame"
        return bytes(out)


def texture(rows: list[list[int]]) -> bytes:
    h, w = len(rows), len(rows[0])
    assert 1 <= w <= MAX_TEX and 1 <= h <= MAX_TEX
    out = bytearray([FMT_TEXTURE, w, h])
    for r in rows:
        assert len(r) == w
        out += bytes(r)
    return bytes(out)


def palette(rgb: list[tuple[int, int, int]]) -> bytes:
    assert 1 <= len(rgb) <= 236
    return bytes([FMT_PALETTE, len(rgb)]) + bytes(c for t in rgb for c in t)


def pack(entries: list[tuple[int, bytes]]) -> bytes:
    out = bytearray(MAGIC)
    for tag, value in entries:
        out += struct.pack("<BH", tag, len(value)) + value
    return bytes(out)


def to_8xv(name: bytes, body: bytes, archived: bool) -> bytes:
    """TI-84 Plus CE appvar file around body."""
    vardata = struct.pack("<H", len(body)) + body
    entry = struct.pack("<HHB8sBBH", 0x0D, len(vardata), 0x15, name.ljust(8, b"\0"),
                        0, 0x80 if archived else 0, len(vardata)) + vardata
    comment = b"ExpanCE test assets".ljust(42, b"\0")
    head = b"**TI83F*\x1a\x0a\x00" + comment + struct.pack("<H", len(entry))
    return head + entry + struct.pack("<H", sum(entry) & 0xFFFF)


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
    return pack([
        (7, palette(pack_palette())),        # the pack's colours (own view only)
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
