#!/usr/bin/env python3
"""Build the title screen's backdrop art: src/splash_art.c / .h.

The source is the website's backdrop (the server repo's
expance_server/site/assets/sky-wide.webp): a nebula and a black hole on
black. It becomes two 4-bit sprites in the blitter's run-length format
(sprites.h, PROTOCOL.md "SPRITE"), drawn over a black screen:

* the nebula at half resolution (160 x 120), blitted at 2x: it is all soft
  gradients, so the lost detail doesn't show. Near-black is transparent.
* the black hole (the bright disk, the photon ring and the black core) at
  full resolution, over the nebula, wherever it adds detail the 2x nebula
  doesn't have.

Each has its own colours (NEB_COLORS; HOLE_COLORS plus the UI's black), in
palette slots SPLASH_PAL_FIRST.. that the title screen borrows while it is
up (render.c puts the art palette back).

    python3 tools/mksplash.py path/to/sky-wide.webp
    python3 tools/mksplash.py sky-wide.webp --preview /tmp/splash.png

Needs Pillow and numpy (a build-time tool only; the output is committed).
"""
from __future__ import annotations

import argparse
from pathlib import Path

import numpy as np
from PIL import Image

W, H = 320, 240                 # the screen
HOLE_AT = (280, 168)            # where the black hole's centre lands on screen
SCALE = 6.6                     # source pixels per screen pixel
NEB_SHIFT = 1                   # nebula drawn at 2x
NEB_COLORS = 8                  # + transparent
HOLE_COLORS = 10
HOLE_BOX = (112, 46)            # screen-pixel window around the hole
DIM = 0.65                      # nebula brightness (keeps the menu text readable)
BLACK_CUT = 14                  # nebula pixels darker than this (max channel) are see-through
DETAIL = 26                     # hole pixels this far from the nebula under them are drawn
PAL_FIRST = 226                 # palette slots 226..255 (30 colours)
C_SPACE = 0                     # the UI palette's black (the hole's core)
MAX_RUN = 127


def find_hole(img: np.ndarray, guess: tuple[int, int]) -> tuple[int, int]:
    """The black core's centre near `guess` (source pixels)."""
    gx, gy = guess
    r = 220
    win = img[gy - r:gy + r, gx - r:gx + r].astype(float).sum(axis=2)
    # the core: a dark disc inside the brightest region of the image
    dark = win < 60
    bright = win > 500
    ys, xs = np.nonzero(bright)
    cy, cx = ys.mean(), xs.mean()
    yy, xx = np.mgrid[0:win.shape[0], 0:win.shape[1]]
    near = dark & ((yy - cy) ** 2 + (xx - cx) ** 2 < 120 ** 2)
    ys, xs = np.nonzero(near)
    return int(round(gx - r + xs.mean())), int(round(gy - r + ys.mean()))


def view(src: Image.Image, hole: tuple[int, int], w: int, h: int, scale: float) -> np.ndarray:
    """The screen's view of the source (w x h pixels, `scale` source px each),
    black outside the source."""
    left = hole[0] - HOLE_AT[0] * SCALE
    top = hole[1] - HOLE_AT[1] * SCALE
    box = tuple(round(v) for v in (left, top, left + w * scale, top + h * scale))
    # crop() pads with black outside the source; BOX averages each pixel's area
    return np.asarray(src.crop(box).resize((w, h), Image.Resampling.BOX), dtype=np.float64)


def kmeans(px: np.ndarray, k: int, iters: int = 30) -> np.ndarray:
    """k colours for the pixels px (n x 3), brightness-ordered."""
    order = np.argsort(px.sum(axis=1))
    cent = px[order[np.linspace(0, len(px) - 1, k).astype(int)]].copy()
    for _ in range(iters):
        lab = np.argmin(((px[:, None, :] - cent[None]) ** 2).sum(axis=2), axis=1)
        for i in range(k):
            m = px[lab == i]
            if len(m):
                cent[i] = m.mean(axis=0)
    return cent[np.argsort(cent.sum(axis=1))]


