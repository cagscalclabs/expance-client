# ExpanCE emulator harness

Runs the ExpanCE client in [CEbox](https://cebox.alessiodam.dev) (headless TI-84 Plus CE)
inside Docker. The emulated calculator is networked to the `server` container. You can
drive it by script (screenshots and GIFs) or over MCP.

```
host                                   docker (one network namespace)
----                                   -------------------------------------------
tools/emu.sh ── docker compose ──▶ server   (python, listens on :7470)
                                   cebox    (network_mode: service:server)
                                     └─ cebox serve/mcp ─ emulated CE
                                          └─ USB CDC-ECM ethernet, built-in NAT
                                               calc 10.0.2.15 ─▶ 10.0.2.2:7470
                                               = 127.0.0.1:7470 in the shared netns
                                               = the server
```

The NAT maps 10.0.2.2 to 127.0.0.1 in the container's network namespace. The
cebox container shares that namespace with the server container, so the client
connects to **10.0.2.2:7470**. No TAP device and no `--privileged` are needed.

## Files

| Path | What |
|---|---|
| `harness/Dockerfile` | `expance-cebox:dev` = `lwip-cebox:latest` + Pillow + the `expance-harness` shim |
| `harness/expance_harness.py` | Driver that runs inside the container (stdlib Python, Pillow optional) |
| `harness/scenarios/*.json` | Scripted capture scenarios |
| `harness/.state/` | Saved CEbox states (gitignored) |
| `tools/emu.sh` | Host wrapper around `docker compose` |
| `.mcp.json` | Registers the `cebox` MCP server (the same file is in the server repo) |
| `../expance-server/compose.yaml` | Services `server` (default) and `cebox` (profile `emu`) |

The shim at `/usr/local/bin/expance-harness` runs `/client/harness/expance_harness.py`
from the mounted repo, so you can edit the harness without rebuilding the image.

## Mounts and environment (compose `cebox` service)

| Host (env var, default) | Container |
|---|---|
| `EXPANCE_ROM` = `/Users/acagliano/Tools/tistuff/ti84pce_5.4.0.0034.rom` | `/rom/ce.rom` (ro) |
| `EXPANCE_LWIP_DIR` = `/Users/acagliano/CEdev/source/lwip-ce/tests/common` | `/lwip` (ro) |
| `EXPANCE_CLIENT_DIR` = `/Users/acagliano/CEdev/source/expance-client` | `/client` |
| `EXPANCE_OUT_DIR` = `/Users/acagliano/Desktop/expance-stuff` | `/out` |

Use the OS 5.4 ROM. With `CE.rom`, `launch` fails with ERROR: SYNTAX in CEbox.

## Commands

```sh
tools/emu.sh build                     # build expance-cebox:dev
tools/emu.sh prepare                   # boot ROM, install lwIP, save harness/.state/base.cebox
tools/emu.sh prepare --force           # rebuild it anyway
tools/emu.sh list                      # list scenarios
tools/emu.sh capture title             # -> ~/Desktop/expance-stuff/<YYYY-MM-DD>-title/
tools/emu.sh capture combat            # shipyard, launch, lasers/rockets, 1P/3P, kill (server first)
EXPANCE_WORLD=galaxy tools/emu.sh capture online   # chart, scan, power, course + warp to another sector
                                       # (needs the full galaxy: the alpha world is one sector)
tools/emu.sh capture assets            # asset pack close up: models and textures in flight
tools/emu.sh capture supplies          # [y=] dock, [y=] supplies: buy, [window] refit, buy max/sell, fire, reload
tools/emu.sh capture orbit             # course to Planet 1, [y=] orbit, look around, [y=] leave orbit
tools/emu.sh capture dogfight          # 90 s closed-loop dogfight against the training drone
tools/emu.sh capture combat --every 3  # record/pilot steps every 3 frames (20/s) instead of 6
tools/emu.sh capture combat --no-assets   # any scenario with the built-in shapes
tools/emu.sh run --keys '1,enter,wait:540,enter:12,wait:120,2nd:60' --seconds 2 --screenshot /out/run.png
tools/emu.sh shot 00-home.png          # home screen of the base state
tools/emu.sh shell                     # bash inside the harness container
tools/emu.sh down                      # stop the server

emu.sh starts the server with training drones on (`EXPANCE_TRAINING_DRONES=1`;
the scenarios fight one) in compose's default world, `alpha`. After captures,
recreate it without them for real players:
`docker compose up -d --force-recreate server` in the server repo.
```

- `prepare` sends `clibs.8xg`, `lwip.8xv`, `lwIPINST.8xp` and `LWIP.*.8xv`, then runs
  `INSTALL` and waits for "Successfully installed". This is the same flow as
  `lwip-ce/tests/common/cebox.py`. It saves `base.cebox`. Later commands reuse that state
  while it is newer than every lwIP release file. After `make dylib` in lwip-ce, the state
  rebuilds itself on the next use.
- `run` and `capture` load the base state and send `bin/EXPANCE.8xp` and any `bin/*.8xv`.
  Next they `usb_attach` the ethernet adapter, unless the run is offline, and then `launch EXPANCE`.
  Files have to go over the link **before** the adapter is plugged in, because CEbox refuses
  link transfers while a USB device is attached.
- `run --keys` takes a comma-separated list. Each item is `key`, `key+key:frames` (keys held
  together for that many frames) or `wait:frames`.
- The harness prints `dbg_printf` output (the `console` RPC) to stdout. `capture` also
  saves it as `console.log` in the output folder.

## Scenarios

A scenario is a JSON object with these fields: `description`, `network` (attach ethernet),
`realtime` (defaults to the value of `network`), `launch` (default true), `send` (default
true), `assets` (send `assets/EXPASSET.8xv` when it exists, default true; `false` or
`--no-assets` runs with the built-in shapes),
`gif` (default true), `gif_frame_ms` and `steps`.

**Realtime pacing.** CEbox emulates much faster than real time, but the server simulates
on the wall clock at 10 ticks/s. Networked runs therefore pace emulation to the wall clock
in 6-frame slices. Without pacing, a whole online scenario finishes in under a second of
server time and nothing moves. Override this with `capture --realtime` or `--fast`, and
`run --fast`.

Steps:

| Step | Meaning |
|---|---|
| `{"seconds": 2}` / `{"run": 120}` | run emulated time (seconds / 60 Hz frames) |
| `{"tap": ["down","enter"], "hold": 6, "gap": 6}` | in-game key taps (key down, run, key up) |
| `{"hold": ["up","left"], "frames": 60, "record_every": 10, "label": "turn"}` | hold keys together; optionally screenshot every N frames |
| `{"record": 60, "every": 6, "label": "x"}` | run and screenshot every N frames (default 6, i.e. 10 a second); a frame identical to the last is dropped and the last one shown longer |
| `{"pilot": 5400, "every": 6, "rockets": true, "speed": 100, "label": "dogfight"}` | fly the ship by reading the screen (below) |
| `{"screenshot": "label", "ms": 500}` | numbered PNG `NNN-label.png` (`ms` = its GIF frame time) |
| `{"wait_for_text": "Done", "frames": 1800, "optional": true}` | wait for OS-font text (fails the run unless optional) |
| `{"press": ["clear"]}` | TI-OS `press` (waits for the OS key loop; **not** for in-game input) |
| `{"attach": true}` / `{"launch": "NAME"}` / `{"save_state": "x.cebox"}` | misc |
| `{"comment": "..."}` | ignored |

**The pilot step** flies the calculator in a closed loop, using only pixels, the way a player
would. It does not read game memory. Each `every` frames it takes a screenshot and finds:

- the red target bracket, or the red edge arrow when the target is off screen;
- the green crosshair;
- the range, read from the target label's glyphs (`GLYPHS`).

Then it acts:

- **Steering:** pulses the arrow keys sized to the error, then waits about 0.4 s for the
  screen to catch up. The calculator reads keys about once per loop, and the network adds lag.
- **Lasers:** holds [2nd] while the bracket is inside the laser mounts' reach and the target
  is within 2.8 km.
- **Rockets** (optional): [mode], [2nd], [mode] every 5 s.
- **Speed:** walks the speed ladder by range: 500 m/s beyond 3 km, 300 beyond 2 km,
  200 beyond 1.2 km, otherwise 100. `speed` is the set speed the step starts at.
- **No target:** taps [alpha].

It writes `pilot.log` (one line per look) to the capture folder. The server's log has the
matching `combat:` line (shots, on target, hits, hit by, kills) when the pilot leaves.

In-game input uses `key` down/up plus `run`, not `press`. `press` waits until TI-OS is
idle in its own key loop, and that never happens while a C program scans the keypad.
`wait_for_text` only matches text drawn in the TI-OS fonts. Text drawn with graphx needs a
screenshot instead.

Scenario key bindings must match the client's input code in `src/`. Change the
scenarios when the bindings change. Each scenario's `keymap` field says which bindings it assumes.

## MCP

`.mcp.json` (in both repos) registers `cebox`:

```sh
docker compose --progress quiet -f /Users/acagliano/Repositories/expance-server/compose.yaml \
  --profile emu run --rm -i -T cebox cebox mcp
```

`-T` disables the TTY so that stdio stays clean JSON-RPC. `-i` keeps stdin open.
`--progress quiet` is required. Without it, compose writes image **build** output
(BuildKit progress) to **stdout** whenever an image has to be built, and that corrupts
the MCP stream. This was verified: the first attempt without the flag sent BuildKit
lines to stdout. Compose
starts `server` first (depends_on). Its progress messages go to stderr, so MCP is not
affected. Inside MCP, paths are container paths:

```
open {state: "/client/harness/.state/base.cebox"}
send_file {paths: ["/client/bin/EXPANCE.8xp"]}
usb_attach {device: "ethernet"}
launch {program: "EXPANCE"}
screenshot {path: "/out/whatever.png"}     # lands in ~/Desktop/expance-stuff
console {}
```

## Rebuilding `lwip-cebox:latest`

`lwip-cebox:latest` exists **only on this machine**. It is not on any registry and its
Dockerfile is not checked in to lwip-ce. (CI installs CEbox in
`lwip-ce/.github/actions/emulator-env` instead.) Its `docker history` shows this build:

```Dockerfile
FROM ubuntu:24.04
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      python3 python3-cryptography python3-scapy iproute2 make openssl ca-certificates iptables \
    && rm -rf /var/lib/apt/lists/*
COPY cebox /usr/local/bin/cebox            # linux/arm64 cebox 0.3.0 binary
RUN mkdir -p /opt/shim && printf '#!/bin/sh\nexit 0\n' > /opt/shim/make && chmod +x /opt/shim/make
```

If the image is lost, rebuild it from the CEbox source in `~/Tools/cebox-src/CEbox`:

```sh
# 1. build a Linux cebox binary (in a rust container, for the docker arch)
docker run --rm -v ~/Tools/cebox-src/CEbox:/src -w /src rust:1 \
  cargo build --release -p cebox   # CLI crate is cli/ (package "cebox")
# 2. put target/release/cebox next to the Dockerfile above and
docker build -t lwip-cebox:latest <that dir>
# 3. then rebuild this image
tools/emu.sh build      # = docker compose ... --profile emu build cebox
```

## Unverified / caveats

- `title`, `combat`, `online`, `assets`, `supplies` and `orbit` were run end to end against
  the 1.3 client and server on 2026-12-20. The client draws all its text with graphx, so
  `wait_for_text` cannot see in-game text and the scenarios use fixed timed waits
  (about 10 s for the handshake) instead.
- The emulator state is identical on every run, so the client always picks the same
  default callsign (`PILOTnn`). `emu.sh capture` drops `PILOTnn` records from the dev
  server's `designs.json` and restarts it first, so every capture starts from a fresh
  pilot (15,000 credits, Patrol, empty hold). Run one capture at a time: two at once
  share the callsign and the second is rejected.
- `combat`'s aim nudges are open-loop; the drone moves, so the laser mounts' 12°
  swivel onto the selected target is what makes the laser hits reliable.
- When Pillow is missing, no GIF is made. `frames.json` lists the PNGs and their frame
  times so that a GIF can be built on the host.
