#!/usr/bin/env bash
# Build <scenario>.mp4 from a capture folder, using the per-frame timing in
# frames.json (each frame shown for its recorded duration, min 33 ms: dense recordings play at their real rate),
# upscaled 3x with nearest-neighbour so pixel text stays crisp.
#
#   tools/mkvideo.sh ~/Desktop/expance-stuff/2026-12-20-combat
set -euo pipefail
dir="${1:?usage: mkvideo.sh <capture folder>}"
FFMPEG="${FFMPEG:-$(command -v ffmpeg || echo /opt/homebrew/bin/ffmpeg)}"
[ -f "$dir/frames.json" ] || { echo "mkvideo.sh: no frames.json in $dir" >&2; exit 1; }
name="$(basename "$dir" | sed 's/^[0-9-]*-//')"
list="$(mktemp)"
trap 'rm -f "$list"' EXIT
python3 - "$dir" "$list" <<'PY'
import json, os, sys
d, out = sys.argv[1], sys.argv[2]
fr = json.load(open(os.path.join(d, "frames.json")))
with open(out, "w") as f:
    for e in fr:
        f.write(f"file '{os.path.abspath(os.path.join(d, e['file']))}'\n")
        f.write(f"duration {max(33, int(e.get('ms', 100))) / 1000:.3f}\n")
    f.write(f"file '{os.path.abspath(os.path.join(d, fr[-1]['file']))}'\n")
PY
"$FFMPEG" -y -loglevel error -f concat -safe 0 -i "$list" \
  -vf "scale=960:720:flags=neighbor,fps=30,format=yuv420p" \
  -c:v libx264 -crf 18 -movflags +faststart "$dir/$name.mp4"
echo "mkvideo: $dir/$name.mp4"
