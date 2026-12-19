#!/bin/sh
# MSR on BananaOS: the run line pick.sh prints for the player's file in
# roms/3ds. The first start imports the dump (msr-import prepare: the checks, code.elf and the
# RomFS range into <this folder>/<build>/); later starts reuse that. The game then runs with
# <this folder>/<build> as its files directory - its saves (save/), shader caches and recordings
# stay there between starts. This run's log is <this folder>/logs/msr-<time>.log; the last
# two are kept. A file MSR cannot play (a .cia or .cxi, an encrypted dump, another game, a
# build it does not know: msr-import's one line) is named on the panels with the reason until
# a key is pressed (msr-linux --message): BananaOS's menu shows nothing a program prints.
#   run.sh DUMP
here=$(cd "$(dirname "$0")" && pwd) || exit 1
mkdir -p "$here/logs" || exit 1
log="$here/logs/msr-$(date +%Y%m%d-%H%M%S).log"
: >"$log"
# The last two logs: this one and the one before it.
ls -1t "$here"/logs/msr-*.log 2>/dev/null | tail -n +3 | while IFS= read -r f; do rm -f "$f"; done
exec 2>>"$log"
echo "msr: start $(date '+%Y-%m-%d %H:%M:%S'): $1" >&2
refuse() {
  echo "msr: not started: $1" >&2
  "$here/msr-linux" --message "MSR cannot start this file:
$(basename "$2")

$1" --message-keys any >/dev/null
  exit 1
}
case "$1" in
  *.[cC][iI][aA]) refuse "A .cia file is an install package, not a card dump. MSR needs your decrypted card dump, a .cci or .3ds file." "$1" ;;
  *.[cC][xX][iI]) refuse "A .cxi file is one part of a game, not the card dump. MSR needs your decrypted card dump, a .cci or .3ds file." "$1" ;;
esac
err="$here/logs/import-last.txt"
out=$("$here/msr-import" prepare "$1" "$here" 2>"$err"); rc=$?
cat "$err" >&2
if [ "$rc" != 0 ]; then
  # msr-import's refusal: "msr: <dump>: <why>" (app/linux/import_main.cpp).
  line=$(grep '^msr: ' "$err" | tail -n 1)
  why=${line#"msr: $1: "}
  [ -n "$why" ] || why="MSR's helper stopped (exit $rc). The log in $here/logs says more."
  refuse "$why" "$1"
fi
dir=$(printf '%s\n' "$out" | sed -n 's/^dir=//p')
romfs=$(printf '%s\n' "$out" | sed -n 's/^romfs=//p')
"$here/msr-linux" --files "$dir" --libs "$here" --image code.elf --romfs "$romfs" --save save
rc=$?
echo "msr: exit $rc" >&2
exit "$rc"
