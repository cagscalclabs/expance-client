#!/usr/bin/env python3
"""Regenerate fixtures/enc.bin (run by regen.sh, needs the server's protocol
module): the frames the client's encoders (proto_check --enc) must produce,
encoded by the server. With client output on stdin it instead decodes it and
names the mismatched messages."""
import os
import sys
from pathlib import Path

sys.path.insert(0, os.environ["EXPANCE_SERVER_DIR"])

from expance_server import protocol as P  # noqa: E402

DESIGN = P.WireDesign(1, ((1, 2), (3, 4), (5, 6), (7, 8), (9,), (11,)))
MODEL = P.WireModel(((60, 0, 0), (-30, 40, 0), (-30, -40, 0)),
                    ((0, 1, 0, 0), (0, 2, 255, 8)))
_w = P.Writer()
MODEL.write(_w)
VALUE = bytes(_w.buf)
EXPECT = [P.Hello(P.PROTO_MAJOR, P.PROTO_MINOR, "Kai"),
          P.Hello(P.PROTO_MAJOR, P.PROTO_MINOR, "Kai", bytes(range(0xC0, 0xC8))),
          P.Proof(bytes(range(32))), P.Ping(0xBEEF), P.Input(7, 0x0121, 0xBEEF),
          P.Scan(), P.ActionMsg(3), P.ViewAck(0x1234), P.DesignMsg(1, DESIGN),
          P.PowerSet(P.System.SHIELDS, 4), P.Course(129, 127, 0xFF), P.Course(3, 250, 2),
          P.PanelOp(1, 1, 3, 3, ""), P.PanelOp(1, 2, 5, 8, "Kestrel"), P.Target(0x1234, 1), P.Target(0, 0),
          P.SystemsOp(2, 3, 1, 2), P.SystemsOp(1, 0xFF, 0, 0), P.SystemsOp(2, 0xFF, 0, 1),
          P.ActionMsg(P.Action.FIRE_AT_WILL), P.SystemsOp(4, 0, 1, 0), P.SystemsOp(5, 0, 0, 2),
          P.SystemsOp(6, 0, 1, 8), P.SystemsOp(7, 2, 0, 0),
          P.AssetManifest([(0, 1), (7, 4), (0, 2)]), P.Asset(0, 20, 0, VALUE),
          P.Asset(0, P.MAX_ASSET_LEN, P.MAX_FRAME - 1 - P.ASSET_CHUNK_HDR, b"\x05\x06\xff"),
          P.ChatSend("Hi all, o7!"), P.ChatSend("x" * P.MAX_CHAT),
          P.Bye()]

if sys.argv[1:] == ["--write"]:
    out = Path(__file__).resolve().parent / "fixtures" / "enc.bin"
    out.write_bytes(b"".join(P.encode(m) for m in EXPECT))
    print(f"wrote {out.name}: {len(EXPECT)} frames")
    sys.exit(0)

got = [P.decode(t, p) for t, p in P.FrameDecoder().feed(sys.stdin.buffer.read())]
bad = [(e, g) for e, g in zip(EXPECT, got) if e != g]
if len(got) != len(EXPECT) or bad:
    for e, g in bad:
        print(f"expected {e}\n     got {g}")
    print(f"encoders: {len(got)} frames, {len(bad)} mismatched (want {len(EXPECT)})")
    sys.exit(1)
print(f"encoders: {len(got)} frames match the server decoder")
