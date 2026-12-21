#!/bin/sh
# Copy the developer's program image and RomFS into the app's private storage and the input
# scripts next to them. The game's sources are the device copies the guest runs use,
# /data/local/tmp/msr/code.elf and /data/local/tmp/msr/romfs.bin; they are only read, never moved
# or changed. The copy runs as the app's own user (run-as; the APK is debuggable), so the files
# belong to the app and nothing else on the device can read them. The game's files never go
# through the host, the APK or git: they are ROM-derived. The input scripts are ours (presses and
# frame numbers, in git): they go from the host to /data/local/tmp/msr/input/ and from there
# into the app's storage the same way.
# Then: adb shell am start -n dev.msr.app/.Main --es image code.elf \
#         --es romfs <name>:<offset>:<size> --es save <fresh name> --ei frames <n> \
#         [--es input walk.input]
# Usage: sh app/push-game.sh [<name>.input ...]   (default: every *.input in INPUT_DIR, default
#        tests/guest; ADB may override the adb binary and INPUT_DIR the folder of host .input
#        files). Each name is a plain file name in INPUT_DIR ending ".input", the rule of the
#        app's extras (app/jni/app.cpp, plain_name) plus the suffix, which keeps a script from
#        replacing code.elf or romfs.bin; a bad name is refused before any copy.
# Prints "PUSH GAME: PASS" when every copy has the md5 of its source.
set -eu
cd "$(dirname "$0")/.."
ADB=${ADB:-$HOME/Tools/android-sdk/platform-tools/adb}
INPUT_DIR=${INPUT_DIR:-tests/guest}
APP=dev.msr.app
SRC=/data/local/tmp/msr
# Without adb every command below would fail with nothing on stdout (set -e): say so.
[ -x "$ADB" ] || { echo "PUSH GAME: FAIL no adb at $ADB (set ADB)"; exit 2; }
if [ "$#" -eq 0 ]; then
  for p in "$INPUT_DIR"/*.input; do [ -f "$p" ] && set -- "$@" "${p##*/}"; done
fi
for n in "$@"; do
  case "$n" in
    */* | .input | . | ..) echo "PUSH GAME: FAIL input \"$n\": not a plain name in $INPUT_DIR"; exit 1 ;;
    *.input) ;;
    *) echo "PUSH GAME: FAIL input \"$n\": not a .input file"; exit 1 ;;
  esac
  [ -f "$INPUT_DIR/$n" ] || { echo "PUSH GAME: FAIL input \"$n\": no $INPUT_DIR/$n"; exit 1; }
done

# copy <source on the device> <name in files>: into the app's files unless the md5 $want is
# there already; FAIL unless it is there afterwards.
copy() {
  have=$("$ADB" shell run-as "$APP" md5sum "files/$2" 2>/dev/null | cut -d' ' -f1 || true)
  if [ "$want" != "$have" ]; then
    "$ADB" shell run-as "$APP" cp "$1" "files/$2.part"
    "$ADB" shell run-as "$APP" mv "files/$2.part" "files/$2"
  fi
  "$ADB" shell run-as "$APP" chmod 600 "files/$2"  # cp keeps the source's mode
  if [ "$want" != "$have" ]; then
    have=$("$ADB" shell run-as "$APP" md5sum "files/$2" | cut -d' ' -f1)
  fi
  if [ -z "$want" ] || [ "$want" != "$have" ]; then
    echo "PUSH GAME: FAIL $2: md5 $have in the app, $want in $1"
    exit 1
  fi
  echo "push-game: $2 md5 $have"
}

for f in code.elf romfs.bin; do
  want=$("$ADB" shell md5sum "$SRC/$f" | cut -d' ' -f1)
  # adb shell passes an error text through as output, so "no md5" is "not 32 hex digits".
  if ! printf '%s' "$want" | grep -Eq '^[0-9a-f]{32}$'; then
    echo "PUSH GAME: FAIL $f: no md5 for $SRC/$f (is it on the device?): $want"
    exit 1
  fi
  copy "$SRC/$f" "$f"
done
[ "$#" -eq 0 ] || "$ADB" shell mkdir -p "$SRC/input"
for n in "$@"; do
  want=$(md5sum <"$INPUT_DIR/$n" | cut -d' ' -f1)  # the host's file is the source
  "$ADB" push "$INPUT_DIR/$n" "$SRC/input/$n" >/dev/null
  copy "$SRC/input/$n" "$n"
done
echo "PUSH GAME: PASS"
