#!/usr/bin/env bash
# Builds the client the way the expance-dev workflow does: CEdev
# (TOOLCHAIN_REF), the fixed convbin, lwIP (LWIP_REF) and ez80-gcc
# (EZ80_GCC_REF) from .github/ci-versions.env, then a release build
# (TEST_BUILD=0) with gcc and the host tests. Runs on Linux x86-64.
#
#   .github/scripts/build-dev.sh [work dir]
#
# Leaves bin/EXPANCE.8xp and <work dir>/build-info.md (what it was built
# with). The 8xp's comment is fixed, so the same sources and tools give the
# same bytes (the default comment holds the build time).
set -euo pipefail
repo=$(cd "$(dirname "$0")/../.." && pwd)
work=${1:-$(mktemp -d)}
mkdir -p "$work"
work=$(cd "$work" && pwd)
set -a
# shellcheck source=../ci-versions.env
. "$repo/.github/ci-versions.env"
set +a
export CEDEV="$work/CEdev"
gh=https://github.com

echo "== CEdev $TOOLCHAIN_REF"
rm -rf "$CEDEV"
curl -fsSL "$gh/CE-Programming/toolchain/releases/download/$TOOLCHAIN_REF/CEdev-Linux.tar.gz" \
    | tar xz -C "$work"

echo "== convbin $CONVBIN_REF"
rm -rf "$work/convbin"
git clone -q --depth 1 --recursive --branch "$CONVBIN_REF" \
    "$gh/mateoconlechuga/convbin" "$work/convbin"
# one job: GCC 13's parallel LTO can crash under make -j (jobserver)
make -s -C "$work/convbin"
cp "$work/convbin/bin/convbin" "$CEDEV/bin/convbin"

echo "== lwIP $LWIP_REF"
rm -rf "$work/lwip-release"
curl -fsSL "$gh/cagscalclabs/lwip-ce/releases/download/$LWIP_REF/lwip.zip" -o "$work/lwip.zip"
unzip -q "$work/lwip.zip" -d "$work/lwip-release"
mkdir -p "$CEDEV/lib/libload"
cp "$work/lwip-release/lwip/lwip.lib" "$CEDEV/lib/libload/lwip.lib"
cp "$work"/lwip-release/lwip/*.h "$CEDEV/include/"
cp -R "$work/lwip-release/lwip/lwip" "$CEDEV/include/lwip"

echo "== ez80-gcc $EZ80_GCC_REF"
# laid out as CEdev/..., to extract over CEdev; then CEdev's makefile patch
curl -fsSL "$gh/cagscalclabs/gcc-ez80/releases/download/$EZ80_GCC_REF/ez80-gcc_linux_$EZ80_GCC_REF.tar.gz" \
    | tar xz -C "$work"
patch -s -p1 -d "$CEDEV" < "$CEDEV/share/ez80-gcc/makefile.mk.patch"
export PATH="$CEDEV/bin:$PATH"
ez80-gcc --version | head -n 1

echo "== build"
cd "$repo"
make clean >/dev/null
make COMPILER=gcc TEST_BUILD=0 COMMENT="ExpanCE dev build"
test -f bin/EXPANCE.8xp
if ls bin/*.8xv >/dev/null 2>&1; then
    echo "error: the program no longer fits one file (split into AppVars)" >&2
    exit 1
fi

echo "== host tests"
tools/hosttest/run.sh

gcc_info=$(sed -n 's/^ez80-gcc commit: //p' "$CEDEV/share/ez80-gcc/source-info.txt" || true)
{
    echo "- CEdev \`$TOOLCHAIN_REF\`, convbin \`$CONVBIN_REF\`, lwIP \`$LWIP_REF\`"
    echo "- ez80-gcc \`$EZ80_GCC_REF\`${gcc_info:+ (gcc-ez80 commit \`$gcc_info\`)}"
} > "$work/build-info.md"
echo "== done: bin/EXPANCE.8xp $(wc -c < bin/EXPANCE.8xp) bytes"
