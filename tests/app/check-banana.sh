#!/bin/sh
# BananaOS launch: msr-import (host build), pick.sh, run.sh, install.sh's merge, package.sh's
# MSR.sh and its starts on a card, on synthetic dumps and systems.conf files only.
# Run by tests/app/run.sh: sh tests/app/check-banana.sh <msr-import> <scratch dir>
. "$(dirname "$0")/../lib.sh"
set +e
IMP=$(cd "$(dirname "$1")" && pwd)/$(basename "$1"); T=$2
rm -rf "$T"; mkdir -p "$T"; T=$(cd "$T" && pwd)
# The card's folder: install.sh refuses a path with a space (the repository's has one).
K=$(mktemp -d)
trap 'rc=$?; rm -rf "$K"; if [ "$rc" -ne 0 ] && [ "$verdict" -eq 0 ]; then echo "FAIL: $0 stopped with exit $rc before its verdict"; fi' EXIT
fail=0
ok() { echo "ok:   $1"; }
no() { echo "FAIL: $1"; fail=1; }
genfix "$T/good.cci" python3 tests/romtool/make_fixture.py "$T/good.cci" >/dev/null
python3 - "$T/good.cci" "$T" <<'PYEOF'
import struct, sys
d = bytearray(open(sys.argv[1], 'rb').read())
ncch = struct.unpack_from('<I', d, 0x120)[0] * 0x200
def put(name, product):
    e = bytearray(d)
    e[ncch + 0x150:ncch + 0x160] = product.ljust(0x10, b'\0')
    open(sys.argv[2] + '/' + name, 'wb').write(e)
