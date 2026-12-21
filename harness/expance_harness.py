#!/usr/bin/env python3
"""ExpanCE emulator harness: drives `cebox serve` inside the expance-cebox image.

Subcommands
  prepare            boot the ROM, install lwIP, save harness/.state/base.cebox
  run                load base state, send bin/EXPANCE.8xp, plug in ethernet,
                     launch EXPANCE, optionally press keys and screenshot
  capture SCENARIO   run harness/scenarios/SCENARIO.json and save numbered PNGs
                     (+ an animated GIF when Pillow is present) under
                     /out/<YYYY-MM-DD>-<SCENARIO>/
  screenshot PATH    load base state (no program) and save the home screen
  list               list scenarios

Paths come from the environment (set by the Dockerfile / compose service):
  EXPANCE_ROM=/rom/ce.rom  EXPANCE_LWIP=/lwip  EXPANCE_CLIENT=/client  EXPANCE_OUT=/out

Python 3 stdlib only; Pillow is optional (GIF assembly).
"""
from __future__ import annotations

import argparse
import datetime as _dt
import json
import os
import socket
import subprocess
import sys
import time
from pathlib import Path

FPS = 60
RECORD_EVERY = 6        # default "record"/"pilot" spacing: 10 frames a second
GIF_MIN_MS = 150        # GIF frames are merged up to this (the MP4 keeps every frame)
CEBOX = os.environ.get("CEBOX", "cebox")
ROM = Path(os.environ.get("EXPANCE_ROM", "/rom/ce.rom"))
LWIP = Path(os.environ.get("EXPANCE_LWIP", "/lwip"))
CLIENT = Path(os.environ.get("EXPANCE_CLIENT", "/client"))
OUT = Path(os.environ.get("EXPANCE_OUT", "/out"))
HARNESS = CLIENT / "harness"
STATE_DIR = HARNESS / ".state"
BASE_STATE = STATE_DIR / "base.cebox"
SCENARIOS = HARNESS / "scenarios"
PROGRAM = "EXPANCE"
SERVER = ("127.0.0.1", int(os.environ.get("EXPANCE_PORT", "7470")))  # calc sees it as 10.0.2.2


class HarnessError(RuntimeError):
    pass


def log(msg: str) -> None:
    print(f"[harness] {msg}", file=sys.stderr, flush=True)


# --------------------------------------------------------------------------- cebox


class Cebox:
    """Minimal JSON-lines client for `cebox serve`."""

    def __init__(self, verbose: bool = False, realtime: bool = False) -> None:
        self.verbose = verbose
        # Emulation runs far faster than wall-clock. The server simulates in real
        # time (10 ticks/s) and the NAT uses host time, so online scenarios pace
        # emulated frames to the wall clock to let the world actually move.
        self.realtime = realtime
        self.proc = subprocess.Popen([CEBOX, "serve"], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, text=True, bufsize=1)
        self.next_id = 0

    def call(self, command: str, **arguments) -> dict:
        self.next_id += 1
        req = {"id": self.next_id, "command": command, "arguments": arguments}
        assert self.proc.stdin and self.proc.stdout
        self.proc.stdin.write(json.dumps(req) + "\n")
        self.proc.stdin.flush()
        line = self.proc.stdout.readline()
        if not line:
            raise HarnessError(f"cebox serve exited during {command}")
        answer = json.loads(line)
        if self.verbose:
            short = {k: v for k, v in answer.items() if k != "png_base64"}
            log(f"{command} {json.dumps(arguments)} -> {json.dumps(short)[:300]}")
        if not answer.get("ok"):
            raise HarnessError(f"{command}: {answer.get('error')}")
        return answer.get("result", {})

    def close(self) -> None:
        if self.proc.poll() is None:
            assert self.proc.stdin
            self.proc.stdin.close()
            try:
                self.proc.wait(10)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()

    def __enter__(self) -> "Cebox":
        return self

    def __exit__(self, *_exc) -> None:
        self.close()

    # -- helpers ---------------------------------------------------------------
    def frames(self, n: int) -> None:
        """Run n frames; with realtime, in 6-frame slices paced to the wall clock."""
        n = max(1, int(n))
        if not self.realtime:
            self.call("run", frames=n)
            return
        start = time.monotonic()
        done = 0
        while done < n:
            k = min(6, n - done)
            self.call("run", frames=k)
            done += k
            ahead = start + done / FPS - time.monotonic()
            if ahead > 0:
                time.sleep(ahead)

    def hold(self, keys: list[str], frames: int) -> None:
        """Hold keys for `frames` frames without waiting for the OS key loop.

        `press` waits for TI-OS to be idle, which never happens while a C game
        is scanning the keypad itself, so in-game input uses key down/up + run.
        """
        for k in keys:
            self.call("key", key=k, down=True)
        self.frames(frames)
        for k in keys:
            self.call("key", key=k, down=False)

    def tap(self, keys: list[str], hold: int = 6, gap: int = 6) -> None:
        for k in keys:
            self.hold([k], hold)
            if gap:
                self.frames(gap)

    def console_text(self) -> str:
        r = self.call("console")
        return (r.get("output") or "") + (r.get("errors") or "")


