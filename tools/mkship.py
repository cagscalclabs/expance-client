#!/usr/bin/env python3
"""Make an ExpanCE asset pack (EXPASSET.8xv) from your own ship.

Give it ONE of these:

  a 3D model      mkship.py ship.obj            (.obj, .stl, .glb, .gltf)
  views of it     mkship.py --top top.png --side side.png --front front.png
  a flat picture  mkship.py --flat ship.png     (looks the same from all round)

and, if you like, your own colours with --palette. Then send EXPASSET.8xv to
the calculator. The game loads it at start: the title screen counts the assets
it took. Look at the ship first with --preview ship.png.
"""
from __future__ import annotations

import argparse
import base64
import colorsys
import heapq
import io
import json
import math
import re
import struct
import sys
import urllib.parse
from collections import Counter, defaultdict
from pathlib import Path

try:
    import numpy as np
    from PIL import Image, ImageDraw
except ImportError as e:
    sys.exit(f"mkship.py needs numpy and Pillow ({e}).\nInstall them with:  python3 -m pip install numpy pillow")

EPILOG = """\
3D MODELS
  The game draws at most 64 points and 96 triangles, so a bigger model is
  simplified to fit. A model within the limits is kept as it is. Simple shapes
  come out best: small separate parts (antennas, greebles) are left out.
  Export from Blender as OBJ or glTF with its materials. Which way it points is
  taken from the file type; if the preview shows it wrong, say so, for example
  --forward +x --up +z.

PICTURES OF THE SHIP (--top, --side, --front, and --bottom, --back)
  PNG with a transparent background, or one plain background colour. Each 16 to
  1024 pixels wide and high; empty borders do not matter. Draw them straight on,
  without perspective, and to the same scale:
    --top, --bottom, --side   nose to the RIGHT (or see --nose)
    --front                   looking at the nose
    --back                    looking at the engines
  --top and --side are needed. --front (or --back) makes round shapes round:
  without it the hull is boxy. --bottom only adds colours: without it the belly
  has the colours of the top. The shape is carved out of the outlines, so
  hollows that no outline shows are filled in.

A FLAT PICTURE (--flat)
  One picture of up to 64 x 64 pixels; a larger one is shrunk. It can use every
  colour of the palette, but always faces the viewer and is not lit. You mostly
  see your ship from behind, so draw it from there, or from above, nose up.

COLOURS
  Faces of a 3D ship can only use the game's 20 fixed colours; materials and
  pictures are matched to the nearest. Choose one yourself with --color:
    --color glass=blue --color engine=orange    (material names)
    --color '*=base'                            (everything)
  'base' is the ship's usual colour: cyan for you, others by what you are to
  them. Colours: base """ + "{colors}" + """

PALETTE (--palette)
  1 to 236 colours for YOUR view of the game: planets, stars and ships are drawn
  in them. Other pilots keep their own. --flat is drawn in them too, so the
  palette needs the colours of your ship. Files:
    .gpl (GIMP)   .pal (JASC)   .act (Photoshop)   .hex or .txt (RRGGBB a line)
    .png          (each different colour, left to right, top to bottom)
  Give a good range, dark to light, or planets look coarse.

SECTIONS
  Every face belongs to a ship section, which glows when that section is hot and
  goes dim when it is destroyed. It is worked out from where the face is. To
  choose, name an object, group or material fore, aft, port, starboard, dorsal
  or ventral.

EXAMPLES
  mkship.py ship.obj --preview ship.png
  mkship.py ship.stl --color '*=grey' --forward +x
  mkship.py --top t.png --side s.png --front f.png --palette mine.gpl
  mkship.py --palette mine.gpl                   only new colours
  mkship.py --check EXPASSET.8xv --preview p.png what is in a pack

Players near you see your ship. Only use models and pictures that you have the
right to use and share.
"""

# --------------------------------------------------------------------------- the pack format
# Layout (PROTOCOL.md, "Asset packs"):
#     "ExpanCEASSETS" then TLV entries {u8 tag, u16 len LE, value}
#     value[0] = 1 wireframe: u8 nverts, u8 nedges, nverts x {i8 fwd, right, up},
#                             nedges x {u8 a, b, section (0-5, 255 none), colour (0 default)}
#     value[0] = 2 texture:   u8 w, u8 h, w*h palette indices, 255 transparent
#     value[0] = 4 palette:   u8 count, count x {r, g, b}  (palette 20, 21, ...)
#     value[0] = 3 mesh:      u8 nverts, u8 nfaces, u8 nedges, verts,
#                             nfaces x {u8 a, b, c, section, colour (0x80 = two-sided)},
#                             nedges x {u8 a, b, section, colour}
#
# Tags: 0 own ship (mesh, model or texture), 7 palette. Players customise
# only their own ship; stations, stars, planets, asteroids, nebulae and the
# Vex are always the server's default art (tags 1-6 are retired).

MAGIC = b"ExpanCEASSETS"
APPVAR = b"EXPASSET"
FMT_MODEL, FMT_TEXTURE, FMT_MESH, FMT_PALETTE = 1, 2, 3, 4
MAX_VERTS, MAX_EDGES, MAX_TEX, NUM_COLORS = 64, 128, 64, 20
MAX_FACES, MAX_MESH_EDGES, TWO_SIDED = 96, 64, 0x80
CLEAR = 255  # transparent

# client palette (src/render.c)
SPACE, WHITE, DIM, GREY, YELLOW, ORANGE, RED, GREEN, CYAN, BLUE, PURPLE, PANEL, \
    DKRED, DKGREEN, BROWN, PINK, DKBLUE, DKCYAN, LTBLUE, DKPURPLE = range(20)
FORE, AFT, PORT, STBD, DORSAL, VENTRAL, NOSEC = 0, 1, 2, 3, 4, 5, 255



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


def encode_texture(rows: list[list[int]]) -> bytes:
    h, w = len(rows), len(rows[0])
    assert 1 <= w <= MAX_TEX and 1 <= h <= MAX_TEX
    out = bytearray([FMT_TEXTURE, w, h])
    for r in rows:
        assert len(r) == w
        out += bytes(r)
    return bytes(out)


def encode_palette(rgb: list[tuple[int, int, int]]) -> bytes:
    assert 1 <= len(rgb) <= 236
    return bytes([FMT_PALETTE, len(rgb)]) + bytes(c for t in rgb for c in t)


def encode_pack(entries: list[tuple[int, bytes]]) -> bytes:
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


# --------------------------------------------------------------------------- the maker
UI_RGB = [(0, 0, 10), (255, 255, 255), (70, 74, 96), (150, 156, 176), (255, 224, 72),
          (255, 140, 24), (240, 48, 48), (72, 224, 104), (96, 208, 255), (48, 96, 220),
          (150, 72, 220), (12, 20, 48), (110, 16, 24), (24, 96, 48), (140, 96, 56),
          (230, 96, 200), (16, 36, 88), (24, 96, 128), (150, 200, 255), (60, 24, 96)]
COLORS = {"base": 0, "white": 1, "dim": 2, "grey": 3, "yellow": 4, "orange": 5, "red": 6,
          "green": 7, "cyan": 8, "blue": 9, "purple": 10, "navy": 11, "darkred": 12,
          "darkgreen": 13, "brown": 14, "pink": 15, "darkblue": 16, "darkcyan": 17,
          "lightblue": 18, "darkpurple": 19}
COLOR_NAMES = {v: k for k, v in COLORS.items()}
COLORS["gray"] = 3
SECTIONS = ("fore", "aft", "port", "starboard", "dorsal", "ventral")
ART_BASE, ART_COLORS = 20, 236
GLOW = (33, 61, 75, 89, 117, 131, 145, 173, 187, 201)     # the calculator sets these itself
WEIGHT = np.array([3, 4, 2])                              # green matters most to the eye (as the server)
MAX_PICTURE, MIN_PICTURE = 1024, 16
MAX_WORK = 12000                                          # points the simplifier starts from
MAX_FILE_FACES = 2_000_000


class Problem(Exception):
    """Something the user can put right."""


def note(text: str) -> None:
    print(f"note: {text}", file=sys.stderr)


# --------------------------------------------------------------------------- surfaces

class Surface:
    """Triangles as read: points, corner indices, and for each face an RGB
    (nan = the ship's usual colour), a fixed colour (-1 none) and a section
    (-1 = work it out)."""

    def __init__(self, v, f, rgb=None, fixed=None, sec=None):
        self.v = np.asarray(v, float).reshape(-1, 3)
        self.f = np.asarray(f, int).reshape(-1, 3)
        n = len(self.f)
        self.rgb = np.full((n, 3), np.nan) if rgb is None else np.asarray(rgb, float).reshape(-1, 3)
        self.fixed = np.full(n, -1) if fixed is None else np.asarray(fixed, int)
        self.sec = np.full(n, -1) if sec is None else np.asarray(sec, int)


def section_named(*names: str) -> int:
    for name in names:
        words = re.split(r"[^a-z]+", name.lower())
        for i, s in enumerate(SECTIONS):
            if s in words or (s == "starboard" and "stbd" in words):
                return i
    return -1