def nearest(px: np.ndarray, cent: np.ndarray) -> np.ndarray:
    return np.argmin(((px[..., None, :] - cent) ** 2).sum(axis=-1), axis=-1)


def rle(idx: np.ndarray, table: list[int]) -> bytes:
    """Rows of nibble indices (-1 = transparent) -> the blitter's format."""
    out = bytearray([len(table)] + table)
    for row in idx:
        segs, x, n = [], 0, len(row)
        while x < n:
            skip = 0
            while x < n and row[x] < 0:
                x += 1
                skip += 1
            if x >= n:
                break
            if skip > 255:                          # (never at these widths)
                raise ValueError("skip too long")
            # a run of one colour, or literals up to the next run of 3+
            run = 1
            while x + run < n and row[x + run] == row[x] and run < MAX_RUN:
                run += 1
            if run >= 3:
                segs.append(bytes([skip, 0x80 | run, int(row[x])]))
                x += run
                continue
            lit = []
            while x < n and row[x] >= 0 and len(lit) < MAX_RUN:
                r = 1
                while x + r < n and row[x + r] == row[x]:
                    r += 1
                if r >= 3:                          # leave it for a run
                    break
                lit.append(int(row[x]))
                x += 1
            if not lit:
                continue
            packed = bytearray()
            for i in range(0, len(lit), 2):
                hi = lit[i]
                lo = lit[i + 1] if i + 1 < len(lit) else 0
                packed.append(hi << 4 | lo)
            segs.append(bytes([skip, len(lit)]) + packed)
        if len(segs) > 255:
            raise ValueError("too many segments in a row")
        out.append(len(segs))
        for s in segs:
            out += s
    return bytes(out)