# --------------------------------------------------------------------------- prepare


def release_files() -> list[Path]:
    files = [LWIP / "clibs.8xg", LWIP / "lwip.8xv", LWIP / "lwIPINST.8xp"]
    files += sorted(LWIP.glob("LWIP.*.8xv"))
    missing = [str(p) for p in files if not p.is_file()]
    if missing:
        raise HarnessError("missing lwIP release files (is /lwip mounted?): " + ", ".join(missing))
    return files


def state_is_fresh() -> bool:
    if not BASE_STATE.is_file():
        return False
    newest = max(p.stat().st_mtime for p in release_files())
    return BASE_STATE.stat().st_mtime > newest


def prepare(force: bool = False, verbose: bool = False) -> Path:
    if not force and state_is_fresh():
        log(f"base state is fresh: {BASE_STATE}")
        return BASE_STATE
    if not ROM.is_file():
        raise HarnessError(f"ROM not found at {ROM} (set EXPANCE_ROM on the host)")
    STATE_DIR.mkdir(parents=True, exist_ok=True)
    log(f"booting {ROM} and installing lwIP from {LWIP}")
    with Cebox(verbose) as cb:
        cb.call("open", rom=str(ROM))
        cb.call("send_file", paths=[str(p) for p in release_files()])
        cb.call("launch", program="INSTALL")
        found = cb.call("wait_for_text", text="Successfully installed", frames=60 * FPS)
        if not found.get("found"):
            raise HarnessError("lwIP installer did not finish: " + " | ".join(found.get("lines", [])))
        cb.call("press", keys=["left", "enter"])
        cb.call("press", keys=["clear"])
        cb.call("run", until_stable=True, frames=300)
        tmp = BASE_STATE.with_suffix(".tmp")
        cb.call("save_state", path=str(tmp))
        tmp.replace(BASE_STATE)
    log(f"saved {BASE_STATE}")
    return BASE_STATE


# --------------------------------------------------------------------------- session


ASSETS = CLIENT / "assets" / "EXPASSET.8xv"


def program_files(assets: bool = True) -> list[Path]:
    main = CLIENT / "bin" / f"{PROGRAM}.8xp"
    if not main.is_file():
        raise HarnessError(f"{main} not found: build the client first (make in {CLIENT})")
    extra = sorted(p for p in (CLIENT / "bin").glob("*.8xv"))
    if assets:
        if ASSETS.is_file():
            extra.append(ASSETS)
        else:
            log(f"note: {ASSETS} not found (tools/mkassets.py builds it); "
                "the client will use its built-in shapes")
    return [main] + extra


def server_up() -> bool:
    try:
        with socket.create_connection(SERVER, timeout=1):
            return True
    except OSError:
        return False


def start_session(cb: Cebox, network: bool, launch: bool = True, send: bool = True,
                  assets: bool = True) -> None:
    cb.call("open", state=str(prepare(verbose=cb.verbose)))
    if send:
        # must happen before usb_attach: the link is refused while a device is plugged in
        cb.call("send_file", paths=[str(p) for p in program_files(assets)])
    if network:
        if not server_up():
            log(f"WARNING: nothing listening on {SERVER[0]}:{SERVER[1]} in this netns "
                "(calc 10.0.2.2:7470); is the server container running?")
        cb.call("usb_attach", device="ethernet")
    if launch:
        cb.call("launch", program=PROGRAM)


