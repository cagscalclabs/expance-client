#!/bin/sh
# lwIP-CE refuses to start ("lwIP start failed") unless the heap left between
# the end of .bss and BSSHEAP_HIGH is at least its 24 KB floor. Every static
# buffer added to the client eats into that margin; this reads bin/EXPANCE.map
# and fails when the margin is gone (warns below 256 bytes).
set -e
MAP="${1:-$(dirname "$0")/../bin/EXPANCE.map}"
FLOOR=24576
[ -f "$MAP" ] || { echo "check_heap: no $MAP (run make first)" >&2; exit 1; }
low=$(awk '/BSSHEAP_LOW = /{print $1; exit}' "$MAP")
high=$(awk '/BSSHEAP_HIGH = /{print $1; exit}' "$MAP")
bss=$(awk '$1==".bss" && NF==3 && $2 ~ /^0x/ {print $3; exit}' "$MAP")
heap=$(( high - low - bss ))
margin=$(( heap - FLOOR ))
echo "check_heap: bss $((bss)) bytes, heap $heap bytes, margin $margin over lwIP's $FLOOR"
[ "$margin" -ge 0 ] || { echo "check_heap: FAIL: lwIP will not start" >&2; exit 1; }
[ "$margin" -ge 256 ] || echo "check_heap: warning: under 256 bytes of margin" >&2
