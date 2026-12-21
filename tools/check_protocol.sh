#!/bin/sh
# Verify this repo's PROTOCOL.md is byte-identical to the server's copy
# (the server repo's PROTOCOL.md is authoritative).
#   tools/check_protocol.sh [path/to/expance-server]
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
server=${1:-${EXPANCE_SERVER_DIR:-$HOME/Repositories/expance-server}}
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