def parse_keys(spec: str) -> list[str]:
    """'right,right,enter,wait:60,2nd+up:30' -> steps."""
    return [item.strip() for item in spec.split(",") if item.strip()]


def run_key_spec(cb: Cebox, spec: str) -> None:
    for item in parse_keys(spec):
        if item.startswith("wait:"):
            cb.frames(int(item[5:]))
            continue
        frames = 6
        if ":" in item:
            item, n = item.rsplit(":", 1)
            frames = int(n)
        cb.hold(item.split("+"), frames)
        cb.frames(6)


def cmd_run(args) -> None:
    with Cebox(args.verbose, realtime=not args.offline and not args.fast) as cb:
        start_session(cb, network=not args.offline, assets=not args.no_assets)
        cb.frames(int(args.settle * FPS))
        if args.keys:
            run_key_spec(cb, args.keys)
        if args.seconds:
            cb.frames(int(args.seconds * FPS))
        if args.screenshot:
            Path(args.screenshot).parent.mkdir(parents=True, exist_ok=True)
            cb.call("screenshot", path=str(args.screenshot))
            log(f"screenshot -> {args.screenshot}")
        if args.save_state:
            cb.call("save_state", path=str(args.save_state))
            log(f"state -> {args.save_state}")
        text = cb.console_text()
        if text:
            print(text, end="" if text.endswith("\n") else "\n")


def cmd_screenshot(args) -> None:
    with Cebox(args.verbose) as cb:
        start_session(cb, network=False, launch=False, send=False)
        cb.call("run", until_stable=True, frames=120)
        Path(args.path).parent.mkdir(parents=True, exist_ok=True)
        cb.call("screenshot", path=str(args.path))
    log(f"screenshot -> {args.path}")


# --------------------------------------------------------------------------- capture


def load_scenario(name: str) -> dict:
    path = Path(name) if name.endswith(".json") else SCENARIOS / f"{name}.json"
    if not path.is_file():
        avail = ", ".join(sorted(p.stem for p in SCENARIOS.glob("*.json")))
        raise HarnessError(f"no scenario {path} (available: {avail})")
    return json.loads(path.read_text())


def out_dir_for(name: str) -> Path:
    base = OUT / f"{_dt.date.today().isoformat()}-{Path(name).stem}"
    d, n = base, 2
    while d.exists() and any(d.iterdir()):
        d = base.with_name(f"{base.name}-{n}")
        n += 1
    d.mkdir(parents=True, exist_ok=True)
    return d


def make_gif(frames: list[tuple[Path, int]], dest: Path) -> bool:
    try:
        from PIL import Image  # type: ignore
    except ImportError:
        log("Pillow not available: skipping GIF (tools/emu.sh builds it host-side if it can)")
        return False
    if not frames:
        return False
    # dense recordings (10 frames/s) would make a huge GIF: merge runs of
    # frames into GIF frames of at least GIF_MIN_MS (the MP4 keeps them all)
    merged: list[tuple[Path, int]] = []
    for p, ms in frames:
        if merged and merged[-1][1] < GIF_MIN_MS:
            merged[-1] = (merged[-1][0], merged[-1][1] + ms)
        else:
            merged.append((p, ms))
    images = [Image.open(p).convert("RGB") for p, _ in merged]
    durations = [max(20, ms) for _, ms in merged]
    images[0].save(dest, save_all=True, append_images=images[1:], duration=durations,
                   loop=0, optimize=False)
    log(f"gif -> {dest}")
    return True


# ---------------------------------------------------------------------------
# A closed-loop pilot that flies the calculator by looking at its screen, the
# way a player does: the red target bracket (or, when the target is off
# screen, the red arrow at the edge) against the green crosshair. It holds
# the arrow keys to bring the bracket onto the crosshair (turning back the
# short way when the target has gone past), fires [2nd] when the bracket is
# within the laser mounts' reach, and cycles targets ([alpha]) when it has
# none. It never reads game memory: only pixels.