def build(src_path: Path):
    src = Image.open(src_path).convert("RGB")
    hole = find_hole(np.asarray(src), (2117, 459))

    # nebula: half resolution, dimmed, near-black transparent
    neb = view(src, hole, W >> NEB_SHIFT, H >> NEB_SHIFT, SCALE * (1 << NEB_SHIFT)) * DIM
    see = neb.max(axis=2) < BLACK_CUT
    neb_cols = kmeans(neb[~see], NEB_COLORS)
    neb_idx = nearest(neb, neb_cols)
    neb_idx[see] = -1

    # the hole: full resolution where it differs from the 2x nebula under it
    bw, bh = HOLE_BOX
    bx, by = min(W - bw, HOLE_AT[0] - bw // 2), HOLE_AT[1] - bh // 2
    cx, cy = HOLE_AT[0] - bx, HOLE_AT[1] - by       # the hole within the box
    full = view(src, hole, W, H, SCALE)
    hi = full[by:by + bh, bx:bx + bw]
    lo_cols = np.vstack([neb_cols, [[0, 0, 0]]])
    lo = lo_cols[np.repeat(np.repeat(neb_idx, 2, axis=0), 2, axis=1)[by:by + bh, bx:bx + bw]]
    lo = lo / DIM                                   # compare like with like
    diff = np.abs(hi - lo).max(axis=2)
    yy, xx = np.mgrid[0:bh, 0:bw]
    inside = ((xx - cx) / (bw / 2)) ** 2 + ((yy - cy) / (bh / 2)) ** 2 < 1.0
    core = (hi.max(axis=2) < 40) & (((xx - cx) ** 2 + (yy - cy) ** 2) < 14 ** 2)
    draw = inside & ((diff > DETAIL) | core)
    hole_cols = kmeans(hi[draw & ~core], HOLE_COLORS)
    hole_idx = nearest(hi, hole_cols)
    # the core is the UI's black: one more table entry (index HOLE_COLORS)
    hole_idx[core] = HOLE_COLORS
    hole_idx[~draw] = -1
    neb_table = list(range(PAL_FIRST, PAL_FIRST + NEB_COLORS))
    hole_table = list(range(PAL_FIRST + NEB_COLORS, PAL_FIRST + NEB_COLORS + HOLE_COLORS))
    hole_table.append(C_SPACE)
    pal = np.clip(np.vstack([neb_cols, hole_cols]), 0, 255).round().astype(int)
    return {
        "neb": rle(neb_idx, neb_table), "neb_w": W >> NEB_SHIFT, "neb_h": H >> NEB_SHIFT,
        "hole": rle(hole_idx, hole_table), "hole_w": bw, "hole_h": bh,
        "hole_x": bx, "hole_y": by, "pal": pal,
        "neb_idx": neb_idx, "hole_idx": hole_idx,
    }


def preview(art, path: Path) -> None:
    """What the blitter will draw, on black (no UI)."""
    pal = art["pal"]
    img = np.zeros((H, W, 3), np.uint8)
    img[:] = (0, 0, 10)
    big = np.repeat(np.repeat(art["neb_idx"], 2, axis=0), 2, axis=1)
    m = big >= 0
    img[m] = pal[big[m]]
    hi = art["hole_idx"]
    sub = img[art["hole_y"]:art["hole_y"] + art["hole_h"], art["hole_x"]:art["hole_x"] + art["hole_w"]]
    m = hi >= 0
    cols = np.vstack([pal[NEB_COLORS:], [[0, 0, 10]]])
    sub[m] = cols[hi[m]]
    Image.fromarray(img).save(path)


def c_bytes(name: str, data: bytes) -> str:
    rows = [", ".join(f"0x{b:02X}" for b in data[i:i + 16]) for i in range(0, len(data), 16)]
    return f"const uint8_t {name}[{len(data)}] = {{\n    " + ",\n    ".join(rows) + "\n};\n"


def write(art, out_dir: Path) -> None:
    n = len(art["pal"])
    head = f"""#ifndef EXPANCE_SPLASH_ART_H
#define EXPANCE_SPLASH_ART_H
/* Generated by tools/mksplash.py from the website's backdrop: do not edit.
 * The title screen's nebula and black hole, 4-bit sprites for sprite_blit
 * (sprites.h), and the colours they use in palette slots
 * SPLASH_PAL_FIRST.. (borrowed while the title screen is up). */
#include <stdint.h>

#define SPLASH_PAL_FIRST  {PAL_FIRST}
#define SPLASH_PAL_COUNT  {n}
#define SPLASH_NEB_H      {art["neb_h"]}     /* rows; drawn at 2x (shift 1) at 0,0 */
#define SPLASH_NEB_SHIFT  {NEB_SHIFT}
#define SPLASH_HOLE_X     {art["hole_x"]}
#define SPLASH_HOLE_Y     {art["hole_y"]}
#define SPLASH_HOLE_H     {art["hole_h"]}

extern const uint8_t splash_pal[SPLASH_PAL_COUNT][3];
extern const uint8_t splash_nebula[{len(art["neb"])}];
extern const uint8_t splash_hole[{len(art["hole"])}];

#endif
"""
    pal_rows = ",\n    ".join("{%d, %d, %d}" % tuple(c) for c in art["pal"])
    body = ("/* Generated by tools/mksplash.py from the website's backdrop: do not edit. */\n"
            '#include "splash_art.h"\n\n'
            f"const uint8_t splash_pal[SPLASH_PAL_COUNT][3] = {{\n    {pal_rows}\n}};\n\n"
            + c_bytes("splash_nebula", art["neb"]) + "\n" + c_bytes("splash_hole", art["hole"]))
    (out_dir / "splash_art.h").write_text(head)
    (out_dir / "splash_art.c").write_text(body)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("source", type=Path, help="the website's sky-wide image")
    ap.add_argument("--out", type=Path, default=Path(__file__).resolve().parent.parent / "src")
    ap.add_argument("--preview", type=Path, help="also write a PNG of the art alone")
    a = ap.parse_args()
    assert NEB_COLORS <= 16 and HOLE_COLORS + 1 <= 16       # 4-bit colour tables
    art = build(a.source)
    assert PAL_FIRST + len(art["pal"]) <= 256
    write(art, a.out)
    if a.preview:
        preview(art, a.preview)
    print(f"nebula {len(art['neb'])} B, hole {len(art['hole'])} B, "
          f"{len(art['pal'])} colours from slot {PAL_FIRST}")


if __name__ == "__main__":
    main()
