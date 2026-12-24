"""Write a realistic server->client byte stream: catalog, the test asset
pack (manifest + chunked upload), launch, sprites, combat, power, long-range scan, then a
course that engages warp and crosses a sector edge."""
import os
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, os.environ["EXPANCE_SERVER_DIR"])
sys.path.insert(0, str(HERE.parent))
from expance_server import panel as PN, physics as PH, protocol as P, ships as SH, session as SS  # noqa: E402
from expance_server.galaxy import LS, SECTOR_HALF, Galaxy  # noqa: E402
from expance_server.sim import Sim  # noqa: E402
from expance_server.protocol import Controls  # noqa: E402
import mkassets  # noqa: E402

out = sys.stdout.buffer
tpl = SH.TEMPLATES[int(sys.argv[1]) if len(sys.argv) > 1 else 0]
sim = Sim(Galaxy(7470), training_drones=True)
pid = sim.add_player("Host")
for m in ([P.Welcome(P.PROTO_MAJOR, P.PROTO_MINOR, pid, 10, 0, "hi"), sim.palette_msg(pid)]
          + SS.catalog_msgs(None)
          + SS.parts_msgs(SH.BLUEPRINTS)     # every blueprint home: the catalog again, all of it
          + [P.Challenge(bytes(range(0xA0, 0xB0))),
             P.Tokens(bytes(range(0xC0, 0xC8)), bytes(range(32)))]):
    out.write(P.encode(m))
st = SH.validate(tpl.design)
out.write(P.encode(SS.design_result(0, True, st, st.price, SH.START_CREDITS, "Design OK.")))

# the test asset pack, as the client would upload it
pack = mkassets.build()
pos, manifest = len(mkassets.MAGIC), []
while pos < len(pack):
    tag, ln = struct.unpack_from("<BH", pack, pos)
    value = pack[pos + 3:pos + 3 + ln]
    pos += 3 + ln
    manifest.append((tag, value[0]))
if sim.set_manifest(pid, manifest):
    out.write(P.encode(P.Notice(0, SS.CUSTOM_ASSETS_TITLE, SS.CUSTOM_ASSETS_NOTICE.format(who=SS.SHARED_LINE, site=SS.NO_SITE))))
pos = len(mkassets.MAGIC)
while pos < len(pack):                   # then every asset, in chunks
    tag, ln = struct.unpack_from("<BH", pack, pos)
    value = pack[pos + 3:pos + 3 + ln]
    pos += 3 + ln
    for ch in P.Asset.chunks(tag, value):
        problem = sim.asset_chunk(pid, ch)
    assert problem is None, (tag, problem)
    if tag == P.AssetTag.PALETTE:
        out.write(P.encode(sim.palette_msg(pid)))
    out.write(P.encode(P.AssetResult(tag, 1, "Asset accepted.")))

sim.launch(pid, tpl.design)
# chat: a pilot's line, the website's (the longest), this pilot's own echo
for m in (P.Chat(0, "ACE", "o7 pilots, Vex at the Moon!"), P.Chat(P.CHAT_WEB, "WEB", "w" * P.MAX_CHAT),
          P.Chat(P.CHAT_OWN, "Host", "on my way")):
    out.write(P.encode(m))


def tick(controls=0, frames=True):
    sim.set_input(pid, 0, int(controls))
    sim.step()
    for m in sim.drain(pid):
        out.write(P.encode(m))
    if frames:
        out.write(P.encode(sim.status_msg(pid)))
        for m in sim.view_msgs(pid):
            out.write(P.encode(m))


sim._cycle_target(sim.ships[pid])   # a plain lock (ACTION 2 engages since 1.17)
for _ in range(3):
    sim.action(pid, P.Action.SPEED_UP)
for t in range(600):
    if t == 200:
        sim.action(pid, P.Action.NEXT_WEAPON)
    if t % 100 == 50:
        sim.action(pid, P.Action.TOGGLE_CAMERA)
    if t == 300:
        sim.set_power(pid, P.System.SHIELDS, 4)
    tick(Controls.FIRE | (Controls.YAW_LEFT if t % 40 < 10 else 0))
    if t % 5 == 0:
        out.write(P.encode(sim.contacts_msg(pid)))
    if t % 50 == 0:
        out.write(P.encode(sim.power_msg(pid)))