TARGET_RGB = (247, 48, 48)      # C_RED: target bracket, its label, the off-screen arrow
CROSS_RGB = (73, 227, 105)      # C_GREEN: the crosshair (the nose's aim point)
VIEW_H = 192                    # the 3-D view; the HUD is below
CROSS_DEFAULT = (160, 85)       # chase camera
FIRE_PX = 40                    # inside the 12 degree laser gimbal (~50 px) at the chase camera
PX_PER_DEG = 4.6                # chase camera, 300 m - 1.5 km
TURN_DEG_S = 60.0               # a Skiff turns ~61 deg/s
MIN_HOLD = 10                   # frames: the calculator reads its keys once per loop
                                # (~120-200 ms), so a shorter tap can go unseen ...
STEER_PX = 22                   # ... and turns ~10 deg: smaller errors are left to the gimbal
ARROW_HOLD = 30                 # off screen: turn ~30 deg, then look again
ARROW_LAG = 10                  # (a big error: overshooting matters less)
SCREEN_LAG = 24                 # frames from a key to seeing its effect (calc + network)
FIRE_RANGE = 2800.0             # m: hold fire beyond this (lasers reach 3 km)
SPEED_LADDER = (0, 10, 25, 50, 100, 150, 200, 300, 500)   # the server's speed ladder (low end)
# set speed by range to the target: run down a far one (a Vex with its engines
# shot out coasts on), fight at 100 m/s
SPEED_BY_RANGE = ((3000.0, 500), (2000.0, 300), (1200.0, 200), (0.0, 100))
SPEED_EVERY = 18                # frames between speed-ladder taps

# The target label's glyphs (monospace 8 px font, 7 rows), as row bitmasks
# from the glyph's first lit column: enough to read the range ("2.41km",
# "850m"). Taken from captures.
GLYPHS = {
    (62, 115, 123, 111, 103, 99, 62): "0", (12, 14, 12, 12, 12, 12, 63): "1",
    (62, 99, 96, 62, 3, 3, 127): "2", (63, 96, 96, 60, 96, 96, 63): "3",
    (48, 51, 51, 51, 127, 48, 48): "4", (127, 3, 63, 96, 96, 99, 62): "5",
    (62, 3, 3, 63, 99, 99, 62): "6", (127, 96, 96, 48, 24, 12, 12): "7",
    (62, 99, 99, 62, 99, 99, 62): "8", (62, 99, 99, 126, 96, 96, 62): "9",
    (0, 0, 0, 0, 0, 3, 3): ".", (3, 3, 51, 27, 31, 51, 99): "k",
    (0, 0, 51, 127, 127, 107, 107): "m",
}


def find_target(img) -> tuple[str, float, float] | None:
    """('bracket', x, y) or ('arrow', x, y) in screen pixels, or None."""
    w = img.width
    px = img.load()
    rows: dict[int, list[int]] = {}
    for y in range(VIEW_H):
        xs = [x for x in range(w) if px[x, y][:3] == TARGET_RGB]
        if xs:
            rows[y] = xs
    if not rows:
        return None
    # the label (distance, hull) is a line of text under the bracket/arrow:
    # the lowest block of rows that holds a wide run of red pixels
    ys = sorted(rows)
    text = {y for y in ys if len(rows[y]) >= 12 or max(rows[y]) - min(rows[y]) > 60}
    if text:
        top = max(text)
        while any(y in text for y in range(top - 2, top)):
            top = min(y for y in range(top - 2, top) if y in text)
        text = {y for y in ys if top - 1 <= y <= max(text)}
    pts = [(x, y) for y in ys if y not in text for x in rows[y]]
    if len(pts) < 4:
        if not text:
            return None
        # only the label is left: the target is just above it
        lx = [x for y in text for x in rows[y]]
        return ("bracket", (min(lx) + max(lx)) / 2, min(text) - 8)
    x0, x1 = min(p[0] for p in pts), max(p[0] for p in pts)
    y0, y1 = min(p[1] for p in pts), max(p[1] for p in pts)
    bw, bh = x1 - x0 + 1, y1 - y0 + 1
    corners = sum(1 for p in pts if p[0] in (x0, x1) and p[1] in (y0, y1))
    if bw >= 5 and bh >= 5 and abs(bw - bh) <= 4 and corners >= 3:
        return ("bracket", (x0 + x1) / 2, (y0 + y1) / 2)
    return ("arrow", sum(p[0] for p in pts) / len(pts), sum(p[1] for p in pts) / len(pts))


