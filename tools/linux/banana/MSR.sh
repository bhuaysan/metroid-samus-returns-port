# MSR for BananaOS: the one file the player copies into /data/roms/3ds beside the dump.
# The "Nintendo 3DS" shelf lists it as "MSR"; BananaOS's run-3ds starts a .sh it cannot read as
# a Pocket Native launcher with bash, cwd /, the menu's environment, its output only in
# /data/banana/logs/banana-ui.log. This text is the head of the file; tools/linux/package.sh fills
# in VERSION, SUM and SKIP and appends the programs as a gzip'd tar (BananaOS's busybox tar -z
# unpacks it). No game data is in it.
#
# What a start does:
#   - The programs (FILES, below) in /data/msr are this file's version (VERSION there says
#     so, written last): nothing is unpacked. Otherwise the payload's checksum is checked, it is
#     unpacked into /data/msr/.msr-part, and the files are renamed into /data/msr:
#     first the old VERSION and pick.sh go (the old set is no longer one: the shelf's pick finds
#     no pick.sh and starts nothing of it), then the new programs, pick.sh, VERSION last. An
#     interrupted start leaves no VERSION, so the next start unpacks again; a set without
#     pick.sh is never started by the shelf. Only FILES, VERSION, .msr-part and the two old shelf
#     scripts are ever written or removed here: /data/msr/<build>/ (saves, imports,
#     shader caches), logs/ and everything else stay as they are. An older MSR.sh started
#     after a newer one installs its older programs the same way (the version differs); the saves
#     and caches stay.
#   - install.sh puts MSR on the shelf ([3ds]'s pick and ext in systems.conf); then the result is
#     shown on the panels (msr-linux --message) and, when systems.conf changed, the menu is
#     restarted (banana-ui ended after 2 s, detached; init respawns it and systems-merge reads
#     the file again).
#   - Started again with this version installed: the panels ask "A: back to the menu, Y:
#     uninstall". Y runs install.sh --uninstall, removes FILES and VERSION (saves and caches
#     stay) and restarts the menu; starting MSR again installs it again.
# Every outcome is one line in /data/msr/logs/install.log.
# MSR_DIR, MSR_CONF and MSR_SAY (a stand-in for msr-linux --message) are for
# tests/app/check-banana.sh only.
O=${MSR_DIR:-/data/msr}
CONF=${MSR_CONF:-/data/banana/systems.conf}
VERSION='@VERSION@'
SUM=@SUM@
SKIP=@SKIP@
FILES="msr-linux msr-import libguest.so run.sh pick.sh install.sh README.txt"
self=$0
case "$SKIP" in
  '' | *[!0-9]*) echo "MSR.sh: this is the template; tools/linux/package.sh makes the file"; exit 2 ;;