sim.request_scan(pid)
out.write(P.encode(sim.sector_msg(pid)))

# fire at will at a hostile in the nose arc (STATUS flags2 0x02), then a
# power failure (flags2 0x01) and the recovery
s = sim.ships[pid]
_v = sim.spawn_vex(s.sx, s.sy, tuple(a + 1500 * f for a, f in zip(s.pos, s.frame.fwd)))
_v.vel, _v.ai_cd = (0.0, 0.0, 0.0), 10 ** 9
s.target = _v.id
s.capacitor = s.hull.stats.capacitor
sim.action(pid, P.Action.FIRE_AT_WILL)
for _ in range(4):
    tick()
_gens = [m for m in s.hull.modules if m.part in SH.GENERATORS]
_hp = [m.hp for m in _gens]
for m in _gens:                          # the reactors knocked out, the capacitor dry
    m.hp = 0.0
s.capacitor = 0.0
for _ in range(3):
    tick()
assert s.blackout
for m, hp in zip(_gens, _hp):
    m.hp = hp
s.capacitor = s.hull.stats.capacitor
for _ in range(3):
    tick()
assert not s.blackout
del sim.ships[_v.id]

# gravity on the sensors (STATUS grav, 1.22): by the sector's heaviest
# planet, where its pull is about a third of what the drive holds (a green
# line); with the power gone it cannot hold anything (255: red, a warning)
_info = sim.galaxy.sector(s.sx, s.sy)
_pl = max((i for i in _info.massive if _info.bodies[i].kind == P.BodyKind.PLANET),
          key=lambda i: _info.bodies[i].mass)
_e = sim.body_pos(_info, _pl)
_r = max(2.0 * _info.bodies[_pl].radius,
         (PH.G * _info.bodies[_pl].mass / (0.3 * sim._accel(s))) ** 0.5)
s.pos, s.vel, s.fall = (_e[0] + _r, _e[1], _e[2]), (0.0, 0.0, 0.0), (0.0, 0.0, 0.0)
s.set_speed, s.course, s.orbit = 0.0, None, None
s.ref = sim.frame_at(s.sx, s.sy, s.pos)
for _ in range(3):
    tick()
assert 0 < sim._grav_status(s)[0] < 66, sim._grav_status(s)
for m in _gens:
    m.hp = 0.0
s.capacitor = 0.0
for _ in range(3):
    tick()
assert sim._grav_status(s)[0] >= 90
for m, hp in zip(_gens, _hp):
    m.hp = hp
s.capacitor = s.hull.stats.capacitor
s.vel, s.fall = (0.0, 0.0, 0.0), (0.0, 0.0, 0.0)
for _ in range(3):
    tick()
assert not s.blackout

# [y=] at the station: PANEL screens (in space: the station screen for
# empty space; docked: the tabs, a cart filled and bought, the hold)
def panel(key, tab=0, row=0, text="", which=P.PanelId.STATION):
    r = sim.panel_op(pid, P.PanelOp(which, tab, row, key, text))
    if r is not None:
        out.write(P.encode(r))
    return r
s = sim.ships[pid]
out.write(P.encode(PN.space_panel(sim, s)))
panel(P.PanelKey.OPEN, which=P.PanelId.CARGO)
_info, _idx, _station = sim.galaxy.nearest_station(s.sx, s.sy)
_at = sim.body_pos(_info, _idx)              # (where it has moved to by now)
s.pos = (_at[0] + _station.radius + 100, _at[1], _at[2])
s.vel, s.set_speed, s.course = (0.0, 0.0, 0.0), 0.0, None
sim.action(pid, P.Action.DOCK_ORBIT)        # [y=]: dock
tick()
assert s.docked == _idx
_p = panel(P.PanelKey.OPEN, 0xFF)
_r = next(i for i, r in enumerate(PN._rows(sim, pid)) if r.cells.startswith("Homing rocket"))
for _ in range(5):
    panel(P.PanelKey.ADD, 0, _r)
panel(P.PanelKey.SUB, 0, _r)
panel(P.PanelKey.ENTER, 0, _r)                  # bought 4
for _i in range(0, len(PN._rows(sim, pid)), 3):
    panel(P.PanelKey.SELECT, 0, _i)             # scrolled through
