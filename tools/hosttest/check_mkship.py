#!/usr/bin/env python3
"""Tests tools/mkship.py: every kind of input makes a pack the calculator's
own rules accept, the right way round, in the right colours; bad input is
refused with a message."""
import base64
import json
import math
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

TOOLS = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(TOOLS))
import mkassets as A  # noqa: E402
import mkship as M  # noqa: E402


def make(*args, code=0):
    r = subprocess.run([sys.executable, str(TOOLS / "mkship.py"), *map(str, args)], capture_output=True, text=True)
    assert r.returncode == code, (args, r.stdout, r.stderr)
    assert "Traceback" not in r.stderr, r.stderr
    return r.stdout + r.stderr


def ball(c, r, n=24, m=32):
    v = [(c[0] + r[0] * math.cos(math.pi * i / n), c[1] + r[1] * math.sin(math.pi * i / n) * math.cos(math.tau * j / m),
          c[2] + r[2] * math.sin(math.pi * i / n) * math.sin(math.tau * j / m)) for i in range(n + 1) for j in range(m)]
    f = []
    for i in range(n):
        for j in range(m):
            a, b, k, d = i * m + j, i * m + (j + 1) % m, (i + 1) * m + (j + 1) % m, (i + 1) * m + j
            f += [(a, d, k), (a, k, b)]
    return v, f


# (fwd, right, up): a long hull, a fin on top at the back, a red nose
PARTS = [("hull", "Hull", (.6, .62, .7), ball((0, 0, 0), (6, 1.5, 1))),
         ("nose", "Nose", (.95, .2, .2), ball((5.4, 0, 0), (1.5, .9, .8))),
         ("dorsal fin", "Fin", (.2, .4, .9), ball((-4, 0, 1.6), (1, .25, 1.4)))]


def write_obj(path):                                     # x right, y up, -z ahead
    path.with_suffix(".mtl").write_text("".join(f"newmtl {m}\nKd {c[0]} {c[1]} {c[2]}\n" for _, m, c, _ in PARTS))
    out, base = [f"mtllib {path.stem}.mtl"], 1
    for name, mat, _, (v, f) in PARTS:
        out += [f"o {name}", f"usemtl {mat}"] + [f"v {r} {u} {-w}" for w, r, u in v]
        out += ["f " + " ".join(str(i + base) for i in t) for t in f]
        base += len(v)
    path.write_text("\n".join(out))


def write_stl(path):                                     # z up, y ahead
    rec = b""
    n = 0
    for *_, (v, f) in PARTS:
        p = np.array([(r, w, u) for w, r, u in v], "<f4")[np.array(f)]
        rec += b"".join(bytes(12) + t.tobytes() + bytes(2) for t in p)
        n += len(f)
    path.write_bytes(bytes(80) + n.to_bytes(4, "little") + rec)


def write_gltf(path):                                    # y up, +z ahead, x to port
    blob, views, acc, meshes, mats = b"", [], [], [], []
    for name, mat, col, (v, f) in PARTS:
        for a, kind, shape in ((np.array([(-r, u, w) for w, r, u in v], "<f4"), 5126, "VEC3"),
                               (np.array(f, "<u2").reshape(-1), 5123, "SCALAR")):
            views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": a.nbytes})
            acc.append({"bufferView": len(views) - 1, "componentType": kind, "count": len(a), "type": shape})
            blob += a.tobytes() + bytes(-a.nbytes % 4)
        mats.append({"name": mat, "pbrMetallicRoughness": {"baseColorFactor": [c ** 2.2 for c in col] + [1]}})
        meshes.append({"name": name, "primitives": [{"attributes": {"POSITION": len(acc) - 2},
                                                     "indices": len(acc) - 1, "material": len(mats) - 1}]})
    path.write_text(json.dumps({
        "asset": {"version": "2.0"}, "bufferViews": views, "accessors": acc, "meshes": meshes, "materials": mats,
        "buffers": [{"byteLength": len(blob), "uri": "data:;base64," + base64.b64encode(blob).decode()}],
        "nodes": [{"mesh": i} for i in range(len(meshes))], "scenes": [{"nodes": list(range(len(meshes)))}]}))


def picture(path, across, down, depth, plain=False):
    v = np.concatenate([np.array(p[3][0]) for p in PARTS])
    im = Image.new("RGBA", (320, 160), (255, 255, 255, 255) if plain else (0, 0, 0, 0))
    d, tris, base = ImageDraw.Draw(im), [], 0
    for _, _, col, (vs, f) in PARTS:
        tris += [(depth(v[[i + base for i in t]].mean(0)), [i + base for i in t], col) for t in f]
        base += len(vs)
    for _, t, col in sorted(tris, key=lambda x: x[0]):
        d.polygon([(160 + 20 * across(v[i]), 80 + 20 * down(v[i])) for i in t],
                  fill=tuple(int(c * 255) for c in col) + (255,))
    im.save(path)


