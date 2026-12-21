#!/bin/sh
# Runs one synthetic C guest test program and keeps its log and exit code for run.sh.
# Usage (from the repository root, FIX and BUILD set): sh tests/guest/run-one.sh <name>
set -eu
cd "$(dirname "$0")/../.."
BUILD=${BUILD:-build}
FIX=${FIX:-$BUILD/fixtures}
tname=$1
src=tests/guest/$tname.c
out=$FIX/guest-$tname.txt
rm -f "$FIX/guest-$tname.rc"
savedir=$FIX/guest-save-$tname
sh tests/guest/save_dir.sh "tests/guest/$tname.c" "$savedir"
set -- --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$savedir"
case "$tname" in
  t_cfg_language) set -- "$@" --title eur ;;
  s_*)
    [ -n "$(sed -n '1s|^// expect-stop: ||p' "$src")" ] || exit 0  # run.sh names the missing line
    [ ! -e "tests/guest/$tname.input" ] || set -- "$@" --input-script "tests/guest/$tname.input"
    ;;
  f_*)
    # The first line, "// frames: <n>", becomes --frames n; the second line "// romfs: tree"
    # selects romfs_tree.py's image; tests/guest/f_<name>.input, if present, is --input-script.
    frames=$(sed -n '1s|^// frames: ||p' "$src")
    romfs="$FIX/guest/romfs.bin:0x1000:0x1800"
    if [ "$(sed -n '2p' "$src")" = "// romfs: tree" ]; then
      romfs="$FIX/guest/romfs-tree.bin:$(cat "$FIX/guest/romfs-tree.range")"
    fi
    set -- --romfs "$romfs" --save-dir "$savedir"
    [ -z "$frames" ] || set -- "$@" --frames "$frames"
    [ ! -e "tests/guest/$tname.input" ] || set -- "$@" --input-script "tests/guest/$tname.input"
    # f_capture_track's cfg language byte expects 1, and both f_hid_no_input runs in the
    # capture check name the same title row (the reference passes --title usa there).
    case "$tname" in
      f_capture_track|f_hid_no_input) set -- "$@" --title eur ;;
    esac
    ;;
esac
rc=0
case "$tname" in
  c_*)
    # No core file: qemu would write one into the working directory.
    (ulimit -c 0; sh tools/run-guest.sh "$FIX/guest/$tname.elf" 30 "$FIX/guest/guest" "$@" >"$out" 2>&1) || rc=$? ;;
  *)
    sh tools/run-guest.sh "$FIX/guest/$tname.elf" 30 "$FIX/guest/guest" "$@" >"$out" 2>&1 || rc=$? ;;
esac
echo "$rc" >"$FIX/guest-$tname.rc"
