#!/bin/sh
# Regenerate the host-test fixtures from an expance-server checkout (only
# needed when the protocol, the sprite format or the starter ships change):
#   fixtures/stream0..3.bin.gz  server->client streams, one per starter template
#   fixtures/enc.bin         the frames the client's encoders must produce
#   blit_vectors.h           sprite blitter cases (also used by tools/blittest)
#   tools/hosttest/regen.sh path/to/expance-server
set -e
[ -n "${1:-}" ] || { echo "usage: regen.sh <expance-server checkout>" >&2; exit 2; }
EXPANCE_SERVER_DIR=$(cd "$1" && pwd); export EXPANCE_SERVER_DIR
cd "$(dirname "$0")"
for t in 0 1 2 3; do       # (through a file: a pipe would hide a failed generator)
    python3 gen_stream.py $t > /tmp/expance_gen_stream.bin
    gzip -9n < /tmp/expance_gen_stream.bin > fixtures/stream$t.bin.gz
done
python3 check_enc.py --write
python3 gen_blit_vectors.py
ls -l fixtures blit_vectors.h