put("Samus Returns (EUR) O'k.cci", b'CTR-P-A9AP')
put('other.3ds', b'CTR-P-XXXE')
PYEOF
ROM="$T/Samus Returns (EUR) O'k.cci"
# id: the build by the headers; a foreign dump one line on stderr and nothing on stdout.
out=$("$IMP" id "$ROM" 2>"$T/err"); rc=$?
case "$rc $out" in "0 "[0-9a-f]*" CTR-P-A9AP") [ ${#out} -eq 75 ] && ok "msr-import id names a 64-digit build and its product code" || no "id printed '$out'" ;; *) no "id: rc $rc '$out'" ;; esac
out=$("$IMP" id "$T/other.3ds" 2>"$T/err"); rc=$?
[ "$rc" = 1 ] && [ -z "$out" ] && [ "$(wc -l <"$T/err")" = 1 ] && grep -q "^msr: .*other.3ds: not Metroid: Samus Returns (European version)" "$T/err" \
  && ok "id refuses a foreign dump in one line, exit 1" || no "id on a foreign dump: rc $rc '$out' $(cat "$T/err")"
# prepare: imported, then reused; a new mtime or a missing stamp imports again; a refusal leaves no stamp.
mkdir -p "$T/root"
"$IMP" prepare "$ROM" "$T/root" >"$T/p1" 2>"$T/e1"; r1=$?
dir=$(sed -n 's/^dir=//p' "$T/p1"); romfs=$(sed -n 's/^romfs=//p' "$T/p1")
range=$("${BUILD:-build}/romtool" romfs-range "$ROM" 2>/dev/null)
want=$(python3 -c 'import sys; f, o, s = sys.argv[1].rsplit(":", 2); print("%s:%d:%d" % (f, int(o, 16), int(s, 16)))' "$range")
[ "$r1" = 0 ] && grep -q "^import: imported CTR-P-A9AP" "$T/e1" && [ -f "$dir/code.elf" ] && [ -f "$dir/rom.txt" ] && [ "$romfs" = "$want" ] &&
  cmp -s "$dir/code.elf" "$("${BUILD:-build}/romtool" elf "$ROM" --out "$T/elf" >/dev/null 2>&1; echo "$T/elf/code.elf")" \
  && ok "prepare imports: code.elf as romtool elf writes it, the stamp, the dump's own RomFS range in decimal" || no "prepare: rc $r1 romfs '$romfs' want '$want' $(cat "$T/e1")"
"$IMP" prepare "$ROM" "$T/root" >"$T/p2" 2>"$T/e2"
grep -q "^import: reused" "$T/e2" && cmp -s "$T/p1" "$T/p2" && ok "a second prepare reuses the import" || no "second prepare: $(cat "$T/e2")"
touch -d '2020-01-02 03:04:05' "$ROM"
"$IMP" prepare "$ROM" "$T/root" >/dev/null 2>"$T/e3"
grep -q "^import: imported" "$T/e3" && ok "a dump with a new mtime is imported again" || no "changed mtime: $(cat "$T/e3")"
rm "$dir/rom.txt"
"$IMP" prepare "$ROM" "$T/root" >/dev/null 2>"$T/e4"
grep -q "^import: imported" "$T/e4" && ok "a cache without its stamp (an unfinished import) is imported again" || no "no stamp: $(cat "$T/e4")"
cp "$T/other.3ds" "$T/bad.3ds"
out=$("$IMP" prepare "$T/bad.3ds" "$T/root" 2>"$T/e5"); rc=$?
[ "$rc" = 1 ] && [ -z "$out" ] && [ "$(wc -l <"$T/e5")" = 1 ] && ok "prepare refuses a foreign dump in one line, exit 1" || no "prepare foreign: rc $rc"
# pick.sh: our run line for the dump (each path single-quoted, the ' kept), nothing for others.
B="$K/msr"; mkdir -p "$B"
cp tools/linux/banana/run.sh tools/linux/banana/pick.sh tools/linux/banana/install.sh "$IMP" "$B/"
line=$(sh "$B/pick.sh" "$ROM"); rc=$?
eval "set -- $line"
[ "$rc" = 0 ] && [ "$1" = "$B/run.sh" ] && [ "$2" = "$ROM" ] && [ $# = 2 ] && ok "pick prints run.sh's line with the dump's path intact (spaces, commas, a quote)" || no "pick printed '$line'"
for f in "$T/x.sh" "$T/good.zip"; do
  : >>"$f"; out=$(sh "$B/pick.sh" "$f"); rc=$?
  [ "$rc" = 0 ] && [ -z "$out" ] || { no "pick on $f printed '$out' rc $rc"; continue; }
done
[ "$fail" = 0 ] && ok "pick prints nothing for a .sh and a .zip"
# Every .cci/.3ds/.cia/.cxi goes to run.sh, which says on the panels why one cannot be played.
pk=0
for f in "$T/other.3ds" "$T/a.CIA" "$T/b.cxi" "$T/c.3DS"; do
  : >>"$f"; out=$(sh "$B/pick.sh" "$f"); rc=$?
  set -- "" ""; [ -n "$out" ] && eval "set -- $out"
  [ "$rc" = 0 ] && [ "$1" = "$B/run.sh" ] && [ "$2" = "$f" ] || { no "pick on $f printed '$out' rc $rc"; pk=1; }
done
[ "$pk" = 0 ] && ok "pick prints run.sh's line for a foreign .3ds, a .CIA, a .cxi and a .3DS (run.sh refuses them on the panels)"
# install.sh: idempotent, other sections and keys kept, ext the union with sh cci 3ds cia cxi.
C="$K/banana"; mkdir -p "$C"
printf '[3ds]\nname = Nintendo 3DS\next = sh\nrun = x %%ROM%%\n\n[gba]\next = gba\n' >"$C/systems.conf.default"
printf '# mine\n[gba]\nperf = balanced\n\n[3ds]\next = sh zip\npick = /old %%ROM%%\nperf = steady\n[nds]\nname = X\n' >"$C/systems.conf"
cp "$C/systems.conf" "$T/before"
sh "$B/install.sh" "$C/systems.conf" >/dev/null && cp "$C/systems.conf" "$T/once" && sh "$B/install.sh" "$C/systems.conf" >/dev/null
printf '# mine\n[gba]\nperf = balanced\n\n[3ds]\nperf = steady\npick = %s/pick.sh %%ROM%%\next = sh zip cci 3ds cia cxi\n[nds]\nname = X\n' "$B" >"$T/want"
cmp -s "$T/once" "$T/want" && cmp -s "$C/systems.conf" "$T/once" && cmp -s "$C/systems.conf.before-msr" "$T/before" \
  && ok "install merges pick and ext into [3ds], keeps the rest and a backup, and a second run changes nothing" || no "install: $(diff "$T/want" "$C/systems.conf" | head -5)"
rm "$C/systems.conf"
sh "$B/install.sh" "$C/systems.conf" >/dev/null
printf '[3ds]\npick = %s/pick.sh %%ROM%%\next = sh cci 3ds cia cxi\n' "$B" >"$T/want2"
cmp -s "$C/systems.conf" "$T/want2" && ok "install makes the card's systems.conf when it has none" || no "install new: $(cat "$C/systems.conf")"
# install.sh --uninstall: [3ds]'s pick and ext back to the card's before the first install, the
# player's later words and anyone else's pick kept, other sections untouched, a second run a no-op.
U="$K/u1"; mkdir -p "$U"; cp "$C/systems.conf.default" "$U/"
cp "$T/before" "$U/systems.conf"
sh "$B/install.sh" "$U/systems.conf" >/dev/null && sh "$B/install.sh" --uninstall "$U/systems.conf" >"$T/u1o" && cp "$U/systems.conf" "$T/u1" &&
  sh "$B/install.sh" --uninstall "$U/systems.conf" >"$T/u1o2"
printf '# mine\n[gba]\nperf = balanced\n\n[3ds]\nperf = steady\npick = /old %%ROM%%\next = sh zip\n[nds]\nname = X\n' >"$T/uwant"
cmp -s "$T/u1" "$T/uwant" && cmp -s "$U/systems.conf" "$T/u1" && cmp -s "$U/systems.conf.before-msr" "$T/before" && grep -q "taken out" "$T/u1o" && grep -q "nothing to take out" "$T/u1o2" && [ ! -e "$U/systems.conf.msr-state" ] \
  && ok "uninstall gives [3ds] back the card's own pick and ext, keeps the rest, and a second run changes nothing" || no "uninstall: $(diff "$T/uwant" "$U/systems.conf" | head -5) $(cat "$T/u1o" "$T/u1o2")"
U="$K/u2"; mkdir -p "$U"; cp "$C/systems.conf.default" "$U/"
sh "$B/install.sh" "$U/systems.conf" >/dev/null && sh "$B/install.sh" --uninstall "$U/systems.conf" >/dev/null
printf '[3ds]\n' >"$T/u2want"
cmp -s "$U/systems.conf" "$T/u2want" && ok "uninstall after an install that made the file leaves [3ds] without keys (no empty ext)" || no "uninstall of a made file: $(cat "$U/systems.conf")"
U="$K/u3"; mkdir -p "$U"; cp "$C/systems.conf.default" "$U/"
printf '[3dsx]\npick = %s/pick.sh %%ROM%%\next = cci\n[3ds]\npick = /other/pick %%ROM%%\next = sh cci 3ds zip\nrun = y\n' "$B" >"$U/systems.conf"; cp "$U/systems.conf" "$T/u3want"
sh "$B/install.sh" --uninstall "$U/systems.conf" >"$T/u3o"
cmp -s "$U/systems.conf" "$T/u3want" && grep -q "nothing to take out" "$T/u3o" \
  && ok "uninstall with no state file changes nothing (another pick, cci and 3ds of the card's own stay)" || no "uninstall without state: $(diff "$T/u3want" "$U/systems.conf" | head -5)"
U="$K/u3b"; mkdir -p "$U"; cp "$C/systems.conf.default" "$U/"
printf '[3dsx]\npick = /x %%ROM%%\next = cci\n[3ds]\npick = /old %%ROM%%\next = sh\n' >"$U/systems.conf"
sh "$B/install.sh" "$U/systems.conf" >/dev/null && sed -i 's|^pick = .*pick.sh %ROM%|pick = /other/pick %ROM%|' "$U/systems.conf" && sh "$B/install.sh" --uninstall "$U/systems.conf" >/dev/null
printf '[3dsx]\npick = /x %%ROM%%\next = cci\n[3ds]\npick = /other/pick %%ROM%%\next = sh\n' >"$T/u3bwant"
cmp -s "$U/systems.conf" "$T/u3bwant" && ok "uninstall leaves a pick the player set after the install, takes out only the recorded words, and leaves [3dsx]" || no "uninstall after the player's pick: $(diff "$T/u3bwant" "$U/systems.conf" | head -5)"
U="$K/u4"; mkdir -p "$U"; cp "$C/systems.conf.default" "$U/"
printf '[3ds]\nname = Mine\n' >"$U/systems.conf"; cp "$U/systems.conf" "$T/u4b"
sh "$B/install.sh" "$U/systems.conf" >/dev/null && sed -i 's/^ext = .*/ext = sh cci 3ds cia cxi gba/' "$U/systems.conf" && sh "$B/install.sh" --uninstall "$U/systems.conf" >/dev/null
printf '[3ds]\nname = Mine\next = sh gba\n' >"$T/u4want"
cmp -s "$U/systems.conf" "$T/u4want" && ok "uninstall keeps a word the player added to ext after the install" || no "uninstall later word: $(cat "$U/systems.conf")"
U="$K/u5"; mkdir -p "$U"
sh "$B/install.sh" "$U/systems.conf" "$U/no.default" >/dev/null && sh "$B/install.sh" --uninstall "$U/systems.conf" "$U/no.default" >/dev/null
cmp -s "$U/systems.conf" "$T/u2want" && ok "uninstall with no default file writes no empty ext (which would take [3ds]'s extensions away)" || no "uninstall without a default: $(cat "$U/systems.conf")"
for b in 'ext =' 'ext = zip' 'ext = sh cci'; do
  U="$K/u6"; rm -rf "$U"; mkdir -p "$U"; cp "$C/systems.conf.default" "$U/"
  printf '[3ds]\n%s\n' "$b" >"$U/systems.conf"; cp "$U/systems.conf" "$T/u6b"
  sh "$B/install.sh" "$U/systems.conf" >/dev/null && sh "$B/install.sh" --uninstall "$U/systems.conf" >/dev/null
  cmp -s "$U/systems.conf" "$T/u6b" || { no "uninstall of a card with '$b': $(cat "$U/systems.conf" | tr '\n' '|')"; u6=1; }
done
[ -z "${u6:-}" ] && ok "uninstall gives back a card's own ext exactly: none at all, one without the default's sh, one with cci"
U="$K/u7"; mkdir -p "$U"; cp "$C/systems.conf.default" "$U/"
printf '%s\n' '[3ds]' 'pick = /my\tools\pick %ROM%' >"$U/systems.conf"; cp "$U/systems.conf" "$T/u7b"
sh "$B/install.sh" "$U/systems.conf" >/dev/null && sh "$B/install.sh" --uninstall "$U/systems.conf" >/dev/null
cmp -s "$U/systems.conf" "$T/u7b" && ok "uninstall gives back a pick with backslashes as it was" || no "uninstall backslash pick: $(cat "$U/systems.conf")"
sh "$B/install.sh" --uninstall "$K/none/systems.conf" >/dev/null 2>&1; rc=$?
[ "$rc" = 0 ] && [ ! -e "$K/none" ] && ok "uninstall with no systems.conf changes nothing" || no "uninstall without a file: rc $rc"
# package.sh: MSR.sh and README.txt only; the payload exactly the seven files and VERSION,
# whatever else lies beside the programs; the same files give the same MSR.sh.
P="$T/bin"; mkdir -p "$P"
python3 -c '
import sys
def elf(path, cls, mach): open(path, "wb").write(b"\x7fELF" + bytes([cls]) + bytes(13) + mach.to_bytes(2, "little") + bytes(44))
elf(sys.argv[1] + "/msr-linux", 2, 183); elf(sys.argv[1] + "/msr-import", 2, 183); elf(sys.argv[1] + "/guest", 1, 40); open(sys.argv[1] + "/guest", "ab").write(b"Android")' "$P"
cp "$ROM" "$P/game.cci"; cp "$dir/code.elf" "$P/code.elf"; : >"$P/romfs.bin"
sh tools/linux/package.sh --bin "$P" --guest "$P/guest" "$T/pkg" >/dev/null 2>"$T/pe"
names=$(cd "$T/pkg" 2>/dev/null && LC_ALL=C ls -A | tr '\n' '|')
skip() { sed -n 's/^SKIP=\([0-9]*\) *$/\1/p' "$1" | head -n 1; }
vers() { sed -n "s/^VERSION='\\(.*\\)'\$/\\1/p" "$1" | head -n 1; }
list=$(tail -c +$(($(skip "$T/pkg/MSR.sh") + 1)) "$T/pkg/MSR.sh" | tar -tzf - | tr '\n' '|')
[ "$names" = "MSR.sh|README.txt|" ] && [ "$list" = "msr-linux|msr-import|libguest.so|run.sh|pick.sh|install.sh|README.txt|VERSION|" ] &&
  cmp -s "$T/pkg/README.txt" tools/linux/banana/README.txt \
  && ok "package makes MSR.sh and README.txt; the payload is the two programs, the guest, three scripts, README.txt and VERSION (no .cci, code.elf or RomFS)" || no "package: '$names' '$list' $(cat "$T/pe")"
cp "$T/pkg/MSR.sh" "$T/A.sh"; mkdir -p "$T/relA"; cp "$P/msr-linux" "$P/msr-import" "$T/relA/"; cp "$P/guest" "$T/relA/libguest.so"
sh tools/linux/package.sh --bin "$P" --guest "$P/guest" "$T/pkg" >/dev/null 2>&1
cmp -s "$T/A.sh" "$T/pkg/MSR.sh" && ok "the same files packed twice give the same MSR.sh" || no "package is not repeatable"
if sh tools/linux/package.sh --bin "$P" --guest "$P/code.elf" "$T/pkg2" >/dev/null 2>&1; then no "package took code.elf as the guest"; else ok "package refuses a guest that is not a 32-bit NDK ARM ELF"; fi
BADB="$T/badbin"; mkdir -p "$BADB"
cp "$P/msr-linux" "$P/msr-import" "$BADB/"; cp "$P/guest" "$BADB/msr-linux"
if sh tools/linux/package.sh --bin "$BADB" --guest "$P/guest" "$T/pkg3" >/dev/null 2>&1; then no "package took a 32-bit ARM guest as msr-linux"; else ok "package refuses a program that is not an AArch64 ELF"; fi
# Release B: another msr-linux, so another version.
printf 'b' >>"$P/msr-linux"
sh tools/linux/package.sh --bin "$P" --guest "$P/guest" "$T/pkg" >/dev/null 2>&1; cp "$T/pkg/MSR.sh" "$T/B.sh"
mkdir -p "$T/relB"; cp "$P/msr-linux" "$P/msr-import" "$T/relB/"; cp "$P/guest" "$T/relB/libguest.so"
VA=$(vers "$T/A.sh"); VB=$(vers "$T/B.sh")
[ -n "$VA" ] && [ -n "$VB" ] && [ "$VA" != "$VB" ] && ok "another program gives another version ($VA / $VB)" || no "versions '$VA' '$VB'"
(cd / && bash "$OLDPWD/tools/linux/banana/MSR.sh" >"$T/tpl" 2>&1); rc=$?
[ "$rc" = 2 ] && grep -q "this is the template" "$T/tpl" && ok "the head alone (not packaged) refuses to run" || no "template: rc $rc $(cat "$T/tpl")"
# MSR.sh on a card, started as the shelf starts it (bash, cwd /). MSR_SAY stands in for
# msr-linux --message: it records the text and answers $STUB_KEY; setsid is a stand-in that
# records the menu's restart.
W="$K/card"; O="$W/msr"; WC="$W/banana/systems.conf"
mkdir -p "$W/banana" "$W/bin" "$O/0123abcd/save" "$O/0123abcd/mesa-cache" "$O/mesa-cache" "$O/app-shader-cache" "$O/logs"
printf '[3ds]\next = sh\n' >"$WC.default"; printf '[gba]\nperf = balanced\n' >"$WC"; cp "$WC" "$T/conf0"
echo save >"$O/0123abcd/save/system.dat"; echo m >"$O/0123abcd/mesa-cache/x"; echo m >"$O/mesa-cache/y"; echo s >"$O/app-shader-cache/z"
echo old >"$O/logs/msr-1.log"; echo old317 >"$O/Install MSR.sh"
mkdir -p "$O/.msr-part"; echo junk >"$O/.msr-part/msr-linux"
keep() { (cd "$O" && find 0123abcd mesa-cache app-shader-cache logs/msr-1.log -type f | LC_ALL=C sort | xargs md5sum); }
keep >"$T/keep0"
printf '#!/bin/sh\necho "restart $*" >>"%s/restart"\n' "$W" >"$W/bin/setsid"; chmod +x "$W/bin/setsid"
printf '#!/bin/sh\nprintf "%%s\\n---\\n" "$2" >>"%s/said"\necho "key=${STUB_KEY:-a}"\n' "$W" >"$W/say"; chmod +x "$W/say"
# MSR.sh starts setsid in the background, so the stand-in can still run after MSR.sh has returned.
# Whatever MSR.sh starts inherits fd 9 and so holds its lock: card waits for the last one (2 s),
# so that a restart is counted and "no restart" means that none is still coming.
card() {  # card SAY PATH-PREFIX SCRIPT: one start of SCRIPT, its output in $W/out; SCRIPT's exit
  (flock -s 9 && cd / && MSR_DIR="$O" MSR_CONF="$WC" MSR_SAY="$1" PATH="$2:$PATH" bash "$3" >"$W/out" 2>&1) 9>"$W/busy"; st=$?
  flock -w 2 "$W/busy" true || no "no menu restart to count: what MSR.sh left in the background still runs after 2 s"
  return $st
}
start() { rm -f "$W/said" "$W/restart"; card "$W/say" "$W/bin" "$1"; }
is() {  # is REL VERSION: the card's programs are release REL's
  for f in msr-linux msr-import libguest.so; do cmp -s "$T/$1/$f" "$O/$f" || return 1; done
  for f in run.sh pick.sh install.sh README.txt; do cmp -s "tools/linux/banana/$f" "$O/$f" || return 1; done
  [ "$(cat "$O/VERSION")" = "$2" ]
}
nres() { [ -f "$W/restart" ] && wc -l <"$W/restart" | tr -d ' ' || echo 0; }
start "$T/A.sh"; rc=$?
[ "$rc" = 0 ] && is relA "$VA" && [ ! -e "$O/.msr-part" ] && [ ! -e "$O/Install MSR.sh" ] && grep -q "^pick = $O/pick.sh %ROM%" "$WC" &&
  grep -q "MSR ${VA%% *} is installed" "$W/said" && [ "$(nres)" = 1 ] && grep -q "kill .*pidof banana-ui" "$W/restart" && keep | cmp -s - "$T/keep0" &&
  tail -n 1 "$O/logs/install.log" | grep -q "MSR.sh $VA: installed: install: \\[3ds\\]" \
  && ok "a first start unpacks the programs (a stale part dir and the old shelf script gone), puts MSR on the shelf, says so, restarts the menu once; saves, caches and logs untouched" || no "first start: rc $rc $(cat "$W/out") restart $(nres)"
cp "$WC" "$T/conf1"; cp "$WC.msr-state" "$T/state1"; touch -d '2001-02-03 04:05:06' "$O"/msr-linux "$O"/VERSION "$O"/pick.sh
STUB_KEY=a start "$T/A.sh"; rc=$?
[ "$rc" = 0 ] && cmp -s "$WC" "$T/conf1" && cmp -s "$WC.msr-state" "$T/state1" && [ "$(nres)" = 0 ] && grep -q "^A: back to the menu" "$W/said" &&
  [ -z "$(find "$O/msr-linux" "$O/VERSION" "$O/pick.sh" -newer "$T/conf0")" ] && is relA "$VA" \
  && ok "a second start of the same version unpacks nothing, changes nothing in systems.conf, asks A or Y and, on A, restarts nothing" || no "second start: rc $rc $(cat "$W/out") restart $(nres)"
start "$T/B.sh"; rc=$?
[ "$rc" = 0 ] && is relB "$VB" && cmp -s "$WC" "$T/conf1" && [ "$(nres)" = 0 ] && grep -q "is installed" "$W/said" && keep | cmp -s - "$T/keep0" \
  && ok "a newer MSR.sh replaces the programs, keeps saves and caches, and leaves systems.conf (no menu restart)" || no "update: rc $rc $(cat "$W/out") restart $(nres)"
start "$T/A.sh"; rc=$?
[ "$rc" = 0 ] && is relA "$VA" && keep | cmp -s - "$T/keep0" && ok "an older MSR.sh after a newer one installs its own programs; saves and caches stay" || no "older after newer: rc $rc"
rm -f "$O/VERSION" "$O/pick.sh"; mkdir -p "$O/.msr-part"
start "$T/A.sh"; rc=$?
[ "$rc" = 0 ] && is relA "$VA" && [ ! -e "$O/.msr-part" ] && grep -q "is installed" "$W/said" \
  && ok "a set without VERSION (an interrupted start) is unpacked again" || no "interrupted: rc $rc $(cat "$W/out")"
# A start that stops while the programs are renamed in (here: mv fails on libguest.so, as an
# unplugged card or a full one would) leaves no VERSION and no pick.sh: the shelf starts nothing of
# the half-new set, and the next start unpacks it whole.
mkdir -p "$W/mvbin"; printf '#!/bin/sh\ncase "$*" in *libguest.so*) exit 1 ;; esac\nexec %s "$@"\n' "$(command -v mv)" >"$W/mvbin/mv"; chmod +x "$W/mvbin/mv"
card "$W/say" "$W/mvbin:$W/bin" "$T/B.sh"; rc=$?
st1=$(ls "$O/VERSION" "$O/pick.sh" 2>/dev/null | wc -l); cmp -s "$T/relB/msr-linux" "$O/msr-linux"; half=$?
start "$T/A.sh"; rc2=$?
[ "$rc" = 1 ] && [ "$st1" = 0 ] && [ "$half" = 0 ] && [ "$rc2" = 0 ] && is relA "$VA" && keep | cmp -s - "$T/keep0" \
  && ok "a start stopped halfway through the renames leaves neither VERSION nor pick.sh (nothing runs), and the next start completes" || no "half swap: rc $rc st $st1 half $half rc2 $rc2 $(cat "$W/out")"
head -c -100 "$T/B.sh" >"$T/Bcut.sh"
start "$T/Bcut.sh"; rc=$?
[ "$rc" = 1 ] && is relA "$VA" && grep -q "damaged or was not copied whole" "$W/said" && tail -n 1 "$O/logs/install.log" | grep -q "not installed: this MSR.sh is damaged" \
  && ok "a cut-short MSR.sh changes nothing, says so on the panels and in install.log" || no "cut short: rc $rc $(cat "$W/out")"
STUB_KEY=y start "$T/A.sh"; rc=$?
printf '[gba]\nperf = balanced\n\n[3ds]\n' >"$T/conf2"
gone=1; for f in msr-linux msr-import libguest.so run.sh pick.sh install.sh README.txt VERSION; do [ -e "$O/$f" ] && gone=0; done
[ "$rc" = 0 ] && [ "$gone" = 1 ] && cmp -s "$WC" "$T/conf2" && [ ! -e "$WC.msr-state" ] && [ "$(nres)" = 1 ] && grep -q "^MSR is uninstalled" "$W/said" &&
  keep | cmp -s - "$T/keep0" && tail -n 1 "$O/logs/install.log" | grep -q "uninstalled: install: MSR's lines taken out" \
  && ok "Y uninstalls: MSR's lines out of systems.conf, its programs gone, saves, caches and logs kept, the menu restarted" || no "uninstall: rc $rc $(cat "$W/out") $(tr '\n' '|' <"$WC") restart $(nres)"
start "$T/A.sh"; rc=$?
[ "$rc" = 0 ] && is relA "$VA" && grep -q "^pick = $O/pick.sh %ROM%" "$WC" && [ "$(nres)" = 1 ] && ok "a start after the uninstall installs again" || no "reinstall: rc $rc restart $(nres)"
# The uninstall question answered by no key, the home key or a failing
# uninstall; a program missing beside a right VERSION; a head whose VERSION is not its payload's.
cp "$WC" "$T/conf3"
for k in none home; do
  STUB_KEY=$k start "$T/A.sh"; rc=$?
  [ "$rc" = 0 ] && is relA "$VA" && cmp -s "$WC" "$T/conf3" && [ "$(nres)" = 0 ] || { no "the A/Y question answered '$k' uninstalled or changed something: rc $rc $(cat "$W/out") restart $(nres)"; nk=1; }
done
[ -z "${nk:-}" ] && ok "the A/Y question timed out (none) or left by the home key uninstalls nothing"
# (A read-only banana/ stands for a card that refuses the write; root writes anyway, so not as root.)
if [ "$(id -u)" = 0 ]; then ok "a failing uninstall keeps the programs (not checked as root)"; else
printf '#!/bin/sh\ncase "$2" in *"Y: uninstall"*) chmod 555 "%s/banana"; echo key=y ;; *) echo key=a ;; esac\n' "$W" >"$W/sayro"; chmod +x "$W/sayro"
card "$W/sayro" "$W/bin" "$T/A.sh"; rc=$?
chmod 755 "$W/banana"
[ "$rc" = 1 ] && is relA "$VA" && [ -f "$O/pick.sh" ] && cmp -s "$WC" "$T/conf3" && tail -n 1 "$O/logs/install.log" | grep -q "not uninstalled" && keep | cmp -s - "$T/keep0" \
  && ok "an uninstall that cannot take MSR's lines out of systems.conf keeps the programs the shelf line still points at" || no "failing uninstall: rc $rc $(cat "$W/out")"
fi
rm -f "$O/libguest.so"
start "$T/A.sh"; rc=$?
[ "$rc" = 0 ] && is relA "$VA" && grep -q "is installed" "$W/said" && ! grep -q "Y: uninstall" "$W/said" \
  && ok "a program missing beside a VERSION that matches is unpacked again" || no "missing program: rc $rc $(cat "$W/out")"
python3 -c '
import sys
d = open(sys.argv[1], "rb").read()
i = d.index(b"\nVERSION=\x27") + 10
j = d.index(b"\x27", i) - 1
d = d[:j] + (b"0" if d[j:j + 1] != b"0" else b"1") + d[j + 1:]
open(sys.argv[2], "wb").write(d)' "$T/B.sh" "$T/Bver.sh"
start "$T/Bver.sh"; rc=$?
[ "$rc" = 1 ] && is relA "$VA" && [ ! -e "$O/.msr-part" ] && tail -n 1 "$O/logs/install.log" | grep -q "version does not match" \
  && ok "a head whose VERSION is not its payload's changes nothing" || no "version mismatch: rc $rc $(cat "$W/out")"
# The cache's other keys, pick's extension filter, install's section bounds,
# and no hash read from the dump in a refusal.
"$IMP" prepare "$ROM" "$T/root" >"$T/f1" 2>"$T/fe1"; dir=$(sed -n 's/^dir=//p' "$T/f1")
rm -f "$dir/code.elf"
"$IMP" prepare "$ROM" "$T/root" >/dev/null 2>"$T/fe2"
grep -q "^import: imported" "$T/fe2" && [ -f "$dir/code.elf" ] && ok "a stamp without code.elf is imported again" || no "stamp without code.elf: $(cat "$T/fe2")"
cp "$ROM" "$T/zip.cci"; cp "$ROM" "$T/game.zip"
sh "$B/pick.sh" "$T/zip.cci" >"$T/fz1"; sh "$B/pick.sh" "$T/game.zip" >"$T/fz2"
[ -s "$T/fz1" ] && [ ! -s "$T/fz2" ] && ok "pick prints nothing for an accepted dump named .zip" || no "pick on game.zip printed '$(cat "$T/fz2")'"
cp "$ROM" "$T/grow.cci"
"$IMP" prepare "$T/grow.cci" "$T/root" >/dev/null 2>&1
touch -r "$T/grow.cci" "$T/ref"; printf x >>"$T/grow.cci"; touch -r "$T/ref" "$T/grow.cci"
"$IMP" prepare "$T/grow.cci" "$T/root" >/dev/null 2>"$T/fe3"
! grep -q "^import: reused" "$T/fe3" && ok "a dump of another size with the same mtime is not reused" || no "size change reused: $(cat "$T/fe3")"
printf '[gba]\npick = /x %%ROM%%\next = gba\n[3dsx]\next = a\npick = /y\n[3ds]\next = sh\n' >"$C/f.conf"
sh "$B/install.sh" "$C/f.conf" "$C/none" >/dev/null
printf '[gba]\npick = /x %%ROM%%\next = gba\n[3dsx]\next = a\npick = /y\n[3ds]\npick = %s/pick.sh %%ROM%%\next = sh cci 3ds cia cxi\n' "$B" >"$T/fwant"
cmp -s "$C/f.conf" "$T/fwant" && ok "install leaves pick and ext of [gba] and [3dsx] alone" || no "install other sections: $(diff "$T/fwant" "$C/f.conf" | head -5)"
cp "$ROM" "$T/exefs.cci"
python3 -c '
import struct, sys
d = bytearray(open(sys.argv[1], "rb").read())
n = struct.unpack_from("<I", d, 0x120)[0] * 0x200
e = n + struct.unpack_from("<I", d, n + 0x1A0)[0] * 0x200
d[e + 0xB0] ^= 0x5a
open(sys.argv[1], "wb").write(d)' "$T/exefs.cci"
"$IMP" prepare "$T/exefs.cci" "$T/root" >/dev/null 2>"$T/fe4"; rc=$?
[ "$rc" = 1 ] && grep -q "^msr: .*the dump is damaged" "$T/fe4" && ! grep -Eq "[0-9a-f]{64}|expected" "$T/fe4" \
  && ok "a damaged ExeFS is refused without the hashes read from the dump" || no "damaged ExeFS: rc $rc $(cat "$T/fe4")"
# run.sh with a stand-in msr-linux that records its arguments: the dump's own RomFS range and
# the build's folder reach it intact, its exit code is run.sh's, and a refused dump starts nothing.
cat >"$B/msr-linux" <<'EOF'
#!/bin/sh
printf '%s\n' "$@" >"$(dirname "$0")/args"
exit 7
EOF
chmod +x "$B/msr-linux"
mkdir -p "$T/ro ms"; cp "$ROM" "$T/ro ms/-a \$b O'k.cci"
eval "$(sh "$B/pick.sh" "$T/ro ms/-a \$b O'k.cci")"; rc=$?
"$IMP" prepare "$T/ro ms/-a \$b O'k.cci" "$B" >"$T/fr" 2>/dev/null
printf -- '--files\n%s\n--libs\n%s\n--image\ncode.elf\n--romfs\n%s\n--save\nsave\n' "$(sed -n 's/^dir=//p' "$T/fr")" "$B" "$(sed -n 's/^romfs=//p' "$T/fr")" >"$T/fargs"
[ "$rc" = 7 ] && cmp -s "$B/args" "$T/fargs" && [ -f "$(sed -n 's/^dir=//p' "$T/fr")/code.elf" ] && ls "$B"/logs/msr-*.log >/dev/null 2>&1 \
  && ok "run.sh starts msr-linux on the dump's import (a path with a space, \$, ' and a leading -) and returns its exit" || no "run.sh: rc $rc $(diff "$T/fargs" "$B/args" | head -4)"
rm -f "$B/args"
sh "$B/run.sh" "$T/exefs.cci"; rc=$?
# The refusal on the panels: msr-linux --message with the file's name and import's reason.
[ "$rc" = 1 ] && [ "$(sed -n 1p "$B/args")" = --message ] && sed -n 2p "$B/args" | grep -q "^MSR cannot start this file:$" &&
  sed -n 3p "$B/args" | grep -qx "exefs.cci" && sed -n 5p "$B/args" | grep -q "^the dump is damaged" && [ "$(sed -n 6,7p "$B/args" | tr '\n' ' ')" = "--message-keys any " ] &&
  ! grep -q -- --files "$B/args" && grep -q "msr: not started: the dump is damaged" "$(ls -1t "$B"/logs/msr-*.log | head -n 1)" \
  && ok "run.sh on a refused dump shows import's reason with the file's name on the panels, logs it, starts no game and exits 1" || no "run.sh refused dump: rc $rc, args $(cat "$B/args" 2>/dev/null | tr '\n' '|')"
rm -f "$B/args"
sh "$B/run.sh" "$T/other.3ds"; rc=$?
[ "$rc" = 1 ] && sed -n 5p "$B/args" | grep -q "^not Metroid: Samus Returns (European version)" && ! grep -q -- --files "$B/args" \
  && ok "run.sh on another game's dump says so on the panels" || no "run.sh other game: rc $rc, args $(cat "$B/args" 2>/dev/null | tr '\n' '|')"
cp "$ROM" "$T/real.cia"; rm -f "$B/args"
sh "$B/run.sh" "$T/real.cia"; rc=$?
[ "$rc" = 1 ] && sed -n 5p "$B/args" | grep -q "^A .cia file is an install package" && ! grep -q -- --files "$B/args" \
  && ok "run.sh on a .cia (even one holding a good dump) says a .cia is not a card dump and starts nothing" || no "run.sh .cia: rc $rc, args $(cat "$B/args" 2>/dev/null | tr '\n' '|')"
# install.sh --uninstall's section bounds, an ext equal to the default's, a word
# the player took out, and no temporary file left beside the card's file.
U="$K/f1"; mkdir -p "$U"; cp "$C/systems.conf.default" "$U/"
printf '[3ds]\next = sh\n' >"$U/systems.conf"; cp "$U/systems.conf" "$T/f1b"
sh "$B/install.sh" "$U/systems.conf" >/dev/null && sh "$B/install.sh" --uninstall "$U/systems.conf" >/dev/null; t1=$(ls "$U" | grep -c msr-tmp)
sh "$B/install.sh" --uninstall "$U/systems.conf" >/dev/null; t2=$(ls "$U" | grep -c msr-tmp)
cmp -s "$U/systems.conf" "$T/f1b" && [ "$t1$t2" = 00 ] \
  && ok "uninstall gives back a card's own ext equal to the default's and leaves no temporary file" || no "uninstall own default ext: $(tr '\n' '|' <"$U/systems.conf") $(ls "$U")"
U="$K/f2"; mkdir -p "$U"; cp "$C/systems.conf.default" "$U/"
printf '[gba]\next = gba\npick = /g %%ROM%%\n[3ds]\nname = A\npick = /mine %%ROM%%\n[nds]\npick = /n %%ROM%%\n' >"$U/systems.conf"; cp "$U/systems.conf" "$T/f2b"
sh "$B/install.sh" "$U/systems.conf" >/dev/null && sh "$B/install.sh" --uninstall "$U/systems.conf" >/dev/null
cmp -s "$U/systems.conf" "$T/f2b" \
  && ok "uninstall reads the backup's pick and ext from its [3ds] only (another section's pick and ext do not count)" || no "uninstall backup bounds: $(diff "$T/f2b" "$U/systems.conf" | head -5)"
U="$K/f3"; mkdir -p "$U"
printf '[3ds]\next = sh gba\n' >"$U/systems.conf.default"; printf '[3ds]\nname = A\n' >"$U/systems.conf"
sh "$B/install.sh" "$U/systems.conf" >/dev/null && sed -i 's/^ext = .*/ext = sh cci 3ds cia cxi/' "$U/systems.conf" && sh "$B/install.sh" --uninstall "$U/systems.conf" >/dev/null
printf '[3ds]\nname = A\next = sh\n' >"$T/f3want"
cmp -s "$U/systems.conf" "$T/f3want" && ok "uninstall keeps an ext from which the player took one of the default's words" || no "uninstall player's removal: $(tr '\n' '|' <"$U/systems.conf")"
# Two install/uninstall cycles with the player's edits between them give back the card of the
# second install (a second cycle); a backup left from a card file that is
# gone is not used for a new one.
Y="$K/cycle"; mkdir -p "$Y"; printf '[3ds]\next = sh\n' >"$Y/systems.conf.default"
printf '[3ds]\npick = /old %%ROM%%\next = sh zip\n' >"$Y/systems.conf"
sh "$B/install.sh" "$Y/systems.conf" >/dev/null && sh "$B/install.sh" --uninstall "$Y/systems.conf" >/dev/null
printf '[3ds]\npick = /new %%ROM%%\next = sh zip cci\n' >"$Y/systems.conf"; cp "$Y/systems.conf" "$T/ymine"
sh "$B/install.sh" "$Y/systems.conf" >/dev/null && sh "$B/install.sh" "$Y/systems.conf" >/dev/null &&
  sh "$B/install.sh" --uninstall "$Y/systems.conf" >/dev/null && cp "$Y/systems.conf" "$T/y1" && sh "$B/install.sh" --uninstall "$Y/systems.conf" >/dev/null
cmp -s "$T/y1" "$T/ymine" && cmp -s "$Y/systems.conf" "$T/ymine" \
  && ok "a second install/uninstall cycle gives back the card as it was before that install (a repeated install or uninstall changes nothing)" || no "second cycle: want '$(tr '\n' '|' <"$T/ymine")', got '$(tr '\n' '|' <"$Y/systems.conf")'"
printf '[3ds]\npick = /mine %%ROM%%\next = sh zip\n' >"$Y/systems.conf"; cp "$Y/systems.conf" "$T/ymine2"
sh "$B/install.sh" "$Y/systems.conf" >/dev/null && sed -i 's/^ext = .*/ext = sh zip cci/' "$Y/systems.conf" &&
  sh "$B/install.sh" "$Y/systems.conf" >/dev/null && sh "$B/install.sh" --uninstall "$Y/systems.conf" >/dev/null
cmp -s "$Y/systems.conf" "$T/ymine2" && ok "an install that rewrites a card already holding MSR's pick keeps the backup of the card before it" || no "repeated install rewrote the backup: $(tr '\n' '|' <"$Y/systems.conf")"
rm "$Y/systems.conf" "$Y/systems.conf.msr-state" 2>/dev/null
sh "$B/install.sh" "$Y/systems.conf" >/dev/null && sh "$B/install.sh" --uninstall "$Y/systems.conf" >/dev/null
[ ! -e "$Y/systems.conf.msr-state" ] && printf '[3ds]\n' | cmp -s - "$Y/systems.conf" \
  && ok "an install that makes the card file uninstalls to [3ds] without keys, and the state file goes" || no "made card: $(tr '\n' '|' <"$Y/systems.conf")"
# Install from two folders (MSR moved), a second uninstall after
# the player's edit, a repeated install onto a made card; and a card installed before the state
# file existed (an older install.sh: MSR's pick, no state).
B2="$K/moved/msr"; mkdir -p "$B2"; cp "$B/install.sh" "$B2/"
Z="$K/rr"; zcard() { rm -rf "$Z"; mkdir -p "$Z"; printf '[3ds]\next = sh\n' >"$Z/systems.conf.default"; }
zcard; printf '[3ds]\npick = /old %%ROM%%\next = sh zip\n' >"$Z/systems.conf"; cp "$Z/systems.conf" "$T/zw"
sh "$B/install.sh" "$Z/systems.conf" >/dev/null; sh "$B2/install.sh" "$Z/systems.conf" >/dev/null; sh "$B2/install.sh" --uninstall "$Z/systems.conf" >/dev/null
cmp -s "$Z/systems.conf" "$T/zw" && ok "install from two folders, then uninstall, gives back the player's card" || no "two folders: $(tr '\n' '|' <"$Z/systems.conf")"
zcard; printf '[3ds]\npick = /old %%ROM%%\next = sh zip\n' >"$Z/systems.conf"
sh "$B/install.sh" "$Z/systems.conf" >/dev/null; sh "$B/install.sh" --uninstall "$Z/systems.conf" >/dev/null
sed -i 's/^ext = .*/ext = sh zip cci/' "$Z/systems.conf"; cp "$Z/systems.conf" "$T/zw"
sh "$B/install.sh" --uninstall "$Z/systems.conf" >/dev/null
cmp -s "$Z/systems.conf" "$T/zw" && ok "a second uninstall after the player added cci leaves the card alone" || no "second uninstall: $(tr '\n' '|' <"$Z/systems.conf")"
zcard
sh "$B/install.sh" "$Z/systems.conf" >/dev/null; sed -i 's/^ext = .*/ext = sh cci/' "$Z/systems.conf"
sh "$B/install.sh" "$Z/systems.conf" >/dev/null; sh "$B/install.sh" --uninstall "$Z/systems.conf" >/dev/null
! grep -q "pick.sh" "$Z/systems.conf" && ok "uninstall after a repeated install onto a made card takes MSR's pick out" || no "repeated install on a made card: $(tr '\n' '|' <"$Z/systems.conf")"
zcard; printf '[3ds]\npick = %s/pick.sh %%ROM%%\next = sh cci 3ds\n' "$B" >"$Z/systems.conf"
sh "$B/install.sh" "$Z/systems.conf" >"$T/zo" && cp "$Z/systems.conf" "$T/zi" && sh "$B/install.sh" --uninstall "$Z/systems.conf" >/dev/null
printf '[3ds]\npick = %s/pick.sh %%ROM%%\next = sh cci 3ds cia cxi\n' "$B" | cmp -s - "$T/zi" && printf '[3ds]\n' | cmp -s - "$Z/systems.conf" \
  && ok "a card installed before the state file (an older install: MSR's pick, sh cci 3ds, no state): install adds cia cxi and records them, uninstall then takes all of MSR's out" || no "pre-state card: $(tr '\n' '|' <"$Z/systems.conf") $(cat "$T/zo")"
verdict=1
exit $fail