def read_range(img) -> float | None:
    """The range in metres from the target label ("2.41km hull 19%"), or
    None if there is no label or it doesn't read."""
    px = img.load()
    rows = {y: [x for x in range(img.width) if px[x, y][:3] == TARGET_RGB]
            for y in range(VIEW_H)}
    text = [y for y, xs in rows.items() if xs and (len(xs) >= 12 or max(xs) - min(xs) > 60)]
    if not text:
        return None
    y1 = max(text)
    y0 = y1 - 6
    if y0 < 0:
        return None
    cols = [x for x in range(img.width) if any(px[x, y][:3] == TARGET_RGB for y in range(y0, y1 + 1))]
    segs: list[list[int]] = []
    for x in cols:
        if segs and x == segs[-1][-1] + 1:
            segs[-1].append(x)
        else:
            segs.append([x])
    s = ""
    for seg in segs:
        bm = tuple(sum(1 << (x - seg[0]) for x in seg if px[x, y][:3] == TARGET_RGB)
                   for y in range(y0, y1 + 1))
        ch = GLYPHS.get(bm)
        if ch is None or ch in "km":
            if ch is None or not s:
                return None
            try:
                return float(s) * (1000.0 if ch == "k" else 1.0)
            except ValueError:
                return None
        s += ch
    return None


def find_cross(img) -> tuple[float, float]:
    px = img.load()
    pts = [(x, y) for y in range(60, 120) for x in range(130, 190) if px[x, y][:3] == CROSS_RGB]
    if len(pts) < 6:
        return CROSS_DEFAULT
    return (sum(p[0] for p in pts) / len(pts), sum(p[1] for p in pts) / len(pts))


