#!/bin/sh
# Optional: check this repo's PROTOCOL.md is byte-identical to a server
# checkout's copy (the server's PROTOCOL.md is authoritative).
#   tools/check_protocol.sh path/to/expance-server   (or set EXPANCE_SERVER_DIR)
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
server=${1:-${EXPANCE_SERVER_DIR:-}}
if [ -z "$server" ]; then
    echo "check_protocol: skipped (give a server checkout: check_protocol.sh <dir>)"
    exit 0
fi
if [ ! -f "$server/PROTOCOL.md" ]; then
    echo "check_protocol: $server/PROTOCOL.md not found" >&2
    exit 2
fi
if diff -u "$server/PROTOCOL.md" "$here/PROTOCOL.md"; then
    echo "PROTOCOL.md matches $server/PROTOCOL.md"
else
    echo "check_protocol: PROTOCOL.md differs from the server copy" >&2
    exit 1
fi