esac
mkdir -p "$O/logs" 2>/dev/null
log() {
  echo "MSR.sh: $*"
  echo "$(date '+%Y-%m-%d %H:%M:%S') MSR.sh $VERSION: $*" >>"$O/logs/install.log" 2>/dev/null
}
# say TEXT [KEYS]: TEXT on the panels until one of KEYS (default a; the home key always) is
# pressed; prints the key's name, "none" when nothing can show it or the time ran out.
say() {
  p=${MSR_SAY:-$O/msr-linux}
  if [ -f "$p" ]; then
    k=$("$p" --message "$1" --message-keys "${2:-a}" 2>>"$O/logs/install.log" | sed -n 's/^key=//p')
    echo "${k:-none}"
  else
    echo none
  fi
}
restart_menu() {
  setsid sh -c 'sleep 2; kill $(pidof banana-ui) 2>/dev/null' </dev/null >/dev/null 2>&1 &
}
complete() {
  [ "$(cat "$O/VERSION" 2>/dev/null)" = "$VERSION" ] || return 1
  for f in $FILES; do [ -f "$O/$f" ] || return 1; done
}
payload() { tail -c +$((SKIP + 1)) "$self"; }
unpack() {
  part=$O/.msr-part
  got=$(payload | sha256sum | cut -d ' ' -f 1)
  if [ "$got" != "$SUM" ]; then
    log "not installed: this MSR.sh is damaged or cut short (copy it again)"
    say "This MSR.sh is damaged or was not copied whole.

Copy MSR.sh into roms/3ds again and start it once more." >/dev/null
    return 1
  fi
  rm -rf "$part" && mkdir -p "$part" || { log "not installed: $part cannot be made"; return 1; }
  if ! payload | tar -xzf - -C "$part" 2>/dev/null; then
    rm -rf "$part"
    log "not installed: the programs cannot be unpacked into $O (is the card full?)"
    say "MSR could not be unpacked into $O.

Is the card full? Free some space and start MSR again." >/dev/null
    return 1
  fi
  for f in $FILES VERSION; do
    [ -f "$part/$f" ] || { rm -rf "$part"; log "not installed: $f missing from the file"; return 1; }
  done
  [ "$(cat "$part/VERSION")" = "$VERSION" ] || { rm -rf "$part"; log "not installed: the file's version does not match"; return 1; }
  sync
  rm -f "$O/VERSION" "$O/pick.sh" && sync || { log "not installed: $O/pick.sh cannot be replaced"; return 1; }
  for f in $FILES; do
    [ "$f" = pick.sh ] && continue
    mv -f "$part/$f" "$O/$f" || { log "not installed: $O/$f cannot be replaced"; return 1; }
  done
  sync
  mv -f "$part/pick.sh" "$O/pick.sh" && sync && mv -f "$part/VERSION" "$O/VERSION" && sync ||
    { log "not installed: $O/VERSION cannot be written"; return 1; }
  rm -rf "$part"
  # Old shelf scripts in the folder are replaced by this file.
  rm -f "$O/Install MSR.sh" "$O/Uninstall MSR.sh"
  return 0
}
sums() { cksum "$CONF" "$CONF.msr-state" 2>/dev/null; }
# The games beside this file the shelf will show (a hint when there is none).
games() { ls "$(dirname "$self")" 2>/dev/null | grep -i -c -E '\.(cci|3ds)$'; }
fresh=0
if ! complete; then
  unpack || exit 1
  fresh=1
fi
before=$(sums)
out=$(sh "$O/install.sh" "$CONF" 2>&1); rc=$?
out=$(printf '%s' "$out" | tr '\n' ' ')
changed=0; [ "$(sums)" = "$before" ] || changed=1
name=$(printf '%s' "$VERSION" | cut -d ' ' -f 1)
if [ "$rc" != 0 ]; then
  log "programs $([ "$fresh" = 1 ] && echo unpacked || echo kept), not on the shelf: $out"
  say "MSR $name could not be put on the Nintendo 3DS shelf:

$out" >/dev/null
  exit 1
fi
if [ "$fresh" = 1 ]; then
  log "installed: $out"
  hint="When the menu is back, your game is on the Nintendo 3DS shelf."
  [ "$(games)" = 0 ] && hint="Now copy your decrypted dump (.cci or .3ds) into roms/3ds, next to MSR.sh: it then shows on the Nintendo 3DS shelf."
  say "MSR $name is installed.

$hint

Your saves stay in $O." >/dev/null
  [ "$changed" = 1 ] && restart_menu
  exit 0
fi
[ "$changed" = 1 ] && log "shelf lines put back: $out"
k=$(say "MSR $name is installed.

A: back to the menu
Y: uninstall MSR (your saves stay in $O)" a,y)
if [ "$k" != y ]; then
  [ "$changed" = 1 ] && restart_menu
  exit 0
fi
out=$(sh "$O/install.sh" --uninstall "$CONF" 2>&1); rc=$?
out=$(printf '%s' "$out" | tr '\n' ' ')
if [ "$rc" != 0 ]; then
  log "not uninstalled: $out"
  say "MSR could not be taken off the shelf:

$out" >/dev/null
  exit 1
fi
say "MSR is uninstalled.

Your saves stay in $O. Start MSR again to put it back, or delete MSR.sh from roms/3ds." >/dev/null
rm -f "$O/VERSION" "$O/pick.sh"
for f in $FILES; do rm -f "$O/$f"; done
log "uninstalled: $out"
restart_menu
exit 0
