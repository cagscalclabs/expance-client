# expance-client

TI-84 Plus CE client for **ExpanCE**, a multiplayer space combat and
exploration game. You design a ship in the shipyard, fly it in 3-D (third
person or cockpit) through a continuous 256 x 256 galaxy of sectors, fight Vex
raiders with lasers and rockets, dock at Waypoint stations, manage your
generator's power budget, and fly at sublight or warp (2^N c). The
server does the 3-D projection and sends ready-to-draw primitives; the
calculator draws them and the HUD. The authoritative game server is a
separate project, [expance-server](https://github.com/cagscalclabs/expance-server);
ship design and damage rules are in its `SHIPS.md`.

- `PROTOCOL.md` is the wire protocol (TCP 7470, little-endian framing).
  Versions are X.Y: Y goes up with every private change, X on a formal release.
  It must stay byte-identical to the server's copy (the server's is
  authoritative); with a server checkout at hand,
  `tools/check_protocol.sh <server dir>` compares them.
- Written in C with the CE toolchain, graphx, keypadc and the lwIP-CE
  networking library (loaded dynamically as the `LWIP` library).

The [pilot's guide](https://cagscalclabs.github.io/expance-client/) covers
installing, every key and every module. It is `docs/`, a copy of the public
server's Help page; `tools/helpsite.py` in the server's repository writes it:

```sh
python3 tools/helpsite.py <client dir>/docs --site https://expance.apps.cagscalclabs.net \
    --host expance.apps.cagscalclabs.net --port 20002
```

## Build

```sh
export PATH=$HOME/CEdev/bin:$PATH
make                                                # "New server" starts as the public server
make EXPANCE_HOST=192.168.1.20 EXPANCE_PORT=7470    # ... as another one
make TEST_BUILD=1                                   # ... as 10.0.2.2:7470, the emulator's host
make COMPILER=clang                                 # any of the above with ez80-clang instead of gcc
```

The default compiler is [gcc-ez80](https://github.com/cagscalclabs/gcc-ez80)
(install it into CEdev and apply its makefile patch, as its README says;
without the patch CEdev ignores `COMPILER` and uses clang). It makes this
program about 14 % smaller than ez80-clang at `-Oz` and about 6 % faster per frame in the emulator, so releases are
built with it. Both compilers must keep building the client.

The latest development build is published as the `expance-dev` prerelease
on GitHub, built with ez80-gcc by `.github/workflows/expance-dev.yml` (the
same as a plain `make`). It is rebuilt only when a push
to `main` touches something that goes into the program (`src/`, the
makefile, the icon or the build setup), and the tag moves only if the new
8xp differs from the published one; its notes name the commit it was built
from. `.github/scripts/build-dev.sh` does the same build on any Linux
x86-64 machine, with the versions pinned in `.github/ci-versions.env`.

A new server starts out as the public one, `expance.apps.cagscalclabs.net`
port `20002`. Players can type any other over it, and the last five they
connected to stay in the list.

## Install on a calculator or emulator

1. Install the CE C libraries (`clibs.8xg`: LibLoad, graphx, keypadc, ...).
2. Install lwIP-CE: send `lwip.8xv`, `lwIPINST.8xp` and every `LWIP.*.8xv`, run
   `INSTALL`, and wait for "Successfully installed". The files come with an
   lwIP-CE release.
3. Send `bin/EXPANCE.8xp` (it goes to archive) and run `EXPANCE`. A session
   needs about 16 KB of free RAM for the temporary sprite pool AppVar
   (`EXPSPR`); keep big variables archived.

`EXPANCE` links against the `LWIP` library, so LibLoad refuses to start it
when lwIP-CE is not installed. Play also needs
a USB Ethernet adapter, or the emulated one in CEbox (`usb_attach`
`device:"ethernet"`). In CEbox the calculator gets 10.0.2.15 by DHCP, and
10.0.2.2 is the host side of the emulator's network, which `TEST_BUILD=1`
prefills.

## Screens and controls

| Screen | Keys |
|--------|------|
| Title | Up/Down + Enter, or **1** connect, **2** quit; Clear quits |
| Servers | Up to five servers you connected to, most recent first, then **+ New server**. Up/Down choose, Enter opens the connect form with that server, **Del** forgets the highlighted server, Clear goes back |
| Connect | Up/Down switch field (host / port / callsign); Alpha switches letters and digits (the port takes digits only); Del erases; Clear empties the field, or goes back when it is already empty; Enter connects. A new callsign, on a server with sign-in, asks for the code again and renames your pilot |
| Hailing (connecting) | Clear cancels |
| Shipyard | **Up/Down** pick a row (template, hull frame, then the slots of one section); **+/−** go to the next section; **Left/Right** change the row (slots only offer parts allowed in that section); **Del** empties a slot; **Alpha** (in a docked refit) adds a slot: pick the section, **Enter** orders it (a hardpoint kit from the hold plus plates of the frame's alloy, 60 s, with the time left shown here; the new slot then appears), and **Alpha**, **Del** stops that work; **Enter** commissions and launches; **Clear** signs off. The header shows your credits and what launching would cost (added parts at full price) or refund (removed parts at 50%); stats and the server's verdict update as you edit |
| Flight | **Arrows** pitch (Up = nose up) and yaw, **4/6** roll, **+/−** set speed (sublight ladder up to the engine's rating; in warp, the factor in 0.1 steps), **×** engage/drop warp (it starts at factor 1; hold **+** to go faster), **Window** systems (the workshop; refit while docked), **÷** all stop (also drops warp), **2nd** fire the selected weapon group (only the mounts with a target in their arc; after a screen change, only once it has been released), **Mode** next weapon group, **X,T,θ,n** engage: lock the next contact and follow it in the combat mode (again to disengage; the lock stays), **1/2/3** combat mode, kept until changed (the HUD shows it): **1** ATK Z80 turns the selected weapon to bear, **2** ATK eZ80 leaves the steering to you and selects the strongest weapon with the target in its arc (none if nothing bears; **2nd** fires every weapon that bears), **3** DEFENSE turns the strongest shield facet toward the enemy. Engaged, steering overrides the turn while held and **+/−**/**÷** take the throttle, without letting go, **Apps** one target or several (a sensor array's Targeting upgrade: 2 or 3 enemies locked at once; with more than one, only ATK eZ80 and DEFENSE), **(** shares the shields' charge equally between all sides, **)** keeps it on the sides facing the locked ships, following them until **(**, **.** point defense on or off (lasers with the Efficiency upgrade shoot down incoming rounds by themselves), **Alpha** fire at will (5 PU: every weapon with the locked hostile in its firing arc empties its magazine or volley at it), **Sto→** film the battle just over (the server offers it for 30 s after a fight ends; the film appears on the server's World Map page), **Math** scan the locked ship (a roll against its sensors; once it has worked, **Math** opens its shields and modules, and closes them), **Zoom** first/third person, **Graph** map, **Trace** power, **Y=** dock at a station or orbit a planet when in range (again to leave orbit; while docked it opens the station's supplies), **Clear** sign off (sends BYE) |
| Map: sector chart (**Graph**) | **Up/Down** pick a body, **+/−** zoom (60 km to 40000 light-seconds), **Left/Right** turn the pages Sector, Tactical, Missions, PDA, **Enter** plots an autopilot course to the body, **Alpha** jumps to it with a QI Drive fitted, **2nd** long-range scan, **Del** cancels the course, **Mode** galaxy grid, **Trace** power, **Graph** or **Clear** back to flight. In flight a line above your gas says what the mission needs next, and a cyan mark in the view (an arrow when it is out of sight) shows where; the patrol's mark is yellow |
| Map: Tactical (**Left/Right** on the chart) | Ships in sensor range, labelled **Enemy** (red), **Neutral** (white), **Player** (violet: any other pilot; light red once they attacked you) and **Ally** (light green: a member of your starbase, or who flies with you by treaty) with range and hull. **Up/Down** pick a ship, **Math** scans the locked ship, **Alpha** turns your cloaking device on or off (if one is fitted), **Enter** lock it and set an intercept (the autopilot chases it and holds 2.5 km off), **X,T,θ,n** lock and engage it (follow it in the combat mode, inside the selected weapon's full-damage range; **X,T,θ,n** in flight disengages), **2nd** long-range scan, **+/−** zoom, **Del** cancels the course, **Left/Right** turn the pages, **Graph** back to flight. A Vex turning hostile flashes "HOSTILE CONTACT" in flight |
| Map: Missions (**Left/Right** on the chart) | Your patrol, your planet mission, and what the planet you orbit offers (or which planets have work). **Up/Down** pick a line, **Enter** takes an offer, or sets the course a mission needs next, **Del** twice gives a planet mission up, **Left/Right** turn the pages, **Graph** or **Clear** back to flight |
| Map: PDA (**Left/Right** on the chart) | The intel you have from planet missions that pay in it. **Up/Down** turn from one clue to the next, **Left/Right** turn the pages, **Graph** or **Clear** back to flight |
| Map: galaxy grid | Shows the sectors you have been in; the rest are "Not charted". **Arrows** move the cursor (Up = +y), **Enter** plots a course to that sector's centre (the autopilot warps on long legs), **Alpha** jumps there with a QI Drive, **2nd** scan, **Mode** back to the chart |
| Power (**Trace**) | Shows the reactor gas aboard and how long it lasts (ships with a fusion reactor). **Up/Down** pick a system, **+/−** its level 0–10 (life support is fixed), **Enter** all to full (10), **÷** all stop, **Graph** map, **Trace** or **Clear** back to flight. When demand exceeds the generator and the capacitor together the ship suffers a **power failure**: everything but life support goes down (no shields, weapons, steering or thrust; it drops out of warp and coasts) until the capacitor is back at 25 %. The HUD shows POWER FAILURE. A damaged or overheated generator makes less |
| Station (**Y=** while docked) | Tabs, **Left/Right**. At a Waypoint: Buy, Sell, Vault, Refit; at your own station: Vault, Refit, Base Inv, Base Build. **Up/Down** pick a row, **+/−** change an amount, **Enter** does it (nothing is bought, sold or moved before), **Del** empties the row, **Stat** opens a module's page on Base Build, **Y=** or **Clear** back. Stations pay back half the price. Modules are fitted into a free slot as soon as you buy them; a launcher loads its rounds from the hold. The free **practice drone** launches ahead of you, locked as your target, once you are 3 km clear of the station, and when the practice ends your ship is restored exactly as it launched |
| Console (**Log** in flight) | The last 64 lines of chat, alerts and server messages (not the hits), over the flight view, which goes on. **Up/Down** scroll a line, **Left/Right** a page, **Log** or **Clear** closes it |
| Systems (**Window** in flight) | Every part's alloy and health and the workshop job (with how many more are queued; a slot being added shows in the shipyard instead). **Up/Down** pick a row (the hull, then each part), **+/−** the alloy to rebuild it in, **Enter** repair, **2nd** rebuild, **Del** stop the current job, **Stat** the part's stats, **Alpha** the cargo hold, **Window** refit (docked) or back, **Clear** back. Orders queue on the server and run in the background: leave the screen and fly on, and the console says when each one is done. Docked, they also go on while you are signed off |
| Cargo hold (**Left/Right** on Systems) | What is in the hold, docked or in space: each item's unit mass, total mass and count, and "Hold 1.2 t of 10.0 t". Rounds already in a launcher are not counted. **Up/Down** scroll, **Left/Right** or **Clear** back to Systems, **Window** back to flight |
| Part (**Stat** on Systems) | The part's health, hit points, alloy, how much of each kind of damage reaches it, and its numbers (damage, range, magazine, shield pool...). **Up/Down** pick an upgrade or, for a launcher, a round it can fire; **Enter** orders the upgrade (docked; credits, or stealth points for a cloaking device, and station time, up to level 3, or more with Advanced training) or loads that round. **Stat** or **Clear** back |
| Notice (disconnect or reject) | Enter returns to the connect screen; Clear returns to the title |
| Server notice (popup) | A message box from the server (for example about custom assets) over the shipyard or flight view; Enter or Clear closes it. The session keeps running underneath |

Text entry uses the TI alpha legends: Math=A, Apps=B, Prgm=C, and so on through
2=Z. In letter mode `0` types a space and `.` types `:`. In digit mode the
digits type themselves, `.` is `.`, `,` is `:`, and `(-)` is `-` in both modes.
A server that answers with WELCOME is saved, along with your callsign, in
the AppVar `EXPSAVE` (archived when the program exits). The save is TLV:
the magic `ExpanCESAVE`, then `{u8 tag, u8 len, value}` entries (1 version,
2 callsign, 3 a `host:port` server, repeated, most recent first). Unknown
tags are skipped, so later versions can add fields (`src/save.h`).

The flight HUD, from left to right:

| Where | Shows |
|-------|-------|
| Left | Damage diagram (nose up: fore, port / top / bottom / starboard, aft; colour is structure, border is heat, an orange bar means the armor is gone) inside the shield ring: electric blue, then yellow, orange and red as it drains, a dim line when it is down, nothing without an emitter. Each piece is the shield covering that section (the upper corners are the top's, the lower the bottom's); one emitter colours the whole ring |
| Battery | The capacitor's charge, filling upward; red below 20 % |
| Status icons | Two rows, each icon in a fixed place. Top: the combat mode (Z: ATK Z80, eZ: ATK eZ80, a shield: DEFENSE; grey until engaged), the shields' charge (an even ring: shared; bright on top: kept toward the locked ships), multi-target (how many are locked), point defense, the cloak (a ghost, yellow until it hides). Bottom: docked / in orbit / autopilot, overheating, gravity (yellow from 66 %, red from 90 %) or a collision ahead, power short or failed |
| Middle | A box for each type of weapon that is switched on, the selected one outlined in white (up to six; of more, five, and arrows to the others). On top a bar with a part for each weapon of the type, coloured by state: green OK, orange damaged, yellow overheated, purple scrambled, red knocked out; the box is tinted for the best of them. Then the icon, a line that fills as they recharge, and for launchers the rounds in the magazines and, below, in the cargo hold |
| Speed bar | Speed out of the drive's most, on the scale of the speed steps (an even rise for each); the white mark is the set speed. Cyan at 30 m/s or less, slow enough to dock; blue in warp, where it is the warp factor |
| Right | Radar, forward up |

The bottom of the view shows your credits and sector on the right and, on the
left, the gas in the reactor's tank ("Gas 87%"): orange from 25%, red from 10%,
green while collecting. A ship without a fusion reactor has none. Spare gas in
the cargo hold is not counted; the Power screen has it all.

Hits are logged as "Laser hit, fore", "Rocket hit, port" or "Shield hit,
top", folded with a count while they keep coming, in red; hits you land
("You hit: laser, port") are light blue, and alerts orange. An alert (a
contact turning hostile, a round homing on you) also flashes across the top
of the view. The crosshair turns red while the selected weapon has a firing
solution: the lasers can swivel onto your locked target, or a launcher
would lock a round on. When a fight goes quiet for 10 s, with no hostile left
in sensor range, the server sends a summary: time, shots, hits and accuracy, damage dealt and taken, kills.

The server sends 16 views a second. Between them the client pans the last
view while you steer (turn prediction, from the turn rate the server
reports), so the picture answers the arrows at once instead of a round
trip later. Each input carries the calculator's clock, and the server
replays your key presses with their exact timing, so network delays change
when your ship turns but never how far. Each view says which of your inputs
it reflects, so the client knows exactly what the view shows and pans only
by what you have turned since. Map distances are in
light-seconds, written "lt-sec".

While your ship is destroyed, the flight view shows "SHIP LOST" until the
server sends a respawn. The flight view stops acknowledging VIEW frames while
the map or power screen is open, so the server sends at most one per second
then.

## Custom assets (`EXPASSET` AppVar)

Without a pack, the server draws its **default art set**: original ships,
station, planets, stars, asteroids and nebulae, generated in code and
released as CC0 (`expance-server/DEFAULT_ART.md`).

A pack customises exactly two things: **your own ship** and **your
colours**. Stations, stars, planets, asteroids, nebulae and the Vex are
always the default art (pack entries for anything else are skipped on the
calculator and refused by the server).

If the AppVar `EXPASSET` exists, `EXPANCE` loads it at start (the title
screen shows how many assets were accepted). The assets are uploaded to the
server after WELCOME (in 1 KB chunks), and the server does the rendering:

- **Your ship** (tag 0): a solid **mesh** (triangles with palette colours),
  a wireframe **model**, or a flat **texture** (up to 64 × 64 palette
  pixels). The server z-buffers and lights a mesh with numpy and sends it as
  a sprite; a wireframe stays lines; a texture is scaled to the ship's size.
- **Palette** (tag 7): up to 236 RGB colours that replace the art palette
  (entries 20 and up) in your own view. The server answers with PALETTE.

### Making your own (`tools/mkship.py`)

`tools/mkship.py` makes the pack from your own files. It is all in that one file, and needs Python 3.9 or
newer with numpy and Pillow (`python3 -m pip install numpy pillow`).

```
python3 tools/mkship.py ship.obj --preview ship.png                 # a 3D model
python3 tools/mkship.py --top t.png --side s.png --front f.png      # pictures of it
python3 tools/mkship.py --flat ship.png --palette mine.gpl          # one flat picture
python3 tools/mkship.py --check EXPASSET.8xv                        # what is in a pack
```

- **Models**: `.obj`, `.stl`, `.glb`, `.gltf`. The game draws at most 64 points
  and 96 triangles; anything bigger is simplified to fit.
- **Pictures**: 16 to 1024 pixels a side, with a transparent or plain
  background. The ship is carved out of the outlines as a solid mesh.
- **Palette**: `.gpl`, `.pal` (JASC), `.act`, `.hex`, `.txt` or `.png`, up to 236
  colours, for your own view. A solid ship's faces use the 20 fixed colours;
  `--color glass=blue` picks one for a material.

It writes `EXPASSET.8xv`, to send to the calculator, and `--preview` draws the
result first. `--help` has the details.

`tools/mkassets.py` builds the test pack (a solid interceptor mesh and a
64-colour palette) into `assets/EXPASSET.8xv`.

**Who sees a pack.** Your custom ship is shown to the other players near
you during your session (in their own colours). Your palette changes only
your own view. Uploads are kept in memory for the connection only, and
public recordings use the default art. When a pack arrives, the server
shows a notice explaining this. A server may hide your ship from others
after a copyright complaint, or refuse your pack under its repeat-infringer
policy (see the policy page on the server's website).

### Sprites

The calculator keeps a 16 KB **sprite pool** (64 slots; a temporary RAM
AppVar, `EXPSPR`, created when a session starts and deleted when it ends) that the server
fills with 4-bit run-length sprites (SPRITE messages): each sprite has a
table of up to 16 palette colours, and its pixels are 4-bit indices into
it. A VIEW then just places slots on the screen. `src/sprite_blit.s` is
the eZ80 assembly blitter. It copies the colour table into a 256-aligned
lookup page, expands literal runs through it, clips every span to the
viewport, writes runs with `ldir`, and draws at 1×, 2×, 4× or 8× (big
objects are rendered at a lower resolution and scaled up here).

The palette has 20 fixed UI colours (HUD and primitives) and a 236-colour
**art palette** that the server sets with PALETTE after WELCOME: its
default ramps, or your pack's palette.

The server de-duplicates sprites by content, so a sprite that does not
change (your ship in the chase view, a planet at the same size) is sent
once and redrawn from the pool. Stars, planets and nebulae carry the
**cache flag**. Their look depends only on their size (and, for a planet,
the view and light direction to within a few degrees), so the server keeps
them resident and evicts other sprites first. Moving or turning
objects are re-rendered as needed, within about 2.4 KB of new sprite data
per frame; past that, an object reuses its previous sprite.

The format (magic `ExpanCEASSETS` and TLV entries) is in `PROTOCOL.md`,
"Assets". Send `assets/EXPASSET.8xv` alongside the program to try a
custom ship.

## Source layout

```
src/main.c      state machine: TITLE -> SERVERS -> CONNECT -> HANDSHAKE -> SHIPYARD -> PLAY
                <-> MAP / POWER, NOTICE, POPUP (server NOTICE)
src/save.c      EXPSAVE: TLV save (callsign, five recent servers)
src/assets.c    EXPASSET loader (validates every TLV), manifest + chunked upload
src/sprites.c   16 KB sprite pool (temporary AppVar EXPSPR): stores SPRITE chunks, checks the 4-bit run-length data
src/sprite_blit.s  eZ80 assembly 4-bit sprite blitter (colour table, clipping, 1x-8x)
src/net.c       lwIP-CE socket lifecycle, 2 KiB RX ring, frame reassembly, TX queue,
                net_send_big for asset uploads larger than the queue
src/proto.c     encode/decode for every PROTOCOL.md message (byte-wise LE parsing,
                VIEW/CONTACTS validated in place)
src/game.c      client world model: catalog, credits, STATUS, SECTOR bodies, POWER,
                VIEW list, contacts, long-range scan cache, course, log
src/shipyard.c  shipyard editor state (templates, frame, slots, debounced DESIGN checks)
src/render.c    graphx double-buffered rendering: title, shipyard, VIEW lists (incl.
                sprites), HUD (speed, capacitor, shields, sections, radar),
                cockpit, sector chart, galaxy grid, power screen
src/input.c     keypadc scanning, flight controls, text entry
src/util.c      clock, PRNG, 64-step quarter-sine table, number/speed formatting
tools/check_protocol.sh   PROTOCOL.md byte-identical to the server's copy
tools/hosttest/run.sh     host build of proto.c: decode simulated server streams
                          (with the test asset pack, sprites, warp and a sector
                          crossing) through the client's own sprite checks, and
                          check the client encoders against the server decoder;
                          save_check.c tests the EXPSAVE parser
tools/hosttest/gen_blit_vectors.py, tools/blittest/
                          on-calculator self-test of sprite_blit.s against a
                          Python reference (see tools/blittest/makefile)
tools/mkship.py           makes a pack from a player's model, pictures and palette
tools/hosttest/check_mkship.py   tests it (run.sh runs it if numpy and Pillow are there)
tools/mkassets.py         builds the test asset pack assets/EXPASSET.8xv
tools/mksplash.py         builds the title screen's nebula and black hole
                          (src/splash_art.c/.h) from the website's backdrop
                          image (needs Pillow and numpy)
```

## Memory notes

- `BSSHEAP_LOW = 0xD06AC6`: lwIP-CE owns the first 6 KiB of the default BSS
  window. This is the same value lwip-ce's examples use.
- lwIP allocates from the program's toolchain heap, which `lwip_start()` sizes
  from `__heap_low`/`__heap_high`, and needs at least 24 KB. The client keeps
  about 26 KB of static data and makes no `malloc` calls, which leaves about
  28 KB of heap (`tools/check_heap.sh`, run by the host tests, fails the build
  below lwIP's floor).
- The 16 KB sprite pool is not static data: it is a temporary RAM AppVar,
  `EXPSPR`, created at the start of a session ("w", resized to 16 KB) and
  deleted at its end. The OS moves RAM variables whenever one is created,
  resized, deleted or archived, so no pointer into it is kept: every access
  reopens it, "r" to draw a sprite and "r+" to store a SPRITE chunk, and
  takes `ti_GetDataPtr` afresh (after a `ti_Seek`: the pointer is at the
  handle's offset). Creating or deleting it can move `EXPASSET`, so the asset
  table is rebuilt after both. The program is built `ARCHIVED = YES`: kept
  in RAM, its compressed copy plus the running program and LibLoad's
  libraries leave only about 3 KB free on a stock calculator.
- All large buffers are static, because the eZ80 stack is tiny. The flight
  view uses no float math: the server sends screen coordinates. Only the
  sector chart uses floats, for at most 32 bodies per frame.
- Assets are read in place from the AppVar (no copy), in RAM or archive.
  The client writes `EXPSAVE` (on WELCOME, when a
  server is forgotten, and archived at exit) and creates and deletes `EXPSPR`. Re-creating it can move
  other RAM variables, so the asset table is rebuilt after every write.
- lwIP is only serviced once per main-loop pass, and the TCP connection does
  not survive passes that stay slow (about 250 ms or more): the receive rate
  collapses and both directions stall within seconds. Keep every frame cheap;
  this is why the server renders models and textures into sprites and the
  calculator only blits them in assembly (~90-130 ms a frame in busy scenes).
  `draw_view` also calls `net_pump()` every 32 primitives, and a pass drains
  the RX ring up to three times. Build with `-DEXPANCE_PROBE` (see
  `src/main.c`) to print loop timing and bytes received on the emulator
  console.
- Every VIEW is acknowledged (VIEW_ACK) once per main-loop pass. The server
  keeps at most three in flight, so the frame rate follows the calculator's draw
  speed and input-to-screen latency stays low.
