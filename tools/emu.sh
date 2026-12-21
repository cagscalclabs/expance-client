#!/usr/bin/env bash
# Host wrapper for the ExpanCE emulator harness (CEbox in Docker, networked to
# the server container). See harness/README.md.
#
#   tools/emu.sh build                 build the expance-cebox:dev image
#   tools/emu.sh prepare [--force]     install lwIP into the ROM, save harness/.state/base.cebox
#   tools/emu.sh run [harness args]    launch EXPANCE (server started first)
#   tools/emu.sh capture <scenario>    scripted screenshots/GIF -> ~/Desktop/expance-stuff/<date>-<scenario>/
#                                      (starts from a fresh test pilot; run one capture at a time)
#   tools/emu.sh list                  list scenarios
#   tools/emu.sh shot <name.png>       home-screen screenshot of the base state -> expance-stuff/
#   tools/emu.sh mcp                   CEbox MCP server on stdio (what .mcp.json runs)
#   tools/emu.sh shell                 bash in the harness container
#   tools/emu.sh down                  stop the server container
set -euo pipefail

CLIENT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export EXPANCE_CLIENT_DIR="${EXPANCE_CLIENT_DIR:-$CLIENT_DIR}"
# scenarios such as combat expect a Vex training drone next to the new ship
export EXPANCE_TRAINING_DRONES="${EXPANCE_TRAINING_DRONES:-1}"
SERVER_DIR="${EXPANCE_SERVER_DIR:-$HOME/Repositories/expance-server}"
COMPOSE=(docker compose -f "$SERVER_DIR/compose.yaml" --profile emu)

die() { echo "emu.sh: $*" >&2; exit 1; }
[ -f "$SERVER_DIR/compose.yaml" ] || die "no compose.yaml in $SERVER_DIR (set EXPANCE_SERVER_DIR)"
mkdir -p "${EXPANCE_OUT_DIR:-$HOME/Desktop/expance-stuff}"

harness() { "${COMPOSE[@]}" run --rm -T cebox expance-harness "$@"; }
server_up() { "${COMPOSE[@]}" up -d --wait server >/dev/null 2>&1 || "${COMPOSE[@]}" up -d server; }
# Captures start from a fresh test pilot: drop the records of test-build
# callsigns (PILOTnn) from the dev server's pilot file and restart it, so
# credits and cargo spent by one scenario do not change the next.
fresh_pilots() {
  server_up
  "${COMPOSE[@]}" exec -T server python3 -c '
import json, re
p = "/data/designs.json"
try:
    d = json.load(open(p))
except (OSError, ValueError):
    raise SystemExit
keep = {k: v for k, v in d.items() if not re.fullmatch(r"pilot\d\d", k)}
if keep != d:
    json.dump(keep, open(p, "w"), indent=1, sort_keys=True)
' && "${COMPOSE[@]}" restart server >/dev/null 2>&1 && server_up
}

cmd="${1:-help}"; shift || true
case "$cmd" in
  build)    "${COMPOSE[@]}" build cebox ;;
  prepare)  harness prepare "$@" ;;
  run)      server_up; harness run "$@" ;;
  capture)  [ $# -ge 1 ] || die "usage: emu.sh capture <scenario>"; fresh_pilots; harness capture "$@" ;;
  list)     harness list ;;
  shot)     harness screenshot "/out/${1:-home.png}" ;;
  mcp)      exec docker compose --progress quiet -f "$SERVER_DIR/compose.yaml" --profile emu run --rm -i -T cebox cebox mcp ;;
  shell)    server_up; exec "${COMPOSE[@]}" run --rm -it cebox bash ;;
  down)     "${COMPOSE[@]}" down ;;
  help|-h|--help) sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//' ;;
  *) die "unknown command '$cmd' (try: emu.sh help)" ;;
esac
