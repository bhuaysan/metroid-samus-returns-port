#!/bin/sh
# Host test of app/push-game.sh, without the device: a fake adb (a shell script over two
# directories, "the device's /data/local/tmp/msr" and "the app's files") answers the six commands
# the script uses. Cases: a push into an empty app, a repeat that copies nothing, a stale copy
# that is replaced, a source missing on the device, a copy that arrives damaged, no adb at all,
# and the input scripts: all of them by default, one by name, a damaged one, and bad names (a
# path, not ".input", missing), each refused before any copy. The script must end FAIL (exit 1/2)
# in each bad case.
# Usage: sh tests/app/check-push-game.sh <scratch dir>   Prints "PUSH-GAME CHECK: PASS".
set -u
cd "$(dirname "$0")/../.."
OUT=${1:?usage: check-push-game.sh <scratch dir>}
rm -rf "$OUT"
mkdir -p "$OUT"
bad=0
fail() { echo "FAIL: $*"; bad=1; }

cat >"$OUT/adb" <<'EOF'
#!/bin/sh
# Fake adb: DEV/src is /data/local/tmp/msr, DEV/files is the app's files directory.
# FAKE_CORRUPT=<name>: cp to a file of that name stores one byte too many. "adb push" copies a
# host file to DEV/src. ADB_LOG gets every call.
[ -n "${ADB_LOG:-}" ] && echo "$*" >>"$ADB_LOG"
map() { case "$1" in /data/local/tmp/msr/*) echo "$DEV/src/${1##*/}";; files/*) echo "$DEV/files/${1#files/}";; *) echo "$1";; esac; }
[ "$1" = push ] && { cp "$2" "$(map "$3")"; exit; }
[ "$1" = shell ] || exit 1
shift
if [ "$1" = run-as ]; then shift 2; fi   # run-as <package>
cmd=$1
shift
case "$cmd" in
  md5sum) f=$(map "$1"); [ -f "$f" ] || { echo "md5sum: $1: No such file or directory"; exit 1; }
          echo "$(md5sum <"$f" | cut -d' ' -f1)  $1" ;;
  cp)  cp "$(map "$1")" "$(map "$2")" && { [ "${FAKE_CORRUPT:-}" != "${2##*/}" ] || echo x >>"$(map "$2")"; } ;;
  mkdir) ;;
  mv)  mv "$(map "$1")" "$(map "$2")" ;;
  chmod) chmod "$1" "$(map "$2")" ;;
  *) exit 1 ;;
esac
EOF
chmod +x "$OUT/adb"

fresh() {
  rm -rf "$OUT/dev" "$OUT/input" "$OUT/adb.log"
  mkdir -p "$OUT/dev/src" "$OUT/dev/files" "$OUT/input"
  printf 'program' >"$OUT/dev/src/code.elf"
  printf 'romfs' >"$OUT/dev/src/romfs.bin"
  printf 'walk script' >"$OUT/input/walk.input"
  printf 'new game script' >"$OUT/input/new-game.input"
}
run() {
  DEV="$OUT/dev" ADB="$OUT/adb" INPUT_DIR="$OUT/input" ADB_LOG="$OUT/adb.log" \
    sh app/push-game.sh >"$OUT/log.txt" 2>&1
  rc=$?
}

# 1. an empty app: both files copied, PASS
fresh; run
if [ "$rc" -eq 0 ] && grep -qx 'PUSH GAME: PASS' "$OUT/log.txt" &&
   cmp -s "$OUT/dev/src/code.elf" "$OUT/dev/files/code.elf" &&
   cmp -s "$OUT/dev/src/romfs.bin" "$OUT/dev/files/romfs.bin"; then :; else fail "fresh push (exit $rc)"; cat "$OUT/log.txt"; fi
# 2. the same again: PASS, and nothing is copied (no cp or mv)
fresh; run
cp "$OUT/dev/files/code.elf" "$OUT/same1"
rm -f "$OUT/adb.log"
run
cp "$OUT/dev/files/code.elf" "$OUT/same2"
if [ "$rc" -eq 0 ] && grep -qx 'PUSH GAME: PASS' "$OUT/log.txt" &&
   ! grep -q ' cp ' "$OUT/adb.log" && ! grep -q ' mv ' "$OUT/adb.log" &&
   cmp -s "$OUT/same1" "$OUT/same2"; then :; else fail "repeat push copied (exit $rc)"; cat "$OUT/log.txt"; cat "$OUT/adb.log" 2>/dev/null; fi