class Pilot:
    KEYS = ("up", "down", "left", "right", "2nd")

    def __init__(self, cb: "Cebox", retarget: str = "alpha", rockets: bool = False,
                 speed: int = 100) -> None:
        self.cb, self.retarget, self.rockets = cb, retarget, rockets
        self.rocket_cd = 0
        self.speed = speed                               # the set speed (it tapped it there)
        self.speed_cd = 0
        self.range: float | None = None
        self.down: set[str] = set()
        self.timers: dict[str, int] = {}                 # key -> frames left held
        self.blind = 0
        self.last: tuple[float, float] | None = None    # bracket on the last new frame
        self.vel = (0.0, 0.0)                            # px per new frame
        self.prev_bytes: bytes | None = None
        self.since = 0                                   # emulator frames since a new one
        self.period = 15.0                               # calculator frame period (smoothed)
        self.stats = {"frames": 0, "new": 0, "bracket": 0, "arrow": 0, "none": 0,
                      "firing": 0, "retarget": 0, "rockets": 0, "out_of_range": 0,
                      "speed_taps": 0}
        self.log: list[str] = []

    def _set(self, want: set[str]) -> None:
        for k in self.down - want:
            self.cb.call("key", key=k, down=False)
        for k in want - self.down:
            self.cb.call("key", key=k, down=True)
        self.down = set(want)

    def act(self, png: Path, step: int) -> None:
        """Look at the screen and steer like a player with a laggy screen:
        a turn pulse sized to the error (at least one calculator loop long,
        or the calculator may not see the key), then wait for the screen to
        catch up before correcting again. Fire is held while the bracket is
        within the laser mounts' reach."""
        from PIL import Image  # type: ignore
        img = Image.open(png).convert("RGB")
        self.stats["frames"] += 1
        self.wait = max(0, getattr(self, "wait", 0) - step)
        self.rocket_cd = max(0, self.rocket_cd - step)
        t = find_target(img)
        if t is None:
            self.stats["none"] += 1
            self.blind += 1
            self.timers.pop("2nd", None)
            if self.blind % 10 == 0:                 # ~1 s with no target: pick one
                self._set(set())
                self.cb.tap([self.retarget], 8, 4)
                self.stats["retarget"] += 1
            return
        self.blind = 0
        kind, tx, ty = t
        self.stats[kind] += 1
        rng = read_range(img)
        if rng is not None:
            self.range = rng
        self.speed_cd = max(0, self.speed_cd - step)
        if self.range is not None and not self.speed_cd:
            # one rung at a time toward the speed for this range
            want = next(v for r, v in SPEED_BY_RANGE if self.range >= r)
            if want != self.speed and self.speed in SPEED_LADDER:
                i = SPEED_LADDER.index(self.speed) + (1 if want > self.speed else -1)
                self._set(set())
                self.cb.tap(["add" if want > self.speed else "sub"], 18, 4)
                self.speed = SPEED_LADDER[i]
                self.speed_cd = SPEED_EVERY
                self.stats["speed_taps"] += 1
        in_range = self.range is None or self.range <= FIRE_RANGE
        if kind == "bracket":
            cx, cy = find_cross(img)
            dx, dy = tx - cx, ty - cy
            if abs(dx) <= FIRE_PX and abs(dy) <= FIRE_PX and not in_range:
                self.stats["out_of_range"] += 1
                self.timers.pop("2nd", None)
            elif abs(dx) <= FIRE_PX and abs(dy) <= FIRE_PX:
                self.timers["2nd"] = 2 * step        # renewed while it stays in reach
                self.stats["firing"] += 1
                if self.rockets and not self.rocket_cd:
                    # [mode] to the rocket pod, one rocket, [mode] back to lasers
                    self._set(set())
                    self.cb.tap(["mode"], 12, 2)
                    self.cb.hold(["2nd"], 14)
                    self.cb.tap(["mode"], 12, 2)
                    self.rocket_cd = 5 * FPS
                    self.stats["rockets"] += 1
            else:
                self.timers.pop("2nd", None)
        else:
            dx, dy = tx - 160.0, ty - VIEW_H / 2
            self.timers.pop("2nd", None)
        if self.wait:
            return                                   # the last turn is still on its way
        pulses: dict[str, int] = {}
        for d, pos, neg in ((dx, "right", "left"), (dy, "down", "up")):
            if kind == "arrow":
                if abs(d) > 8:
                    pulses[pos if d > 0 else neg] = ARROW_HOLD
            elif abs(d) > STEER_PX:
                frames = abs(d) / PX_PER_DEG / TURN_DEG_S * FPS
                pulses[pos if d > 0 else neg] = int(max(MIN_HOLD, min(30, frames)))
        if pulses:
            self.timers.update(pulses)
            self.wait = max(pulses.values()) + (ARROW_LAG if kind == "arrow" else SCREEN_LAG)
        self.log.append(f"{png.name} {kind} {dx:+.0f} {dy:+.0f} "
                        f"range {self.range if self.range is not None else '?'} "
                        f"speed {self.speed} wait {self.wait} "
                        f"{sorted(self.timers.items())}")

    def fly(self, frames: int) -> None:
        """Run the next frames with each key held while its timer lasts."""
        done = 0
        while done < frames:
            self._set({k for k, n in self.timers.items() if n > 0})
            live = [n for n in self.timers.values() if n > 0]
            n = min([frames - done] + live)
            self.cb.frames(n)
            done += n
            self.timers = {k: v - n for k, v in self.timers.items() if v - n > 0}
        self._set({k for k, n in self.timers.items() if n > 0})

    def release(self) -> None:
        self._set(set())

    def summary(self) -> str:
        return " ".join(f"{k} {v}" for k, v in self.stats.items())