def color_for(name: str, chosen: dict[str, int]) -> int:
    return chosen.get(name.lower(), chosen.get("*", -1))


def sample_image(img: np.ndarray, uv: np.ndarray, flip: bool) -> np.ndarray:
    """Mean colour of a texture under each triangle; uv is (n, 3 corners, 2)."""
    h, w = img.shape[:2]
    bary = np.array([(1, 1, 1), (4, 1, 1), (1, 4, 1), (1, 1, 4)], float)
    bary /= bary.sum(1, keepdims=True)
    p = np.einsum("kc,ncd->nkd", bary, np.nan_to_num(uv)) % 1.0
    y = 1.0 - p[..., 1] if flip else p[..., 1]
    return img[np.clip((y * h).astype(int), 0, h - 1),
               np.clip((p[..., 0] * w).astype(int), 0, w - 1)].astype(float).mean(1)


def open_picture(src, what: str) -> Image.Image:
    try:
        im = Image.open(src)
        im.load()
        return im
    except FileNotFoundError:
        raise Problem(f"{what}: no such file") from None
    except (OSError, ValueError, SyntaxError, Image.DecompressionBombError) as e:
        raise Problem(f"{what}: not a picture I can read ({e})") from None


def beside(model: Path, name: str) -> Path:
    """A file a model names, only from the model's own folder."""
    p = (model.parent / name.replace("\\", "/")).resolve()
    if not p.is_relative_to(model.parent.resolve()):
        raise Problem(f"{model.name} names a file outside its own folder: {name}")
    return p


# --------------------------------------------------------------------------- model files

def read_mtl(model: Path, name: str, mats: dict) -> None:
    try:
        text = beside(model, name).read_text(errors="replace")
    except OSError:
        note(f"{name} is missing: the ship has no material colours")
        return
    cur = None
    for line in text.splitlines():
        key, _, rest = line.strip().partition(" ")
        rest = rest.strip()
        if key == "newmtl":
            cur = mats.setdefault(rest, {})
        elif cur is None:
            continue
        elif key == "Kd":
            try:
                cur["rgb"] = [min(1.0, max(0.0, float(x))) * 255 for x in rest.split()[:3]]
            except ValueError:
                raise Problem(f"{name}: bad colour: {line.strip()}") from None
            if len(cur["rgb"]) != 3:
                raise Problem(f"{name}: bad colour: {line.strip()}")
        elif key == "map_Kd" and rest:
            if rest.startswith("-"):
                rest = rest.split()[-1]                  # (options before the name)
            path = beside(model, rest)
            if path.exists():
                cur["map"] = np.asarray(open_picture(path, rest).convert("RGB"))
            else:
                note(f"texture {rest} is missing: using the material's plain colour")


def read_obj(path: Path, chosen: dict[str, int]) -> Surface:
    vs, vts, faces, uvs, owner = [], [], [], [], []
    mats: dict[str, dict] = {}
    mat, obj, grp = "", "", ""
    names: dict[tuple, int] = {}
    for num, line in enumerate(path.read_text(errors="replace").replace("\\\n", " ").splitlines(), 1):
        part = line.split("#", 1)[0].split()
        if not part:
            continue
        key, rest = part[0], part[1:]
        try:
            if key == "v":
                vs.append([float(x) for x in rest[:3]])
                if len(vs[-1]) != 3:
                    raise ValueError
            elif key == "vt":
                vts.append([float(rest[0]), float(rest[1]) if len(rest) > 1 else 0.0])
            elif key == "f":
                corners = []
                for c in rest:
                    ix = c.split("/")
                    v = int(ix[0])
                    v = v - 1 if v > 0 else len(vs) + v
                    t = int(ix[1]) if len(ix) > 1 and ix[1] else 0
                    t = t - 1 if t > 0 else (len(vts) + t if t else -1)
                    if not 0 <= v < len(vs) or t >= len(vts) or t < -1:
                        raise ValueError
                    corners.append((v, t))
                if len(corners) < 3:
                    raise ValueError
                who = names.setdefault((mat, obj, grp), len(names))
                for i in range(1, len(corners) - 1):
                    tri = (corners[0], corners[i], corners[i + 1])
                    faces.append([c[0] for c in tri])
                    uvs.append([vts[c[1]] if c[1] >= 0 else (math.nan, math.nan) for c in tri])
                    owner.append(who)
            elif key == "usemtl":
                mat = " ".join(rest)
            elif key == "o":
                obj = " ".join(rest)
            elif key == "g":
                grp = " ".join(rest)
            elif key == "mtllib":
                read_mtl(path, line.split(None, 1)[1].strip(), mats)
        except (ValueError, IndexError):
            raise Problem(f"{path.name}, line {num}: cannot read: {line.strip()[:60]}") from None
    s = Surface(vs, faces)
    own, uv = np.array(owner, int), np.array(uvs, float).reshape(-1, 3, 2)
    for (m, o, g), i in names.items():
        at = own == i
        d = mats.get(m, {})
        if "map" in d:
            has = at & ~np.isnan(uv).any((1, 2))
            s.rgb[at] = d.get("rgb", (200, 200, 200))
            s.rgb[has] = sample_image(d["map"], uv[has], True)
        elif "rgb" in d:
            s.rgb[at] = d["rgb"]
        s.fixed[at] = color_for(m, chosen)
        s.sec[at] = section_named(o, g, m)
    check_names(chosen, {m for m, _, _ in names})
    return s


def check_names(chosen: dict[str, int], have: set[str]) -> None:
    low = {h.lower() for h in have if h}
    for name in chosen:
        if name != "*" and name not in low:
            listed = ", ".join(sorted(h for h in have if h)) or "none"
            raise Problem(f"--color: the model has no material '{name}' (it has: {listed})")


def read_stl(path: Path, chosen: dict[str, int]) -> Surface:
    raw = path.read_bytes()
    n = struct.unpack_from("<I", raw, 80)[0] if len(raw) >= 84 else -1
    if n >= 0 and len(raw) >= 84 + 50 * n and not (raw[:5] == b"solid" and b"facet" in raw[:1000]):
        rec = np.frombuffer(raw, np.dtype([("n", "<f4", 3), ("v", "<f4", (3, 3)), ("a", "<u2")]), n, 84)
        v = rec["v"].astype(float).reshape(-1, 3)
    else:
        try:
            v = np.array([[float(x) for x in m.split()[1:4]] for m in
                          re.findall(r"^\s*vertex\s.*$", raw.decode("ascii", "replace"), re.M | re.I)], float)
        except ValueError:
            raise Problem(f"{path.name}: not a readable STL file") from None
        if v.ndim != 2 or v.shape[1] != 3 or len(v) % 3:
            raise Problem(f"{path.name}: not a readable STL file")
    check_names(chosen, set())
    s = Surface(v, np.arange(len(v)).reshape(-1, 3))
    s.fixed[:] = chosen.get("*", -1)
    return s


def read_gltf(path: Path, chosen: dict[str, int]) -> Surface:
    raw, blob = path.read_bytes(), None
    try:
        if raw[:4] == b"glTF":
            at, doc = 12, None
            while at + 8 <= len(raw):
                size, kind = struct.unpack_from("<I4s", raw, at)
                chunk = raw[at + 8:at + 8 + size]
                if kind == b"JSON":
                    doc = json.loads(chunk)
                elif kind == b"BIN\0":
                    blob = chunk
                at += 8 + size
        else:
            doc = json.loads(raw)
        if not isinstance(doc, dict):
            raise ValueError("no scene in it")
        return _gltf(path, doc, blob, chosen)
    except Problem:
        raise
    except (ValueError, KeyError, IndexError, TypeError, struct.error, RecursionError) as e:
        raise Problem(f"{path.name}: not a readable glTF file ({type(e).__name__}: {e})") from None


