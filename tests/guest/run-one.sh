#!/bin/sh
# Runs one synthetic C guest test program and keeps its log and exit code for run.sh.
# Usage (from the repository root, FIX and BUILD set): sh tests/guest/run-one.sh <name>
set -eu
cd "$(dirname "$0")/../.."
BUILD=${BUILD:-build}
FIX=${FIX:-$BUILD/fixtures}
tname=$1
out=$FIX/guest-$tname.txt
rm -f "$FIX/guest-$tname.rc"
savedir=$FIX/guest-save-$tname
sh tests/guest/save_dir.sh "tests/guest/$tname.c" "$savedir"
set -- --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$savedir"
case "$tname" in
  f_*)
    # The first line, "// frames: <n>", becomes --frames n; the second line "// romfs: tree"
    # selects romfs_tree.py's image; tests/guest/f_<name>.input, if present, is --input-script.
    src="tests/guest/$tname.c"
    frames=$(sed -n '1s|^// frames: ||p' "$src")
    romfs="$FIX/guest/romfs.bin:0x1000:0x1800"
    if [ "$(sed -n '2p' "$src")" = "// romfs: tree" ]; then
      romfs="$FIX/guest/romfs-tree.bin:$(cat "$FIX/guest/romfs-tree.range")"
    fi
    set -- --romfs "$romfs" --save-dir "$savedir"
    [ -z "$frames" ] || set -- "$@" --frames "$frames"
    [ ! -e "tests/guest/$tname.input" ] || set -- "$@" --input-script "tests/guest/$tname.input"
    ;;
esac
rc=0
sh tools/run-guest.sh "$FIX/guest/$tname.elf" 30 "$FIX/guest/guest" "$@" >"$out" 2>&1 || rc=$?
echo "$rc" >"$FIX/guest-$tname.rc"