def cmd_capture(args) -> None:
    sc = load_scenario(args.scenario)
    out = Path(args.out) if args.out else out_dir_for(args.scenario)
    out.mkdir(parents=True, exist_ok=True)
    shots: list[tuple[Path, int]] = []
    console_log = []
    counter = [0]
    default_ms = int(sc.get("gif_frame_ms", 500))

    def shot(cb: Cebox, label: str, ms: int | None = None, dense: bool = False) -> Path:
        """Screenshot into the capture. dense (recordings): a frame identical
        to the previous one is not kept; the previous one is shown longer."""
        counter[0] += 1
        safe = "".join(c if c.isalnum() or c in "-_" else "-" for c in label) or "shot"
        path = out / f"{counter[0]:04d}-{safe}.png"
        cb.call("screenshot", path=str(path))
        ms = default_ms if ms is None else ms
        if dense and shots and shots[-1][0].read_bytes() == path.read_bytes():
            path.unlink()
            counter[0] -= 1
            shots[-1] = (shots[-1][0], shots[-1][1] + ms)
            return shots[-1][0]
        shots.append((path, ms))
        return path

    def drain(cb: Cebox) -> None:
        t = cb.console_text()
        if t:
            console_log.append(t)
            sys.stdout.write(t if t.endswith("\n") else t + "\n")

    network = bool(sc.get("network", False))
    realtime = bool(sc.get("realtime", network)) if args.realtime is None else args.realtime
    log(f"scenario {args.scenario}: {sc.get('description', '')}" + (" [realtime]" if realtime else ""))
    with Cebox(args.verbose, realtime) as cb:
        start_session(cb, network=network, launch=sc.get("launch", True),
                      send=sc.get("send", True),
                      assets=bool(sc.get("assets", True)) and not args.no_assets)
        for i, step in enumerate(sc.get("steps", []), 1):
            if args.verbose:
                log(f"step {i}: {json.dumps(step)}")
            if "comment" in step and len(step) == 1:
                continue
            if "run" in step:
                cb.frames(int(step["run"]))
            elif "seconds" in step:
                cb.frames(int(float(step["seconds"]) * FPS))
            elif "tap" in step:  # in-game key taps: ["right","enter"]
                keys = step["tap"] if isinstance(step["tap"], list) else [step["tap"]]
                cb.tap(keys, int(step.get("hold", 6)), int(step.get("gap", 6)))
            elif "hold" in step:  # hold keys together: {"hold":["up","left"],"frames":30}
                keys = step["hold"] if isinstance(step["hold"], list) else [step["hold"]]
                frames = int(step.get("frames", 30))
                every = int(step.get("record_every", 0))
                if every:
                    every = int(args.every or every)
                if every:
                    for k in keys:
                        cb.call("key", key=k, down=True)
                    done = 0
                    while done < frames:
                        n = min(every, frames - done)
                        cb.frames(n)
                        done += n
                        shot(cb, step.get("label", "hold"), int(n * 1000 / FPS), dense=True)
                    for k in keys:
                        cb.call("key", key=k, down=False)
                else:
                    cb.hold(keys, frames)
            elif "press" in step:  # OS-level press (waits for TI-OS idle); not for in-game
                keys = step["press"] if isinstance(step["press"], list) else [step["press"]]
                cb.call("press", keys=keys)
            elif "wait_for_text" in step:
                r = cb.call("wait_for_text", text=step["wait_for_text"],
                            frames=int(step.get("frames", 600)))
                if not r.get("found"):
                    msg = f"text {step['wait_for_text']!r} not found; screen: " + " | ".join(r.get("lines", []))
                    if step.get("optional"):
                        log("WARNING: " + msg)
                    else:
                        shot(cb, "FAILED")
                        drain(cb)
                        raise HarnessError(msg)
            elif "record" in step:  # {"record": 120, "every": 10, "label": "flight"}
                total = int(step["record"])
                every = int(args.every or step.get("every", RECORD_EVERY))
                done = 0
                while done < total:
                    n = min(every, total - done)
                    cb.frames(n)
                    done += n
                    shot(cb, step.get("label", "rec"), int(n * 1000 / FPS), dense=True)
            elif "pilot" in step:  # {"pilot": 2400, "every": 6, "label": "dogfight"}
                total = int(step["pilot"])
                every = int(args.every or step.get("every", RECORD_EVERY))
                pilot = Pilot(cb, retarget=step.get("retarget", "alpha"),
                              rockets=bool(step.get("rockets", False)),
                              speed=int(step.get("speed", 100)))
                done = 0
                while done < total:
                    p = shot(cb, step.get("label", "pilot"), int(every * 1000 / FPS))
                    n = min(every, total - done)
                    pilot.act(p, every)
                    pilot.fly(n)
                    done += n
                pilot.release()
                (out / "pilot.log").write_text("\n".join(pilot.log) + "\n")
                log(f"pilot: {pilot.summary()}")
            elif "screenshot" in step:
                p = shot(cb, step["screenshot"], step.get("ms"))
                log(f"screenshot {p.name}")
            elif "attach" in step:
                cb.call("usb_attach", device="ethernet")
            elif "launch" in step:
                cb.call("launch", program=step["launch"])
            elif "save_state" in step:
                cb.call("save_state", path=str(out / step["save_state"]))
            else:
                raise HarnessError(f"unknown step {i}: {step}")
            drain(cb)
        drain(cb)
    if console_log:
        (out / "console.log").write_text("".join(console_log))
    if sc.get("gif", True) and len(shots) > 1:
        make_gif(shots, out / f"{Path(args.scenario).stem}.gif")
    (out / "frames.json").write_text(json.dumps(
        [{"file": p.name, "ms": ms} for p, ms in shots], indent=1) + "\n")
    print(f"capture: {len(shots)} screenshots in {out}")