def _gltf(path: Path, doc: dict, blob: bytes | None, chosen: dict[str, int]) -> Surface:
    odd = {"KHR_draco_mesh_compression", "EXT_meshopt_compression"} & set(doc.get("extensionsRequired", ()))
    if odd:
        raise Problem(f"{path.name} is compressed ({', '.join(odd)}): export it without compression")

    def uri(u: str) -> bytes:
        if u.startswith("data:"):
            return base64.b64decode(u.split(",", 1)[1])
        p = beside(path, urllib.parse.unquote(u))
        if not p.exists():
            raise Problem(f"{path.name} needs {p.name}, which is missing")
        return p.read_bytes()

    buffers = [uri(b["uri"]) if "uri" in b else blob for b in doc.get("buffers", [])]
    kinds = {5120: "i1", 5121: "u1", 5122: "<i2", 5123: "<u2", 5125: "<u4", 5126: "<f4"}
    width = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}

    def view(i: int) -> tuple[bytes, dict]:
        bv = doc["bufferViews"][i]
        at = bv.get("byteOffset", 0)
        return buffers[bv["buffer"]][at:at + bv["byteLength"]], bv

    def accessor(i: int) -> np.ndarray:
        a = doc["accessors"][i]
        if "sparse" in a or "bufferView" not in a:
            raise Problem(f"{path.name} uses sparse data: export it again without shape keys")
        data, bv = view(a["bufferView"])
        t, w, n = np.dtype(kinds[a["componentType"]]), width[a["type"]], a["count"]
        step = bv.get("byteStride") or t.itemsize * w
        out = np.ndarray((n, w), t, data, a.get("byteOffset", 0), (step, t.itemsize))
        if a.get("normalized") and t.kind != "f":
            return np.maximum(out / np.iinfo(t).max, -1.0)
        return out.astype(float if t.kind == "f" else int)

    textures: dict[int, np.ndarray] = {}

    def picture(tex: int) -> np.ndarray | None:
        src = doc["textures"][tex].get("source")
        if src is None:
            return None
        if src not in textures:
            im = doc["images"][src]
            data = view(im["bufferView"])[0] if "bufferView" in im else uri(im["uri"])
            textures[src] = np.asarray(open_picture(io.BytesIO(data), "texture").convert("RGB"))
        return textures[src]

    def srgb(x: float) -> float:
        x = min(1.0, max(0.0, x))
        return 255 * (12.92 * x if x <= 0.0031308 else 1.055 * x ** (1 / 2.4) - 0.055)

    parts: list[Surface] = []
    names: set[str] = set()

    def primitive(p: dict, m: np.ndarray, label: str) -> None:
        if p.get("mode", 4) != 4 or "POSITION" not in p["attributes"]:
            return
        v = accessor(p["attributes"]["POSITION"])
        f = accessor(p["indices"]).reshape(-1) if "indices" in p else np.arange(len(v))
        f = f[:len(f) // 3 * 3].reshape(-1, 3)
        if len(f) and not 0 <= f.min() <= f.max() < len(v):
            raise ValueError("a face names a missing point")
        s = Surface(v @ m[:3, :3].T + m[:3, 3], f)
        mat = doc["materials"][p["material"]] if "material" in p else {}
        name = mat.get("name", "")
        names.add(name)
        pbr = mat.get("pbrMetallicRoughness", {})
        if mat:
            s.rgb[:] = [srgb(c) for c in pbr.get("baseColorFactor", (1, 1, 1, 1))[:3]]
        tex = pbr.get("baseColorTexture")
        key = f"TEXCOORD_{tex.get('texCoord', 0)}" if tex else ""
        if tex and key in p["attributes"] and (img := picture(tex["index"])) is not None:
            s.rgb = sample_image(img, accessor(p["attributes"][key]).astype(float)[f], False) * s.rgb / 255
        s.fixed[:] = color_for(name, chosen)
        s.sec[:] = section_named(label, name)
        parts.append(s)

    def node(i: int, m: np.ndarray, depth: int) -> None:
        if depth > 100:
            raise ValueError("nodes nested too deeply")
        n = doc["nodes"][i]
        if "matrix" in n:
            m = m @ np.array(n["matrix"], float).reshape(4, 4).T
        else:
            x, y, z, w = n.get("rotation", (0, 0, 0, 1))
            t = np.eye(4)
            t[:3, :3] = np.array([
                [1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]) * n.get("scale", (1, 1, 1))
            t[:3, 3] = n.get("translation", (0, 0, 0))
            m = m @ t
        if "mesh" in n:
            mesh = doc["meshes"][n["mesh"]]
            for p in mesh["primitives"]:
                primitive(p, m, f"{n.get('name', '')} {mesh.get('name', '')}")
        for c in n.get("children", ()):
            node(c, m, depth + 1)

    scenes = doc.get("scenes")
    roots = scenes[doc.get("scene", 0)].get("nodes", []) if scenes else range(len(doc.get("nodes", [])))
    for r in roots:
        node(r, np.eye(4), 0)
    check_names(chosen, names)
    if not parts:
        return Surface([], [])
    base, fs = 0, []
    for s in parts:
        fs.append(s.f + base)
        base += len(s.v)
    return Surface(np.concatenate([s.v for s in parts]), np.concatenate(fs),
                   *(np.concatenate([getattr(s, k) for s in parts]) for k in ("rgb", "fixed", "sec")))


# file type: reader, up, forward
READERS = {".obj": (read_obj, "+y", "-z"), ".stl": (read_stl, "+z", "+y"),
           ".glb": (read_gltf, "+y", "+z"), ".gltf": (read_gltf, "+y", "+z")}


def axis(name: str) -> np.ndarray:
    v = np.zeros(3)
    v["xyz".index(name[-1])] = -1.0 if name[0] == "-" else 1.0
    return v


def axis_arg(text: str) -> str:
    t = text.lower()
    if not re.fullmatch(r"[+-]?[xyz]", t):
        raise argparse.ArgumentTypeError(f"'{text}' is not an axis (+x, -x, +y, -y, +z or -z)")
    return t if len(t) == 2 else "+" + t


def read_model(path: Path, up: str | None, forward: str | None, chosen: dict[str, int]) -> Surface:
    kind = READERS.get(path.suffix.lower())
    if kind is None:
        raise Problem(f"{path.name}: I read {', '.join(READERS)} models. "
                      "For pictures use --top, --side and --front, or --flat")
    if not path.is_file():
        raise Problem(f"{path}: no such file")
    reader, def_up, def_fwd = kind
    s = reader(path, chosen)
    if not len(s.f):
        raise Problem(f"{path.name} has no faces in it")
    if len(s.f) > MAX_FILE_FACES:
        raise Problem(f"{path.name} has {len(s.f):,} triangles: reduce it below {MAX_FILE_FACES:,} first")
    if not np.isfinite(s.v).all():
        raise Problem(f"{path.name} has points that are not numbers")
    used = s.v[np.unique(s.f)]
    size = np.ptp(used, axis=0)
    if up is None:
        up = def_up
        if forward is not None and forward[-1] == up[-1]:
            up = "+z" if up[-1] == "y" else "+y"
    if forward is None:
        flat = [a for a in "xyz" if a != up[-1]]
        forward = def_fwd if def_fwd[-1] in flat else "+" + flat[0]
        long = max(flat, key=lambda a: size["xyz".index(a)])
        if size["xyz".index(long)] > 1.05 * size["xyz".index(forward[-1])]:
            forward = "+" + long
            note(f"the ship is longest along {long}, so its nose is taken to point to {forward}: "
                 f"if it flies backwards, use --forward=-{long}")
    if forward[-1] == up[-1]:
        raise Problem("--forward and --up cannot be along the same axis")
    f, u = axis(forward), axis(up)
    s.v = s.v @ np.array([f, np.cross(f, u), u]).T
    return s


# --------------------------------------------------------------------------- views -> surface

def cut_out(path: Path) -> tuple[np.ndarray, np.ndarray]:
    """A picture's ship: (rgb, inside), cropped to it."""
    im = open_picture(path, str(path))
    if min(im.size) < MIN_PICTURE or max(im.size) > MAX_PICTURE:
        raise Problem(f"{path.name} is {im.width} x {im.height}: each side must be "
                      f"{MIN_PICTURE} to {MAX_PICTURE} pixels")
    px = np.asarray(im.convert("RGBA")).astype(int)
    inside = px[..., 3] >= 128
    if inside.all():                                     # no transparency: the corners' colour
        corners = px[[0, 0, -1, -1], [0, -1, 0, -1], :3]
        if np.abs(corners - corners[0]).max() > 24:
            raise Problem(f"{path.name} needs a transparent background, or one plain colour behind the ship")
        inside = np.abs(px[..., :3] - corners[0]).max(-1) > 24
    if inside.sum() < 16:
        raise Problem(f"{path.name}: I see no ship in it")
    ys, xs = np.nonzero(inside)
    box = np.s_[ys.min():ys.max() + 1, xs.min():xs.max() + 1]
    return px[box][..., :3], inside[box]


def shrink(inside: np.ndarray, w: int, h: int) -> np.ndarray:
    """The outline at w x h; a cell with a third of it filled counts."""
    im = Image.fromarray(inside.astype(np.uint8) * 255).resize((w, h), Image.Resampling.BOX)
    return np.asarray(im) >= 85


def from_views(views: dict[str, Path], nose: str) -> Surface:
    pics = {}
    for k, path in views.items():
        rgb, ins = cut_out(path)
        if k in ("top", "bottom") and nose == "up":
            rgb, ins = np.rot90(rgb, -1), np.rot90(ins, -1)
        elif k in ("top", "bottom") and nose == "left":
            rgb, ins = np.rot90(rgb, 2), np.rot90(ins, 2)
        elif k == "side" and nose == "left":
            rgb, ins = rgb[:, ::-1], ins[:, ::-1]
        pics[k] = rgb, ins
    # sizes with the length as 1
    wide = pics["top"][1].shape[0] / pics["top"][1].shape[1]
    tall = pics["side"][1].shape[0] / pics["side"][1].shape[1]
    for k, (a, b, want) in {"front": ("wide", "high", wide / tall), "back": ("wide", "high", wide / tall),
                            "bottom": ("long", "wide", 1 / wide)}.items():
        if k in pics:
            h, w = pics[k][1].shape
            if not 0.8 < (w / h) / want < 1.25:
                note(f"the --{k} picture's ship is {w / h:.2f} times as {a} as it is {b}, but the other "
                     f"views make it {want:.2f}: it is stretched to fit")
    grid = 56 / max(1.0, wide, tall)
    nx, ny, nz = (max(3, round(grid * k)) for k in (1.0, wide, tall))
    top = shrink(pics["top"][1], nx, ny)                 # rows: port to starboard
    side = shrink(pics["side"][1], nx, nz)[::-1]         # rows: bottom to top
    solid = top.T[:, :, None] & side.T[:, None, :]
    if "front" in pics or "back" in pics:
        k = "front" if "front" in pics else "back"
        end = shrink(pics[k][1], ny, nz)[::-1]
        if k == "front":
            end = end[:, ::-1]                           # (seen from ahead: starboard is on the left)
        solid = solid & end.T[None]
    if not solid.any():
        raise Problem("the views do not fit together: check which way each one points (see --nose)")
    v, f = net(solid)
    v = (v - 0.5) / (nx, ny, nz)                         # 0..1 along each axis
    p = v[f]
    size = np.array([1.0, wide, tall])
    q = p * size
    n = np.cross(q[:, 1] - q[:, 0], q[:, 2] - q[:, 0])
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    x, y, z = np.clip(p.mean(1), 0, 1).T
    s = Surface(v * size, f)

    def paint(at, k, u, w) -> None:                      # u across, w down, 0..1
        rgb, ins = pics[k]
        h, wd = ins.shape
        ys, xs = np.nonzero(ins)
        for i in np.nonzero(at)[0]:
            px, py = min(wd - 1, int(u[i] * wd)), min(h - 1, int(w[i] * h))
            if not ins[py, px]:                          # just off the edge: the nearest of the ship
                j = np.argmin((xs - px) ** 2 + (ys - py) ** 2)
                px, py = xs[j], ys[j]
            s.rgb[i] = rgb[py, px]

    ax = np.argmax(np.abs(n) * (0.8, 1.0, 1.05), axis=1)
    ends_ok = np.full(len(f), True)
    front, back = (ax == 0) & (n[:, 0] > 0), (ax == 0) & (n[:, 0] <= 0)
    if "front" in pics:
        paint(front, "front", 1 - y, 1 - z)
        ends_ok &= ~front
    if "back" in pics:
        paint(back, "back", y, 1 - z)
        ends_ok &= ~back
    # an end without its own picture: a fin's edge is in the side view, a wing's in the top view
    i, j, k = np.clip((p.mean(1) * (nx, ny, nz) - 0.6 * n).astype(int), 0, (nx - 1, ny - 1, nz - 1)).T
    level = solid[i, :, k].sum(1) * wide / ny >= solid[i, j].sum(1) * tall / nz
    vert = ((ax == 2) | ((ax == 0) & level)) & ends_ok
    low = vert & (n[:, 2] < 0) & ("bottom" in pics)
    if "bottom" in pics:
        paint(low, "bottom", x, 1 - y)                   # (from below, nose right: starboard is up)
    paint(vert & ~low, "top", x, y)
    paint(((ax == 1) | ((ax == 0) & ~level)) & ends_ok, "side", x, 1 - z)
    return s


def net(solid: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """The surface around the filled cells ("surface nets"): a point in each
    cube of eight cells that is part full, faces between them."""
    g = np.pad(solid, 1).astype(float)
    corner = [(i, j, k) for i in (0, 1) for j in (0, 1) for k in (0, 1)]
    nx, ny, nz = (n - 1 for n in g.shape)
    val = np.stack([g[i:i + nx, j:j + ny, k:k + nz] for i, j, k in corner], -1)
    part = (val.sum(-1) > 0) & (val.sum(-1) < 8)
    tot, cnt = np.zeros((nx, ny, nz, 3)), np.zeros((nx, ny, nz))
    for a, ca in enumerate(corner):
        for b, cb in enumerate(corner):
            if b > a and sum(abs(p - q) for p, q in zip(ca, cb)) == 1:
                cross = val[..., a] != val[..., b]
                cnt += cross
                tot += cross[..., None] * (np.array(ca) + np.array(cb)) / 2.0
    ids = np.full((nx, ny, nz), -1)
    ids[part] = np.arange(part.sum())
    at = np.argwhere(part)
    v = at + tot[part] / cnt[part][:, None]
    faces = []
    for ax in range(3):
        o1, o2 = (ax + 1) % 3, (ax + 2) % 3
        lo = g.take(range(g.shape[ax] - 1), ax)
        hi = g.take(range(1, g.shape[ax]), ax)
        for c in np.argwhere(lo != hi):
            def cell(d1, d2):
                p = c.copy()
                p[o1] -= d1
                p[o2] -= d2
                return ids[tuple(p)]
            q = [cell(1, 1), cell(0, 1), cell(0, 0), cell(1, 0)]
            if lo[tuple(c)] < hi[tuple(c)]:              # (the solid is ahead: the face looks back)
                q.reverse()
            faces += [(q[0], q[1], q[2]), (q[0], q[2], q[3])]
    f = np.array(faces)
    # take the stair steps out (Taubin: smooths without shrinking)
    e = np.unique(np.sort(np.concatenate([f[:, [0, 1]], f[:, [1, 2]], f[:, [2, 0]]]), 1), axis=0)
    deg = np.bincount(e.ravel(), minlength=len(v))[:, None]
    for _ in range(4):
        for k in (0.5, -0.53):
            m = np.zeros_like(v)
            np.add.at(m, e[:, 0], v[e[:, 1]])
            np.add.at(m, e[:, 1], v[e[:, 0]])
            v = v + k * (m / deg - v)
    return v, f


# --------------------------------------------------------------------------- simplifying

def weld(v: np.ndarray, f: np.ndarray, step: float) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Points within a grid step become one: (points, faces, kept faces' numbers)."""
    key = np.round(v / step).astype(np.int64)
    _, inv = np.unique(key, axis=0, return_inverse=True)
    inv = inv.reshape(-1)
    n = np.bincount(inv)
    out = np.stack([np.bincount(inv, v[:, i]) / n for i in range(3)], 1)
    g = inv[f]
    ok = (g[:, 0] != g[:, 1]) & (g[:, 1] != g[:, 2]) & (g[:, 2] != g[:, 0])
    kept = np.nonzero(ok)[0]
    if len(kept):                                        # the same triangle twice: once
        _, one = np.unique(np.sort(g[kept], 1), axis=0, return_index=True)
        kept = kept[np.sort(one)]
    g = g[kept]
    used, g2 = np.unique(g, return_inverse=True)
    return out[used], g2.reshape(-1, 3), kept


def parts_of(f: np.ndarray, n: int) -> np.ndarray:
    """Which connected part each face is in."""
    up = list(range(n))

    def root(i):
        while up[i] != i:
            up[i] = up[up[i]]
            i = up[i]
        return i
    for a, b, c in f.tolist():
        ra = root(a)
        up[root(b)] = ra
        up[root(c)] = ra
    return np.unique([root(a) for a in f[:, 0].tolist()], return_inverse=True)[1]


def areas(v, f) -> np.ndarray:
    p = v[f]
    return np.linalg.norm(np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0]), axis=1) / 2


def cut_half(v: np.ndarray, f: np.ndarray, eps: float) -> tuple[np.ndarray, np.ndarray]:
    """The starboard half (right >= 0), cut along the middle."""
    v = v.copy()
    v[np.abs(v[:, 1]) < eps, 1] = 0.0
    pts, new, faces = v.tolist(), {}, []

    def cross(a, b):
        k = (min(a, b), max(a, b))
        if k not in new:
            pa, pb = pts[k[0]], pts[k[1]]
            t = pa[1] / (pa[1] - pb[1])
            new[k] = len(pts)
            pts.append([pa[0] + t * (pb[0] - pa[0]), 0.0, pa[2] + t * (pb[2] - pa[2])])
        return new[k]
    for tri in f.tolist():
        r = [pts[i][1] for i in tri]
        if max(r) <= 0:
            continue
        poly = []
        for i in range(3):
            a, b = tri[i], tri[(i + 1) % 3]
            if r[i] >= 0:
                poly.append(a)
            if r[i] * r[(i + 1) % 3] < 0:
                poly.append(cross(a, b))
        faces += [(poly[0], poly[i], poly[i + 1]) for i in range(1, len(poly) - 1)]
    f = np.array(faces, int).reshape(-1, 3)
    used, g = np.unique(f, return_inverse=True)
    return np.array(pts)[used], g.reshape(-1, 3)


def simplify(v: np.ndarray, f: np.ndarray, max_v: int, max_f: int, half: bool) -> tuple[np.ndarray, np.ndarray]:
    """Edge collapse by quadric error (Garland and Heckbert). With `half`,
    points at right = 0 stay there and the limits count the mirrored whole."""
    pos = [tuple(p) for p in v.tolist()]
    tris = {i: t for i, t in enumerate(map(tuple, f.tolist()))}
    at = defaultdict(set)                                # point -> its faces
    for i, t in tris.items():
        for p in t:
            at[p].add(i)
    mid = {i for i, p in enumerate(pos) if half and p[1] == 0.0}
    quad = [[0.0] * 10 for _ in pos]

    def plane(p, n, w, to):
        d = -(n[0] * p[0] + n[1] * p[1] + n[2] * p[2])
        a, b, c = n
        q = (a * a, a * b, a * c, a * d, b * b, b * c, b * d, c * c, c * d, d * d)
        for i in to:
            quad[i] = [x + w * y for x, y in zip(quad[i], q)]

    def normal(a, b, c):
        ux, uy, uz = b[0] - a[0], b[1] - a[1], b[2] - a[2]
        wx, wy, wz = c[0] - a[0], c[1] - a[1], c[2] - a[2]
        return uy * wz - uz * wy, uz * wx - ux * wz, ux * wy - uy * wx

    sides = defaultdict(list)
    for i, (a, b, c) in tris.items():
        n = normal(pos[a], pos[b], pos[c])
        ln = math.sqrt(sum(x * x for x in n))
        if ln > 0:
            plane(pos[a], tuple(x / ln for x in n), ln / 6, (a, b, c))
        for p, q in ((a, b), (b, c), (c, a)):
            sides[min(p, q), max(p, q)].append((i, n))
    for (p, q), fs in sides.items():                     # rims hold their shape
        if len(fs) == 1 and not (p in mid and q in mid):
            e = tuple(y - x for x, y in zip(pos[p], pos[q]))
            n = normal((0, 0, 0), e, fs[0][1])
            ln = math.sqrt(sum(x * x for x in n))
            if ln > 0:
                plane(pos[p], tuple(x / ln for x in n), 2 * sum(x * x for x in e), (p, q))

    def err(q, p):
        x, y, z = p
        return (q[0] * x * x + 2 * q[1] * x * y + 2 * q[2] * x * z + 2 * q[3] * x + q[4] * y * y
                + 2 * q[5] * y * z + 2 * q[6] * y + q[7] * z * z + 2 * q[8] * z + q[9])

    def best(a, b):
        q = [x + y for x, y in zip(quad[a], quad[b])]
        pa, pb = pos[a], pos[b]
        opts = [pa, pb, tuple((x + y) / 2 for x, y in zip(pa, pb))]
        q0, q1, q2, q3, q4, q5, q6, q7, q8, _ = q
        c0, c1, c2 = q4 * q7 - q5 * q5, q2 * q5 - q1 * q7, q1 * q5 - q2 * q4
        det = q0 * c0 + q1 * c1 + q2 * c2
        if abs(det) > 1e-9 * (q0 + q4 + q7) ** 3:
            p = (-(q3 * c0 + q6 * c1 + q8 * c2) / det,
                 -(q3 * c1 + q6 * (q0 * q7 - q2 * q2) + q8 * (q1 * q2 - q0 * q5)) / det,
                 -(q3 * c2 + q6 * (q1 * q2 - q0 * q5) + q8 * (q0 * q4 - q1 * q1)) / det)
            reach = sum((x - y) ** 2 for x, y in zip(pa, pb))
            if sum((x - y) ** 2 for x, y in zip(p, opts[2])) <= 4 * reach:
                opts.append(p)
        if a in mid or b in mid:
            opts = [(p[0], 0.0, p[2]) for p in opts]
        elif half:
            opts = [p for p in opts if p[1] >= 0]
        gap = sum((x - y) ** 2 for x, y in zip(pa, pb))
        cost, p = min((err(q, p), p) for p in opts)
        return max(cost, 0.0) + 1e-9 * gap, p

    stamp = [0] * len(pos)
    heap = []

    def push(a, b):
        cost, p = best(a, b)
        heapq.heappush(heap, (cost, a, b, stamp[a], stamp[b], p))

    def near(a):
        return {p for i in at[a] for p in tris[i]} - {a}

    alive = {p for t in tris.values() for p in t}

    def fits():
        if half:
            on = len(alive & mid)
            return 2 * (len(alive) - on) + on <= max_v and 2 * len(tris) <= max_f
        return len(alive) <= max_v and len(tris) <= max_f

    def remove(i):
        for p in tris.pop(i):
            at[p].discard(i)
            if not at[p]:
                alive.discard(p)

    def bad(a, b, p, strict):
        both = at[a] & at[b]
        if strict:
            if len(near(a) & near(b)) != len(both):
                return True                              # would pinch the surface
        for x, other in ((a, b), (b, a)):
            for i in at[x] - both:
                t = tris[i]
                n0 = normal(*(pos[k] for k in t))
                n1 = normal(*(p if k == x else pos[k] for k in t))
                dot = sum(m * n for m, n in zip(n0, n1))
                size = math.sqrt(sum(m * m for m in n0) * sum(m * m for m in n1))
                if dot < (0.2 if strict else 0.0) * size or size == 0.0:
                    return True                          # would fold a face over
        return False

    for strict in (True, False):
        heap.clear()
        for a, b in {(min(p, q), max(p, q)) for t in tris.values()
                     for p, q in ((t[0], t[1]), (t[1], t[2]), (t[2], t[0]))}:
            push(a, b)
        while heap and not fits():
            _, a, b, sa, sb, p = heapq.heappop(heap)
            if a not in alive or b not in alive or stamp[a] != sa or stamp[b] != sb or bad(a, b, p, strict):
                continue
            for i in list(at[a] & at[b]):
                remove(i)
            for i in list(at[b]):
                tris[i] = tuple(a if k == b else k for k in tris[i])
                at[a].add(i)
            at[b].clear()
            alive.discard(b)
            if b in mid:
                mid.add(a)
            pos[a] = p
            quad[a] = [x + y for x, y in zip(quad[a], quad[b])]
            stamp[a] += 1
            if at[a]:
                alive.add(a)
                for n in near(a):
                    push(a, n)
        if fits():
            break
    while not fits():                                    # nothing left to merge: the smallest part goes
        ids = list(tris)
        f = np.array([tris[i] for i in ids])
        part = parts_of(f, len(pos))
        size = np.bincount(part, areas(np.array(pos), f))
        if len(size) < 2:
            raise Problem("this shape cannot be simplified enough: reduce it to 96 triangles in your 3D program")
        for i, p in zip(ids, part):
            if p == np.argmin(size):
                remove(i)
    used = sorted(alive)
    num = {p: i for i, p in enumerate(used)}
    return (np.array([pos[p] for p in used], float),
            np.array([[num[p] for p in t] for t in tris.values()], int).reshape(-1, 3))


def drop_details(v: np.ndarray, f: np.ndarray, max_f: int) -> tuple[np.ndarray, int]:
    """Leave out parts too small to see, and all but the biggest few."""
    part = parts_of(f, len(v))
    n = part.max() + 1
    lo, hi = np.full((n, 3), np.inf), np.full((n, 3), -np.inf)
    for i in range(3):
        np.minimum.at(lo, part, v[f[:, i]])
        np.maximum.at(hi, part, v[f[:, i]])
    size = np.linalg.norm(hi - lo, axis=1)
    whole = np.linalg.norm(v.max(0) - v.min(0))
    area = np.bincount(part, areas(v, f))
    order = np.argsort(-np.round(area / area.max(), 3), kind="stable")
    keep = [p for p in order if size[p] > 0.07 * whole][:max(2, max_f // 10)] or [order[0]]
    return np.isin(part, keep), n - len(keep)


def orient(v: np.ndarray, f: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Faces turned to look outward, and which must be seen from both sides
    (those of parts that are not closed)."""
    f = f.copy()
    edges = defaultdict(list)
    for i, t in enumerate(f.tolist()):
        for k in range(3):
            edges[frozenset((t[k], t[(k + 1) % 3]))].append(i)
    both = np.zeros(len(f), bool)
    seen = np.zeros(len(f), bool)
    for start in range(len(f)):
        if seen[start]:
            continue
        seen[start] = True
        group, todo, closed = [], [start], True
        while todo:
            i = todo.pop()
            group.append(i)
            t = f[i].tolist()
            for k in range(3):
                a, b = t[k], t[(k + 1) % 3]
                fs = edges[frozenset((a, b))]
                if len(fs) != 2:
                    closed = False
                    continue
                j = fs[0] if fs[1] == i else fs[1]
                u = f[j].tolist()
                same = any(u[m] == a and u[(m + 1) % 3] == b for m in range(3))
                if not seen[j]:
                    seen[j] = True
                    if same:
                        f[j] = f[j][::-1]
                    todo.append(j)
                elif same:
                    closed = False                       # (a one-sided surface)
        p = v[f[group]]
        vol = np.einsum("ij,ij->i", p[:, 0], np.cross(p[:, 1], p[:, 2])).sum()
        if closed and vol < 0:
            f[group] = f[group][:, ::-1]
        both[group] = not closed or vol == 0
    return f, both


# --------------------------------------------------------------------------- the ship

def nearest_ui(rgb: np.ndarray) -> np.ndarray:
    """RGB -> the nearest of the fixed colours (0 means "usual", so not it)."""
    d = ((rgb[:, None] - np.array(UI_RGB)[None, 1:]) ** 2 * WEIGHT).sum(-1)
    return d.argmin(1) + 1


def scatter(v, f, count, rng):
    """Points spread evenly over the faces: (points, their faces)."""
    a = areas(v, f)
    face = rng.choice(len(f), count, p=a / a.sum())
    r1, r2 = np.sqrt(rng.random(count)), rng.random(count)
    w = np.stack([1 - r1, r1 * (1 - r2), r1 * r2], 1)
    return np.einsum("nk,nkd->nd", w, v[f[face]]), face


def closest(p, q, extra=None) -> np.ndarray:
    out = np.empty(len(p), int)
    for i in range(0, len(p), 256):
        d = ((p[i:i + 256, None] - q[None]) ** 2).sum(-1)
        if extra is not None:
            d = d + extra(slice(i, i + 256))
        out[i:i + 256] = d.argmin(1)
    return out


def is_symmetric(v, f, rng) -> bool:
    p, _ = scatter(v, f, 4000, rng)
    q = p[:600] * (1, -1, 1)
    d = np.linalg.norm(q - p[closest(q, p)], axis=1)
    own = p[:600]
    base = np.linalg.norm(own - p[600:][closest(own, p[600:])], axis=1)
    return bool(np.percentile(d, 95) < 1.6 * np.percentile(base, 95) + 0.004 * np.ptp(v[:, 0]))


def sections(v, f) -> np.ndarray:
    """Which ship section each face is on, from where it is and looks."""
    lo, hi = v.min(0), v.max(0)
    p = v[f]
    c = (p.mean(1) - (lo + hi) / 2) / np.maximum((hi - lo) / 2, 1e-9)
    n = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    out = np.where(c[:, 1] >= 0, STBD, PORT)
    level = (np.abs(n[:, 2]) > 0.6) & (np.abs(c[:, 1]) < 0.4)
    out[level] = np.where(n[level, 2] > 0, DORSAL, VENTRAL)
    out[c[:, 0] > 0.45] = FORE
    out[(c[:, 0] < -0.8) | ((n[:, 0] < -0.8) & (c[:, 0] < 0))] = AFT
    return out


def build_mesh(s: Surface, points: int, faces: int, symmetry: str) -> tuple[Mesh, str]:
    rng = np.random.default_rng(1)
    span = np.ptp(s.v[np.unique(s.f)], axis=0).max()
    if not span > 0:
        raise Problem("the model has no size")
    v, f, kept = weld(s.v, s.f, span * 1e-6)
    if not len(f) or areas(v, f).sum() <= 0:
        raise Problem("the model has no faces with any size")
    v = v - (v.min(0) + v.max(0)) / 2
    src = Surface(v, f, s.rgb[kept], s.fixed[kept], s.sec[kept])
    read = f"{len(f):,} triangles, {len(v):,} points"
    made, half = "kept as it is", False
    if len(v) > points or len(f) > faces:
        half = symmetry == "on" or (symmetry == "auto" and is_symmetric(v, f, rng))
        keep, lost = drop_details(v, f, faces)
        used, f = np.unique(f[keep], return_inverse=True)
        v, f = v[used], f.reshape(-1, 3)
        step = span / 400
        while len(v) > MAX_WORK:
            v, f, _ = weld(v, f, step)
            step *= 1.25
        f, _ = orient(v, f)
        if half:
            v, f = cut_half(v, f, span * 1e-3)
            if not len(f):
                raise Problem("no half to mirror: try --symmetry off")
        v, f = simplify(v, f, points, faces, half)
        if half:
            m, off = v * (1, -1, 1), len(v)
            v, f = np.concatenate([v, m]), np.concatenate([f, f[:, ::-1] + off])
            on = np.nonzero(v[:off, 1] == 0)[0]
            f[np.isin(f, on + off)] -= off               # the middle is shared
        made = "simplified" + (", both halves alike" if half else "")
        if lost:
            made += f", {lost} small parts left out"
    # whole numbers, -127..127
    c = (v[np.unique(f)].min(0) + v[np.unique(f)].max(0)) / 2
    k = 127 / np.abs(v[np.unique(f)] - c).max()
    q, f, _ = weld(np.rint((v - c) * k), f, 1.0)
    q = np.rint(q)
    ok = areas(q, f) > 0
    f = f[ok]
    if not len(f):
        raise Problem("nothing is left of the ship at the game's size")
    f, both = orient(q, f)
    real = q / k + c

    # colour and section: what the original had there
    pts, face = scatter(src.v, src.f, 24000, rng)
    pal = np.where(np.isnan(src.rgb[:, 0]), 0, nearest_ui(np.nan_to_num(src.rgb)))
    pal = np.where(src.fixed >= 0, src.fixed, pal)[face]
    sec = src.sec[face]

    def unit(vv, ff):
        p = vv[ff]
        n = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
        return n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    turned, _ = orient(src.v, src.f) if len(src.f) < 60000 else (src.f, None)
    sn, dn = unit(src.v, turned)[face], unit(real, f)
    w = rng.dirichlet((1, 1, 1), 16)
    probe = np.einsum("kc,ncd->nkd", w, real[f]).reshape(-1, 3)
    pn = np.repeat(dn, 16, 0)
    far = (0.12 * span) ** 2

    def under(p, n):
        return closest(p, pts, lambda i: far * (1 - (n[i] @ sn.T))).reshape(-1, 16)
    hit = under(probe, pn)
    # (halves alike: both sides vote on a colour, a face's own side first)
    votes = np.hstack([hit, under(probe * (1, -1, 1), pn * (1, -1, 1))]) if half else hit
    colors = [Counter(pal[h].tolist()).most_common(1)[0][0] for h in votes]
    named = np.array([Counter(sec[h].tolist()).most_common(1)[0][0] for h in hit])
    secs = np.where(named >= 0, named, sections(real, f))

    # The server lights the engines at the first two points at the back.
    used = np.unique(f)
    reach = np.linalg.norm(q[used], axis=1).max()
    back = [i for i in used if q[i, 0] <= q[used, 0].min() + 0.05 * reach]
    first = list(dict.fromkeys((max(back, key=lambda i: q[i, 1]), min(back, key=lambda i: q[i, 1]))))
    order = first + [i for i in used if i not in first]
    num = {p: i for i, p in enumerate(order)}
    mesh = Mesh()
    mesh.verts = [tuple(int(x) for x in q[i]) for i in order]
    mesh.faces = [(*(num[p] for p in t), int(sc), int(cl) | (TWO_SIDED if b else 0))
                  for t, sc, cl, b in zip(f.tolist(), secs, colors, both)]
    return mesh, (f"{read} -> {len(mesh.faces)} triangles, {len(mesh.verts)} points "
                  f"({made}); colours: {', '.join(COLOR_NAMES[c] for c in sorted(set(colors)))}")


# --------------------------------------------------------------------------- palette, flat picture

def default_art() -> list[tuple[int, int, int]]:
    """The server's own art palette (expance_server/defaults.py)."""
    out = []
    for hue, sat in ((0, .70), (16, .80), (30, .85), (44, .85), (56, .80), (85, .55), (125, .50), (160, .55),
                     (186, .60), (204, .65), (222, .60), (248, .55), (275, .50), (310, .50), (30, .25), (215, .18)):
        for i in range(14):
            t = i / 13
            r, g, b = colorsys.hls_to_rgb(hue / 360, 0.05 + 0.88 * t, sat * (1 - 0.55 * abs(2 * t - 1) ** 2))
            out.append((round(r * 255), round(g * 255), round(b * 255)))
    return out + [(round(8 + 247 * i / 11),) * 3 for i in range(12)]


def read_palette(path: Path) -> list[tuple[int, int, int]]:
    if not path.is_file():
        raise Problem(f"{path}: no such file")
    kind = path.suffix.lower()
    if kind == ".act":
        raw = path.read_bytes()
        if len(raw) not in (768, 772):
            raise Problem(f"{path.name}: not a Photoshop colour table")
        n = (struct.unpack(">H", raw[768:770])[0] if len(raw) == 772 else 0) or 256
        out = [tuple(raw[3 * i:3 * i + 3]) for i in range(min(n, 256))]
    elif kind in (".gpl", ".pal", ".hex", ".txt"):
        out = []
        try:
            lines = [ln.strip() for ln in path.read_bytes().decode("utf-8-sig").splitlines()]
        except UnicodeDecodeError:
            raise Problem(f"{path.name}: not a text palette (JASC .pal files start with JASC-PAL)") from None
        if kind == ".pal":
            if lines[:1] != ["JASC-PAL"]:
                raise Problem(f"{path.name}: only JASC .pal files (they start with JASC-PAL)")
            lines = lines[3:]
        for num, ln in enumerate(lines, 4 if kind == ".pal" else 1):
            if not ln or (kind == ".gpl" and re.match(r"GIMP|Name:|Columns:|#", ln)) or ln.startswith((";", "//")):
                continue
            if m := re.match(r"(\d+)[\s,]+(\d+)[\s,]+(\d+)(\D|$)", ln):
                c = tuple(int(x) for x in m.groups()[:3])
            elif m := re.fullmatch(r"(?:#|0x)?([0-9a-fA-F]{6})", ln):
                c = tuple(bytes.fromhex(m[1]))
            else:
                c = (999,)
            if max(c) > 255:
                raise Problem(f"{path.name}, line {num}: not a colour: {ln[:40]}")
            out.append(c)
    else:
        im = np.asarray(open_picture(path, path.name).convert("RGBA")).reshape(-1, 4)
        im = im[im[:, 3] >= 128][:, :3]
        u, first = np.unique(im, axis=0, return_index=True)
        if len(u) > ART_COLORS:
            raise Problem(f"{path.name} has {len(u):,} different colours: at most {ART_COLORS}. "
                          "Use a small swatch picture without smooth edges")
        out = [tuple(int(x) for x in im[i]) for i in np.sort(first)]
    if not out:
        raise Problem(f"{path.name}: no colours in it")
    if len(out) > ART_COLORS:
        note(f"{path.name} has {len(out)} colours: only the first {ART_COLORS} are used")
        out = out[:ART_COLORS]
    if len(out) < 32:
        note(f"{len(out)} colours are few: they replace the game's first {len(out)}, the rest stay")
    return out


def full_palette(own: list | None) -> np.ndarray:
    art = default_art()
    art[:len(own or [])] = own or []
    return np.array(UI_RGB + art)


def flat_picture(path: Path, own: list | None) -> list[list[int]]:
    im = open_picture(path, str(path)).convert("RGBA")
    box = im.getchannel("A").point(lambda a: 255 if a >= 128 else 0).getbbox()
    if box is None:
        raise Problem(f"{path.name} is all transparent")
    im = im.crop(box)
    if max(im.size) > MAX_TEX:
        was = im.size
        k = MAX_TEX / max(was)
        im = im.convert("RGBa").resize([max(1, round(x * k)) for x in was], Image.Resampling.BOX).convert("RGBA")
        note(f"{path.name} shrunk from {was[0]} x {was[1]} to {im.width} x {im.height}")
    px = np.asarray(im).astype(int)
    if (px[..., 3] >= 128).all():
        note(f"{path.name} has no transparent background: it shows as a rectangle")
    pal = full_palette(own)
    d = ((px[:, :, None, :3] - pal[None, None]) ** 2 * WEIGHT).sum(-1)
    d[..., [CLEAR, *GLOW]] = 1 << 30                       # not real colours of the pack's
    idx = d.argmin(-1)
    idx[px[..., 3] < 128] = CLEAR
    return idx.tolist()


# --------------------------------------------------------------------------- reading a pack back

def read_pack(path: Path) -> dict[int, bytes]:
    try:
        raw = path.read_bytes()
    except OSError as e:
        raise Problem(f"{path}: {e.strerror}") from None
    if raw[:8] == b"**TI83F*":
        if len(raw) < 76 or raw[59] != 0x15:
            raise Problem(f"{path.name} is not an AppVar")
        name = raw[60:68].rstrip(b"\0")
        if name != APPVAR:
            raise Problem(f"the AppVar is called {name.decode('latin-1')}: the game only loads EXPASSET")
        if sum(raw[55:-2]) & 0xFFFF != struct.unpack("<H", raw[-2:])[0]:
            raise Problem(f"{path.name} is damaged (wrong checksum)")
        raw = raw[74:74 + struct.unpack_from("<H", raw, 72)[0]]
    if not raw.startswith(MAGIC):
        raise Problem(f"{path.name} is not an ExpanCE asset pack")
    out, at = {}, len(MAGIC)
    while len(raw) - at >= 3:
        tag, n = struct.unpack_from("<BH", raw, at)
        if at + 3 + n > len(raw):
            raise Problem(f"{path.name} is cut short")
        out[tag] = raw[at + 3:at + 3 + n]
        why = asset_problem(tag, out[tag])
        if why:
            raise Problem(f"{path.name}: asset {tag}: {why}")
        at += 3 + n
    if not out:
        raise Problem(f"{path.name} is empty")
    return out


def mesh_parts(b: bytes):
    nv, nf, ne = b[1:4]
    at = 4 + 3 * nv
    return ([struct.unpack_from("<bbb", b, 4 + 3 * i) for i in range(nv)],
            [tuple(b[at + 5 * i:at + 5 * i + 5]) for i in range(nf)],
            [tuple(b[at + 5 * nf + 4 * i:at + 5 * nf + 4 * i + 4]) for i in range(ne)])


def asset_problem(tag: int, b: bytes) -> str | None:
    """Why the game would refuse it (the calculator's own rules), or None."""
    if tag not in (0, 7) or not b or (tag == 7) != (b[0] == FMT_PALETTE):
        return "the game does not take this kind"
    if len(b) < 4:
        return "too short"
    if b[0] == FMT_PALETTE:
        return None if 1 <= b[1] <= ART_COLORS and len(b) == 2 + 3 * b[1] else "bad palette size"
    if b[0] == FMT_TEXTURE:
        return None if 1 <= b[1] <= MAX_TEX and 1 <= b[2] <= MAX_TEX and len(b) == 3 + b[1] * b[2] \
            else "bad picture size"
    if b[0] == FMT_MODEL:
        ok = 1 <= b[1] <= MAX_VERTS and 1 <= b[2] <= MAX_EDGES and len(b) >= 3 + 3 * b[1] + 4 * b[2]
        return None if ok else "bad model size"
    if b[0] != FMT_MESH:
        return "unknown format"
    nv, nf, ne = b[1:4]
    if not (1 <= nv <= MAX_VERTS and 1 <= nf <= MAX_FACES and ne <= MAX_MESH_EDGES
            and len(b) >= 4 + 3 * nv + 5 * nf + 4 * ne):
        return "bad mesh size"
    _, fs, es = mesh_parts(b)
    if any(max(x[:3]) >= nv or (x[3] > 5 and x[3] != 255) or x[4] & 0x60 or x[4] & 31 >= NUM_COLORS for x in fs) \
            or any(max(x[:2]) >= nv or (x[2] > 5 and x[2] != 255) or x[3] >= NUM_COLORS for x in es):
        return "a face or line is out of range"
    return None


def describe(assets: dict[int, bytes]) -> list[str]:
    out = []
    for tag, b in sorted(assets.items()):
        out.append({FMT_MESH: lambda: f"ship: solid, {b[1]} points, {b[2]} triangles, {b[3]} lines",
                    FMT_MODEL: lambda: f"ship: wireframe, {b[1]} points, {b[2]} lines",
                    FMT_TEXTURE: lambda: f"ship: flat picture, {b[1]} x {b[2]}",
                    FMT_PALETTE: lambda: f"palette: {b[1]} colours"}[b[0]]())
    return out


# --------------------------------------------------------------------------- preview

def draw_solid(b: bytes, eye, size: int) -> Image.Image:
    """A mesh from direction `eye` (towards it), lit much as in the game."""
    vs, fs, es = mesh_parts(b)
    v = np.array(vs, float)
    v /= np.linalg.norm(v, axis=1).max()
    look = -np.array(eye, float) / np.linalg.norm(eye)
    up = np.array([0, 0, 1.0]) if abs(look[2]) < 0.99 else np.array([0, -1.0, 0])
    side = np.cross(up, look)                            # (fwd, right, up) is left-handed in space
    side /= np.linalg.norm(side)
    up = np.cross(look, side)
    ss = size * 3
    px = np.stack([ss / 2 + v @ side * ss * .47, ss / 2 - v @ up * ss * .47, v @ look], 1)
    light = side * -0.4 + up * 0.7 - look * 0.6
    light /= np.linalg.norm(light)
    depth = np.full((ss, ss), np.inf)
    img = np.tile(np.array(UI_RGB[0], float), (ss, ss, 1))
    for a, bb, c, _, col in fs:
        n = np.cross(v[bb] - v[a], v[c] - v[a])
        ln = np.linalg.norm(n)
        if ln == 0:
            continue
        n /= ln
        if n @ look > 0:
            if not col & TWO_SIDED:
                continue
            n = -n
        p = px[[a, bb, c]]
        x0, y0 = np.maximum(np.floor(p[:, :2].min(0)).astype(int), 0)
        x1, y1 = np.minimum(np.ceil(p[:, :2].max(0)).astype(int) + 1, ss)
        area = (p[1, 0] - p[0, 0]) * (p[2, 1] - p[0, 1]) - (p[2, 0] - p[0, 0]) * (p[1, 1] - p[0, 1])
        if abs(area) < 1e-6 or x1 <= x0 or y1 <= y0:
            continue
        gx, gy = np.meshgrid(np.arange(x0, x1) + .5, np.arange(y0, y1) + .5)
        w1 = ((gx - p[0, 0]) * (p[2, 1] - p[0, 1]) - (p[2, 0] - p[0, 0]) * (gy - p[0, 1])) / area
        w2 = ((p[1, 0] - p[0, 0]) * (gy - p[0, 1]) - (gx - p[0, 0]) * (p[1, 1] - p[0, 1])) / area
        z = p[0, 2] + w1 * (p[1, 2] - p[0, 2]) + w2 * (p[2, 2] - p[0, 2])
        box = np.s_[y0:y1, x0:x1]
        on = (w1 >= 0) & (w2 >= 0) & (w1 + w2 <= 1) & (z < depth[box])
        depth[box][on] = z[on]
        rgb = np.array(UI_RGB[(col & 31) or COLORS["cyan"]], float)
        img[box][on] = rgb * (0.35 + 0.65 * max(0.0, n @ light))
    im = Image.fromarray(np.clip(img, 0, 255).astype(np.uint8))
    d = ImageDraw.Draw(im)
    for a, bb, _, col in es:
        steps = 2 + int(np.abs(px[a, :2] - px[bb, :2]).max())
        for t in np.linspace(0, 1, steps):
            x, y, z = px[a] + t * (px[bb] - px[a])
            xi, yi = min(ss - 1, max(0, int(x))), min(ss - 1, max(0, int(y)))
            if z <= depth[yi, xi] + 0.03:
                d.rectangle((xi - 1, yi - 1, xi + 1, yi + 1), fill=UI_RGB[col or COLORS["cyan"]])
    return im.resize((size, size), Image.Resampling.BOX)


VIEWS = (("top", (0, 0, 1)), ("starboard side", (0, 1, 0)), ("front", (1, 0, 0)),
         ("from behind, as you fly it", (-1, -.35, .45)), ("from ahead", (1, .7, .45)), ("from below", (-.5, .6, -.8)))


def preview(assets: dict[int, bytes], out: Path) -> None:
    size, label = 240, 16
    ship, pal = assets.get(0), assets.get(7)
    own = [tuple(pal[2 + 3 * i:5 + 3 * i]) for i in range(pal[1])] if pal else None
    tiles: list[tuple[str, Image.Image]] = []
    if ship and ship[0] in (FMT_MESH, FMT_MODEL):
        if ship[0] == FMT_MODEL:                       # a wireframe: a mesh of lines only
            ship = bytes((FMT_MESH, ship[1], 0, ship[2])) + ship[3:]
        tiles = [(name, draw_solid(ship, eye, size)) for name, eye in VIEWS]
    elif ship:
        w, h = ship[1:3]
        idx = np.frombuffer(ship, np.uint8, w * h, 3).reshape(h, w)
        pal = full_palette(own)                          # you see it in palette colours only (20 and up)
        d = ((pal[:, None] - pal[None]) ** 2 * WEIGHT).sum(-1)
        d[:, [*range(ART_BASE), *GLOW]] = 1 << 30
        rgb = pal[d.argmin(1)][idx]
        rgb[idx == CLEAR] = UI_RGB[0]
        k = size // max(w, h)
        im = Image.new("RGB", (size, size), UI_RGB[0])
        im.paste(Image.fromarray(rgb.astype(np.uint8)).resize((w * k, h * k), Image.Resampling.NEAREST),
                 ((size - w * k) // 2, (size - h * k) // 2))
        tiles = [("flat picture", im)]
    if own:
        im = Image.new("RGB", (size, size), UI_RGB[0])
        d = ImageDraw.Draw(im)
        for i, c in enumerate(own):
            x, y = i % 16 * 15, i // 16 * 15
            d.rectangle((x, y, x + 13, y + 13), fill=c)
        tiles.append((f"palette, {len(own)} colours", im))
    cols = min(3, len(tiles))
    rows = -(-len(tiles) // cols)
    sheet = Image.new("RGB", (cols * (size + 4), rows * (size + label + 4)), (40, 42, 54))
    d = ImageDraw.Draw(sheet)
    for i, (name, im) in enumerate(tiles):
        x, y = i % cols * (size + 4) + 2, i // cols * (size + label + 4) + 2
        d.text((x + 3, y + 2), name, fill=(230, 230, 240))
        sheet.paste(im, (x, y + label))
    save(out, lambda: sheet.save(out))


def save(path: Path, write) -> None:
    try:
        write()
    except (OSError, ValueError) as e:
        raise Problem(f"cannot write {path}: {e}") from None


# --------------------------------------------------------------------------- command line

def color_arg(text: str) -> tuple[str, int]:
    name, eq, col = text.rpartition("=")
    if not eq or not name:
        raise argparse.ArgumentTypeError(f"'{text}': write MATERIAL=COLOUR")
    if col.lower() not in COLORS:
        raise argparse.ArgumentTypeError(f"no colour '{col}' (there are: {', '.join(COLOR_NAMES.values())})")
    return name.lower(), COLORS[col.lower()]


def limit(low: int, high: int):
    def check(text: str) -> int:
        if not text.isdigit() or not low <= int(text) <= high:
            raise argparse.ArgumentTypeError(f"must be {low} to {high}")
        return int(text)
    return check


def parser() -> argparse.ArgumentParser:
    names = [n for n in COLOR_NAMES.values() if n != "base"]
    lines, line = [], ""
    for n in names:
        if len(line) + len(n) > 58:
            lines.append(line)
            line = ""
        line += n + " "
    ap = argparse.ArgumentParser(
        prog="mkship.py", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=EPILOG.replace("{colors}", "\n    ".join(x.strip() for x in [*lines, line])))
    ap.add_argument("model", nargs="?", type=Path, help="your ship as a 3D model (.obj, .stl, .glb, .gltf)")
    g = ap.add_argument_group("pictures instead of a model")
    for k, h in (("top", "from above"), ("side", "from the side"), ("front", "from ahead"),
                 ("bottom", "from below (colours)"), ("back", "from behind")):
        g.add_argument(f"--{k}", type=Path, metavar="PNG", help=h)
    g.add_argument("--nose", choices=("right", "left", "up"), default="right",
                   help="where the nose points in --top, --bottom and --side (default right; "
                        "'up' is for --top and --bottom, --side then stays nose right)")
    g.add_argument("--flat", type=Path, metavar="PNG", help="one flat picture, at most 64 x 64")
    g = ap.add_argument_group("colours")
    g.add_argument("--palette", type=Path, metavar="FILE", help="your colours (.gpl, .pal, .act, .hex, .txt, .png)")
    g.add_argument("--color", "--colour", type=color_arg, action="append", default=[], metavar="MATERIAL=COLOUR",
                   help="give a material one of the 20 colours; '*' is every material (repeat as needed)")
    g = ap.add_argument_group("shape")
    g.add_argument("--forward", type=axis_arg, metavar="AXIS",
                   help="where the model's nose points: +x, -x, +y, -y, +z, -z (write --forward=-x)")
    g.add_argument("--up", type=axis_arg, metavar="AXIS", help="which way is up in the model")
    g.add_argument("--symmetry", choices=("auto", "on", "off"), default="auto",
                   help="make both halves alike when simplifying (auto: if the model is)")
    g.add_argument("--triangles", type=limit(4, MAX_FACES), default=MAX_FACES, metavar="N",
                   help=f"at most N triangles (default and limit {MAX_FACES})")
    g = ap.add_argument_group("output")
    g.add_argument("-o", "--out", type=Path, default=Path("EXPASSET.8xv"), metavar="FILE",
                   help="the pack to write (default EXPASSET.8xv here; an old one is replaced)")
    g.add_argument("--preview", type=Path, metavar="PNG", help="also draw the finished ship to a picture")
    g.add_argument("--ram", action="store_true", help="store it in RAM on the calculator (default: archived, "
                                                      "so that a RAM clear leaves it)")
    g.add_argument("--check", type=Path, metavar="FILE", help="make nothing: check a pack and say what is in it")
    return ap


def run(ap: argparse.ArgumentParser, a: argparse.Namespace) -> None:
    views = {k: getattr(a, k) for k in ("top", "side", "front", "bottom", "back") if getattr(a, k)}
    ways = [x for x in (a.model, views, a.flat, a.check) if x]
    if len(ways) > 1:
        ap.error("choose one: a model, views (--top, --side, ...), --flat or --check")
    if not ways and not a.palette:
        ap.error("nothing to do: give a model, --top and --side, --flat or --palette (see --help)")
    if views and not {"top", "side"} <= set(views):
        ap.error("views need at least --top and --side")
    if (a.color or a.forward or a.up) and not a.model:
        ap.error("--color, --forward and --up are for a 3D model")
    if a.check and a.palette:
        ap.error("--check only reads a pack: leave out --palette")
    if a.check:
        assets = read_pack(a.check)
        print("\n".join(describe(assets)))
        if a.preview:
            preview(assets, a.preview)
            print(f"preview: {a.preview}")
        return
    assets = {}
    own = read_palette(a.palette) if a.palette else None
    if own:
        assets[7] = encode_palette(own)
    if a.model or views:
        s = read_model(a.model, a.up, a.forward, dict(a.color)) if a.model else from_views(views, a.nose)
        mesh, story = build_mesh(s, MAX_VERTS, a.triangles, a.symmetry)
        assets[0] = mesh.encode()
        print(story)
    elif a.flat:
        assets[0] = encode_texture(flat_picture(a.flat, own))
    for tag, b in assets.items():
        if why := asset_problem(tag, b):
            raise Problem(f"a mistake in this tool, please report it: asset {tag}: {why}")
    body = encode_pack(sorted(assets.items(), reverse=True))
    save(a.out, lambda: a.out.write_bytes(to_8xv(APPVAR, body, not a.ram)))
    print("\n".join(describe(assets)))
    print(f"pack: {a.out}, {len(body)} bytes. Send it to the calculator, then start EXPANCE.")
    if a.preview:
        preview(assets, a.preview)
        print(f"preview: {a.preview}")


def main() -> int:
    ap = parser()
    a = ap.parse_args()
    try:
        run(ap, a)
    except Problem as e:
        print(f"mkship.py: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