for _t in (1, 2, 3):
    panel(P.PanelKey.TAB, _t)
panel(P.PanelKey.ENTER, 3, 0)                   # Refit: open the shipyard
panel(P.PanelKey.CLOSE)
# [window] systems: buy plates, rebuild a part (docked: 4x), stop, repair refused docked
s.cargo.clear()
s.cargo.update({SH.ItemId.STEEL: 3, SH.ItemId.TITANIUM: 100, SH.ItemId.DURASTEEL: 1})
_fight, sim.players[pid].fight = sim.players[pid].fight, None
_sec, _slot, _ = next(iter(s.design.parts()))
for op, sec, slot, alloy in ((0, 0, 0, 0), (2, int(_sec), _slot, 1), (0, 0, 0, 0), (3, 0, 0, 0),
                             (1, 0xFF, 0, 0), (2, 0xFF, 0, 2), (2, 0xFF, 0, 1), (0, 0, 0, 0),
                             (3, 0, 0, 0)):     # hull: durasteel refused, titanium frame, stop
    out.write(P.encode(sim.systems(pid, op, sec, slot, alloy)))
out.write(P.encode(sim.systems(pid, 2, int(_sec), _slot, 1)))   # a build left running
# [stat]: every part's PART, an upgrade, a launcher's rounds, a hardpoint queued
for _ps, _pl, _p in s.design.parts():
    out.write(P.encode(sim.systems(pid, 4, int(_ps), _pl)))
_w0 = s.weapons[0]
out.write(P.encode(sim.systems(pid, 5, _w0.section, _w0.slot, 1)))     # damage +1
_ln = next((w for w in s.weapons if w.munition), None)
if _ln is not None:
    out.write(P.encode(sim.systems(pid, 6, _ln.section, _ln.slot, 2)))     # wrong family
    out.write(P.encode(sim.systems(pid, 6, _ln.section, _ln.slot,
                                   SH.munitions_for(_ln.tech.family)[-1])))
s.cargo.update({SH.ItemId.HARDPOINT_KIT: 1, SH.ItemId.STEEL: 40})
out.write(P.encode(sim.systems(pid, 7, 2, 0, 0)))
out.write(P.encode(sim.systems(pid, 0, 0, 0, 0)))
out.write(P.encode(sim.systems(pid, 4, 9, 0, 0)))                     # no such section
sim.players[pid].fight = _fight
tick()
sim.action(pid, P.Action.SPEED_UP)          # undock

# [y=] near a planet: orbit (STATUS flag 0x40), a few seconds, then leave
_pl = next(b for b in sim.galaxy.sector(s.sx, s.sy).bodies if b.kind == P.BodyKind.PLANET)
s.pos = (_pl.pos[0] + 3 * _pl.radius, _pl.pos[1], _pl.pos[2])
s.vel, s.set_speed = (0.0, 0.0, 0.0), 0.0
sim.action(pid, P.Action.DOCK_ORBIT)
assert s.orbit is not None
for _ in range(30):
    tick()
sim.action(pid, P.Action.DOCK_ORBIT)

# a long course: warp, sector crossing, sprites along the way
# fixture: start the cruise 600 ls short of the +x edge so warp 2 gets there
s = sim.ships[pid]
sx, sy = s.sx, s.sy
s.pos = (SECTOR_HALF - 600 * LS, 0.0, 0.0)
sim.set_course(pid, sx + 1, sy, 0xFF)
for t in range(30000):
    tick(frames=t % 20 == 0)
    if t % 200 == 0:
        out.write(P.encode(sim.power_msg(pid)))
        out.write(P.encode(sim.contacts_msg(pid)))
    if (s.sx, s.sy) != (sx, sy):
        for _ in range(30):  # a few full frames in the new sector
            tick()
        break
else:
    sys.exit("gen_stream: the course never left the home sector")

# the alpha world's chart: every body named (SECTOR 1.11)
_alpha = Sim(Galaxy(7470, "alpha"))
_apid = _alpha.add_player("Host")
_alpha.launch(_apid, tpl.design)
out.write(P.encode(_alpha.sector_msg(_apid)))