def check_ship(path, colours=True, named=True):
    ship = M.read_pack(path)[0]
    vs, fs, _ = M.mesh_parts(ship)
    v = np.array(vs, float)
    used = v[np.unique([f[:3] for f in fs])]
    assert len(vs) <= 64 and len(fs) <= 96 and np.abs(v).max() == 127
    assert np.ptp(used[:, 0]) > 3 * np.ptp(used[:, 1]), "the nose does not point ahead"
    top = v[v[:, 2].argmax()]
    assert top[0] < -40 and abs(top[1]) < 12, f"the fin is not on top at the back: {top}"
    vol = sum(np.dot(v[a], np.cross(v[b], v[c])) for a, b, c, *_ in fs)
    assert vol > 0, "the faces look inward"
    if colours:
        mid = [(v[list(f[:3])].mean(0), f[4] & 31, f[3]) for f in fs]
        assert {c for p, c, _ in mid if p[0] > 110} == {A.RED}, "the nose is not red"
        fin = [(c, s) for p, c, s in mid if p[2] > 12]
        assert fin and {c for c, _ in fin} == {A.BLUE}, "the fin is not blue"
        assert not named or {s for _, s in fin} == {A.DORSAL}


def main():
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        out = d / "o.8xv"
        write_obj(d / "s.obj")
        write_stl(d / "s.stl")
        write_gltf(d / "s.gltf")
        for name in ("s.obj", "s.gltf"):
            make(d / name, "-o", out, "--preview", d / "p.png")
            check_ship(out)
            assert Image.open(d / "p.png").width > 600
        make(d / "s.obj", "-o", out, "--color", "hull=green", "--symmetry", "off")
        check_ship(out)
        assert any(f[4] & 31 == A.GREEN for f in M.mesh_parts(M.read_pack(out)[0])[1])
        make(d / "s.stl", "-o", out, "--color", "*=pink")
        check_ship(out, colours=False)
        assert {f[4] & 31 for f in M.mesh_parts(M.read_pack(out)[0])[1]} == {A.PINK}

        picture(d / "top.png", lambda p: p[0], lambda p: p[1], lambda p: p[2])
        picture(d / "side.png", lambda p: p[0], lambda p: -p[2], lambda p: p[1])
        picture(d / "left.png", lambda p: -p[0], lambda p: -p[2], lambda p: -p[1], plain=True)
        picture(d / "topleft.png", lambda p: -p[0], lambda p: -p[1], lambda p: p[2])
        picture(d / "front.png", lambda p: -p[1], lambda p: -p[2], lambda p: p[0])
        make("--top", d / "top.png", "--side", d / "side.png", "--front", d / "front.png", "-o", out)
        check_ship(out, named=False)
        make("--top", d / "topleft.png", "--side", d / "left.png", "--nose", "left", "--front", d / "front.png",
             "-o", out)
        check_ship(out, named=False)

        # a small model is kept point for point
        (d / "t.obj").write_text("v 0 0 -4\nv -1 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\nf 1 3 4\nf 1 4 2\nf 2 4 3\n")
        make(d / "t.obj", "-o", out)
        vs, fs, _ = M.mesh_parts(M.read_pack(out)[0])
        assert len(vs) == 4 and len(fs) == 4 and not any(f[4] for f in fs)
        assert min(v[0] for v in vs[:2]) == min(v[0] for v in vs)      # the engine lights: the first two points

        # palettes in every format read the same, and a flat picture uses them
        want = [(10, 20, 30), (200, 100, 50), (255, 255, 255)]
        (d / "a.gpl").write_text("GIMP Palette\nName: a\n#\n" + "".join("%d %d %d\tx\n" % c for c in want))
        (d / "a.pal").write_text("JASC-PAL\n0100\n3\n" + "".join("%d %d %d\n" % c for c in want))
        (d / "a.hex").write_text("".join("%02x%02x%02x\n" % c for c in want))
        (d / "a.act").write_bytes(b"".join(map(bytes, want)).ljust(768, b"\0") + b"\0\3\0\0")
        im = Image.new("RGB", (3, 1))
        for i, c in enumerate(want):
            im.putpixel((i, 0), c)
        im.save(d / "a.png")
        for kind in ("gpl", "pal", "hex", "act", "png"):
            make("--palette", d / f"a.{kind}", "-o", out)
            assert M.read_pack(out) == {7: A.palette(want)}, kind
        make("--flat", d / "top.png", "--palette", d / "a.gpl", "-o", out, "--ram")
        b = M.read_pack(out)[0]
        assert max(b[1:3]) == 64 and 255 in b[3:] and not set(b[3:]) & set(M.GLOW)
        make("--check", TOOLS.parent / "assets" / "EXPASSET.8xv")

        # refused, with a message
        (d / "bad.obj").write_text("v 0 0 0\nf 1 2 3\n")
        (d / "out.obj").write_text("mtllib ../../x.mtl\nv 0 0 0\n")
        (d / "cut.8xv").write_bytes(out.read_bytes()[:200])
        (d / "x.glb").write_bytes(b"glTF\2\0\0\0")
        Image.new("RGB", (5, 5)).save(d / "tiny.png")
        for args, text in ((["bad.obj"], "line 2"), (["out.obj"], "outside"), (["x.glb"], "not a readable"),
                           (["none.obj"], "no such file"), (["--check", "cut.8xv"], "checksum"),
                           (["--top", "tiny.png", "--side", "side.png"], "16 to 1024")):
            args = [a if a.startswith("--") else d / a for a in args]
            assert text in make(*args, "-o", d / "no.8xv", code=1), args
            assert not (d / "no.8xv").exists()
        assert "nothing to do" in make(code=2)
        assert "EXAMPLES" in make("--help")
    print("mkship: ok")


if __name__ == "__main__":
    main()
