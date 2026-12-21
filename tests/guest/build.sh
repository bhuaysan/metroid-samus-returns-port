#!/bin/sh
# Build the synthetic guest programs in this directory as ARMv6K ELF images.
#   *.s  (smoke, stop, smoke-nostack, thumb_ranges) hand-written assembly, one program each
#   f_*.c                C tests run under --frames; each must print "PASS <name>"
#   t_*.c                C tests on guest_test.h; each must print "PASS <name>"
#   s_*.c                C programs the loader must STOP (exit 3) before they can pass
#   c_*.c                C programs the host must kill (SIGSEGV, exit 139) after "debug: VRAM read"
#   b_*.c                f_ programs for the boundary's input block and audio ring; tests/guest/run.sh
#                        runs them only under tests/boundary's t_input and t_audio checks
# Usage: sh tests/guest/build.sh <out-dir>
set -eu
OUT=$(mkdir -p "${1:?usage: build.sh <out-dir>}" && cd "$1" && pwd)
# Compilers at once: tools/jobs.sh (half the cores, capped by the free memory; MSR_JOBS sets it).
JOBS=$(sh "$(dirname "$0")/../../tools/jobs.sh")
cd "$(dirname "$0")"
NDK=${ANDROID_NDK:-$HOME/Tools/android-sdk/ndk/27.2.12479018}
CC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/clang
TARGET="--target=armv6k-none-eabi -mfpu=vfp -mfloat-abi=softfp -marm"
# The synthetic A32 programs stay clear of the two ranges the thumb_ranges test supplies
# through its test-only hook; thumb_ranges.s deliberately spans both.
TEXT_BASE=0x110000
LINK="-nostdlib -static -fuse-ld=lld -Wl,-Ttext=$TEXT_BASE,-n,--build-id=none"
asm() {  # <source.s> <out-name> <stack-size>
  $CC $TARGET $LINK -Wl,-z,stack-size="$3" -o "$OUT/$2.elf" "$1"
}
asm smoke.s smoke 0x4000
asm stop.s stop 0x4000
asm smoke.s smoke-nostack 0     # the same program without a stack size: the loader must refuse it
$CC $TARGET -nostdlib -static -fuse-ld=lld -Wl,-Ttext=0x100000,-n,--build-id=none \
  -Wl,-z,stack-size=0x4000 -o "$OUT/thumb_ranges.elf" thumb_ranges.s
# The C programs are independent of each other: one compile each.
# rt.s first: its _start must be the first bytes of .text, at the entry address.
# -N puts code and data into one segment at 0x110000: a C program has data, and the
# loader accepts only page-aligned segments.
export CC TARGET LINK OUT
for src in f_*.c t_*.c s_*.c c_*.c b_*.c; do
  [ -e "$src" ] || continue
  printf '%s\n' "$src"
done | xargs -P "$JOBS" -n 1 sh -c '
  src=$1
  exec $CC $TARGET $LINK -Wl,-N -Wl,-z,stack-size=0x4000 -O1 -ffreestanding -fno-builtin \
    -Wall -Wextra -Werror -o "$OUT/${src%.c}.elf" rt.s "$src" rt_mem.c
' sh
# The synthetic RomFS file run.sh passes with --romfs: 0x3000 bytes, byte p is
# (p ^ (p >> 8)) & 0xFF. Our own pattern, generated here and never committed.
python3 -c 'import sys; open(sys.argv[1], "wb").write(bytes((p ^ (p >> 8)) & 0xFF for p in range(0x3000)))' "$OUT/romfs.bin"
# A RomFS level-3 image with a directory tree (romfs_tree.py), for the programs whose second line
# is "// romfs: tree"; romfs-tree.range holds its "<offset>:<size>".
python3 romfs_tree.py "$OUT/romfs-tree.bin" "$OUT/romfs-tree.range"
echo "GUEST FIXTURES: PASS $OUT"
