#!/bin/sh
# Host build of the client's real proto.c:
#  1. decode simulated server streams (one per starter template), which
#     include the test asset pack, sprites, warp and a sector crossing;
#     every sprite must pass the client's own checks and every SPRITE op
#     must name a loaded slot
#  2. decode the client's encoder output with the server's protocol module
#  3. the save file (EXPSAVE) encoder/parser
#  4. the lwIP heap margin of the last build (tools/check_heap.sh)
set -e
cd "$(dirname "$0")"
cc -std=c99 -Wall -Wextra -g -fsanitize=address,undefined -Istub -I../../src -o /tmp/expance_proto_check proto_check.c \
    ../../src/proto.c ../../src/sprites.c
for t in 0 1 2 3; do
    python3 gen_stream.py $t > /tmp/expance_stream.bin
    /tmp/expance_proto_check < /tmp/expance_stream.bin
done
/tmp/expance_proto_check --enc | python3 check_enc.py
cc -std=c99 -Wall -Wextra -DEXPANCE_HOST_TEST -Istub -I../../src -o /tmp/expance_save_check \
    save_check.c ../../src/save.c
/tmp/expance_save_check

# lwIP heap floor vs. the release build's .bss (skipped if not built)
if [ -f ../../bin/EXPANCE.map ]; then ../check_heap.sh ../../bin/EXPANCE.map; fi