# 3. a stale copy is replaced
printf 'old' >"$OUT/dev/files/code.elf"; run
if [ "$rc" -eq 0 ] && cmp -s "$OUT/dev/src/code.elf" "$OUT/dev/files/code.elf"; then :; else fail "stale copy not replaced (exit $rc)"; fi
# 4. a source missing on the device: FAIL naming the file, exit 1, and no PASS
fresh; rm "$OUT/dev/src/romfs.bin"; run
if [ "$rc" -eq 1 ] && grep -q '^PUSH GAME: FAIL romfs.bin' "$OUT/log.txt" && ! grep -q 'PUSH GAME: PASS' "$OUT/log.txt"; then :; else fail "missing source (exit $rc)"; cat "$OUT/log.txt"; fi
# 5. a copy that arrives damaged: FAIL on the md5, never PASS
fresh; FAKE_CORRUPT=code.elf.part DEV="$OUT/dev" ADB="$OUT/adb" INPUT_DIR="$OUT/input" \
  sh app/push-game.sh >"$OUT/log.txt" 2>&1; rc=$?
if [ "$rc" -eq 1 ] && grep -q '^PUSH GAME: FAIL code.elf: md5' "$OUT/log.txt" && ! grep -q 'PUSH GAME: PASS' "$OUT/log.txt"; then :; else fail "damaged copy (exit $rc)"; cat "$OUT/log.txt"; fi
# 6. no adb: a FAIL line that names it, not silence
ADB="$OUT/no-such-adb" sh app/push-game.sh >"$OUT/log.txt" 2>&1; rc=$?
if [ "$rc" -ne 0 ] && grep -q '^PUSH GAME: FAIL no adb at ' "$OUT/log.txt"; then :; else fail "no adb (exit $rc)"; cat "$OUT/log.txt"; fi
# 7. with no names every INPUT_DIR/*.input reaches the app's files, equal to the host's
fresh; run
for p in "$OUT/input"/*.input; do
  cmp -s "$p" "$OUT/dev/files/${p##*/}" || fail "input ${p##*/} not in the app's files (exit $rc)"
done
[ "$rc" -eq 0 ] && grep -qx 'PUSH GAME: PASS' "$OUT/log.txt" || fail "input push (exit $rc)"
# 8. a bad input name is refused before anything is copied, as the app refuses a bad extra
for n in ../walk.input ../input/walk.input sub/walk.input /data/local/tmp/walk.input code.elf walk .input .. missing.input; do
  fresh; DEV="$OUT/dev" ADB="$OUT/adb" INPUT_DIR="$OUT/input" \
    sh app/push-game.sh "$n" >"$OUT/log.txt" 2>&1; rc=$?
  if [ "$rc" -eq 1 ] && grep -q "^PUSH GAME: FAIL input \"$n\"" "$OUT/log.txt" && ! grep -q 'PUSH GAME: PASS' "$OUT/log.txt" &&
     [ -z "$(ls -A "$OUT/dev/files")" ]; then :; else fail "bad input name $n (exit $rc)"; cat "$OUT/log.txt"; fi
done
# 9. one named script only, and a damaged copy of it: FAIL on its md5
fresh; DEV="$OUT/dev" ADB="$OUT/adb" INPUT_DIR="$OUT/input" \
  sh app/push-game.sh walk.input >"$OUT/log.txt" 2>&1; rc=$?
if [ "$rc" -eq 0 ] && cmp -s "$OUT/input/walk.input" "$OUT/dev/files/walk.input" &&
   [ ! -e "$OUT/dev/files/new-game.input" ]; then :; else
  fail "one named input (exit $rc)"; cat "$OUT/log.txt"; fi
fresh; FAKE_CORRUPT=walk.input.part DEV="$OUT/dev" ADB="$OUT/adb" INPUT_DIR="$OUT/input" \
  sh app/push-game.sh walk.input >"$OUT/log.txt" 2>&1; rc=$?
if [ "$rc" -eq 1 ] && grep -q '^PUSH GAME: FAIL walk.input: md5' "$OUT/log.txt" && ! grep -q 'PUSH GAME: PASS' "$OUT/log.txt"; then :; else
  fail "damaged input copy (exit $rc)"; cat "$OUT/log.txt"; fi

[ "$bad" -eq 0 ] && echo "PUSH-GAME CHECK: PASS" || { echo "PUSH-GAME CHECK: FAIL"; exit 1; }