def cmd_list(_args) -> None:
    for p in sorted(SCENARIOS.glob("*.json")):
        try:
            desc = json.loads(p.read_text()).get("description", "")
        except json.JSONDecodeError as e:
            desc = f"(invalid JSON: {e})"
        print(f"{p.stem:16} {desc}")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(prog="expance-harness", description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-v", "--verbose", action="store_true", help="log every cebox call")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("prepare", help="install lwIP into a fresh ROM and save the base state")
    p.add_argument("--force", action="store_true", help="rebuild even if the state is fresh")
    p.set_defaults(fn=lambda a: prepare(a.force, a.verbose))

    p = sub.add_parser("run", help="launch EXPANCE (networked unless --offline)")
    p.add_argument("--offline", action="store_true", help="do not plug in the ethernet adapter")
    p.add_argument("--no-assets", action="store_true",
                   help="do not send assets/EXPASSET.8xv (built-in shapes only)")
    p.add_argument("--keys", help="comma list: key | key+key:frames | wait:frames, e.g. 'enter,wait:60,up:30'")
    p.add_argument("--settle", type=float, default=1.0, help="seconds to run after launch (default 1)")
    p.add_argument("--seconds", type=float, default=0, help="seconds to run after the keys")
    p.add_argument("--screenshot", help="save a PNG at the end (e.g. /out/run.png)")
    p.add_argument("--fast", action="store_true", help="do not pace networked runs to the wall clock")
    p.add_argument("--save-state", help="save a .cebox state at the end (open it later via MCP)")
    p.set_defaults(fn=cmd_run)

    p = sub.add_parser("capture", help="run a scripted scenario and save screenshots/GIF")
    p.add_argument("--every", type=int, default=0,
                   help="emulator frames between recorded screenshots (overrides the "
                        f"scenario; default {RECORD_EVERY} = 10 a second)")
    p.add_argument("scenario", help="name in harness/scenarios/ or a path to a .json")
    p.add_argument("--out", help="output dir (default /out/<date>-<scenario>)")
    p.add_argument("--no-assets", action="store_true",
                   help="do not send assets/EXPASSET.8xv (built-in shapes only)")
    rt = p.add_mutually_exclusive_group()
    rt.add_argument("--realtime", dest="realtime", action="store_true", default=None,
                    help="pace emulation to the wall clock (default: on when the scenario is networked)")
    rt.add_argument("--fast", dest="realtime", action="store_false",
                    help="run emulation flat out")
    p.set_defaults(fn=cmd_capture)

    p = sub.add_parser("screenshot", help="screenshot the home screen of the base state")
    p.add_argument("path")
    p.set_defaults(fn=cmd_screenshot)

    p = sub.add_parser("list", help="list scenarios")
    p.set_defaults(fn=cmd_list)

    args = ap.parse_args(argv)
    try:
        args.fn(args)
    except HarnessError as e:
        print(f"expance-harness: error: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
