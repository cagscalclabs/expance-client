#!/bin/sh
# Host build of the client's real proto.c, against the fixtures in
# fixtures/ (regenerate them with regen.sh from a server checkout):
#  1. decode simulated server streams (one per starter template), which
#     include the test asset pack, sprites, warp and a sector crossing;
#     every sprite must pass the client's own checks and every SPRITE op
#     must name a loaded slot
#  2. decode the client's encoder output with the server's protocol module
#  3. the save file (EXPSAVE) and saved sign-in (EXPAxxxx) encoders/parsers
#  4. turn prediction (game.c) against a simulated server with network jitter
#  5. the asset pack maker (tools/mkship.py), if numpy and Pillow are there
#  6. the lwIP heap margin of the last build (tools/check_heap.sh)
set -e
cd "$(dirname "$0")"
cc -std=c99 -Wall -Wextra -g -fsanitize=address,undefined -Istub -I../../src -o /tmp/expance_proto_check proto_check.c \
    ../../src/proto.c ../../src/sprites.c
for t in 0 1 2 3; do
    gunzip -c fixtures/stream$t.bin.gz > /tmp/expance_stream.bin
    /tmp/expance_proto_check < /tmp/expance_stream.bin
done
/tmp/expance_proto_check --enc > /tmp/expance_enc.bin
if cmp -s /tmp/expance_enc.bin fixtures/enc.bin; then
    echo "encoders: output matches fixtures/enc.bin"
else
    echo "encoders: output differs from fixtures/enc.bin" >&2
    echo "  (with a server checkout: EXPANCE_SERVER_DIR=... python3 check_enc.py < /tmp/expance_enc.bin)" >&2
    exit 1
fi
cc -std=c99 -Wall -Wextra -DEXPANCE_HOST_TEST -Istub -I../../src -o /tmp/expance_save_check \
    save_check.c ../../src/save.c ../../src/auth.c ../../src/proto.c
/tmp/expance_save_check
cc -std=c99 -Wall -Wextra -g -fsanitize=address,undefined -Istub -I../../src -o /tmp/expance_pred_check \
    pred_check.c ../../src/game.c ../../src/proto.c -lm
/tmp/expance_pred_check

if python3 -c "import numpy, PIL" 2>/dev/null; then python3 check_mkship.py
else echo "mkship: skipped (needs numpy and Pillow)"; fi

# lwIP heap floor vs. the release build's .bss (skipped if not built)
if [ -f ../../bin/EXPANCE.map ]; then ../check_heap.sh ../../bin/EXPANCE.map; fi
