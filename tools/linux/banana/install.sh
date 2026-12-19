#!/bin/sh
# Puts MSR on BananaOS's "Nintendo 3DS" shelf: merges two keys into the [3ds]
# section of the card's banana/systems.conf, which BananaOS merges over its own per key (the
# header of /usr/share/banana's systems.conf.default, copied to /data/banana/systems.conf.default):
#   pick = <this folder>/pick.sh %ROM%   MSR plays the dumps pick.sh recognises
#   ext  = sh cci 3ds cia cxi             .cci and .3ds are games of the shelf, beside [3ds]'s own;
#                                         .cia and .cxi too, so that starting one says on the
#                                         panels why MSR cannot play it (run.sh)
# ext keeps every word [3ds] has (BananaOS's default and the card's) and adds cci, 3ds, cia, cxi. Other
# sections and other keys of [3ds] stay as they are; a second run changes nothing. The file is
# written whole to a temporary name and renamed. What the install changed is kept in
# systems.conf.msr-state beside it (below), which --uninstall reads; the first install also
# leaves a copy of the card's file as systems.conf.before-msr for the player (never read here). The menu reads the file when it starts.
#   install.sh [--uninstall] [CONF [DEFAULT]]   (default /data/banana/systems.conf and its .default)
# --uninstall takes MSR's keys out of [3ds] again (below); the menu needs a restart for either.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
uninstall=0
[ "${1:-}" = --uninstall ] && { uninstall=1; shift; }
conf=${1:-/data/banana/systems.conf}
default=${2:-$(dirname "$conf")/systems.conf.default}
case "$here" in
  *[!A-Za-z0-9/._-]*) echo "install: the folder $here has a character the pick line cannot carry; move it" >&2; exit 1 ;;
esac
# The [3ds] ext words of a file (none when it has no such key).
ext_of() {
  [ -f "$1" ] || return 0
  awk '/^[ \t]*\[/ { s = ($0 ~ /^[ \t]*\[3ds\][ \t]*$/) }
       s && /^[ \t]*ext[ \t]*=/ { sub(/^[^=]*=/, ""); print }' "$1"
}
# The [3ds] value of KEY in a file, and whether the file sets it at all (has_key: exit 0 or 1).
key_of() {
  [ -f "$1" ] || return 0
  awk -v k="$2" '/^[ \t]*\[/ { s = ($0 ~ /^[ \t]*\[3ds\][ \t]*$/) }
       s && $0 ~ "^[ \t]*" k "[ \t]*=" { sub(/^[^=]*=[ \t]*/, ""); sub(/[ \t\r]+$/, ""); v = $0; f = 1 }
       END { if (f) print v }' "$1"
}
has_key() {
  [ -f "$1" ] && awk -v k="$2" '/^[ \t]*\[/ { s = ($0 ~ /^[ \t]*\[3ds\][ \t]*$/) }
       s && $0 ~ "^[ \t]*" k "[ \t]*=" { f = 1 } END { exit !f }' "$1"
}
pick="$here/pick.sh %ROM%"
tmp="$conf.msr-tmp"
state="$conf.msr-state"
# The state file: what install changed in [3ds], one key per line, written by temp file + rename:
#   ours=<the pick line's value install wrote>
#   oldpick=<the card's pick before MSR's>   (no such line: the card had no pick)
#   oldext=1|0                                   (whether the card set ext itself)
#   added=<the words install added to ext that the card's ext did not have>
# A card's pick is MSR's when it is this install's line or the state's ours= (MSR moved to
# another folder). An install onto a card whose pick is MSR's keeps oldpick and oldext and only
# adds to added; onto any other card it records the card anew. Uninstall reads only this file.
st() { [ -f "$state" ] && sed -n "s/^$1=//p" "$state" | head -n 1; }
wordset() { tr ' \t' '\n\n' | awk 'NF' | sort -u | tr '\n' ' '; }
minus() { for w in $1; do case " $2 " in *" $w "*) ;; *) printf '%s ' "$w" ;; esac; done; }
dwords=$(ext_of "$default" | wordset)
cpick=$(key_of "$conf" pick); cpick_set=0; has_key "$conf" pick && cpick_set=1
msr_pick=0
[ "$cpick_set" = 1 ] && { [ "$cpick" = "$pick" ] || { [ -f "$state" ] && [ "$cpick" = "$(st ours)" ]; }; } && msr_pick=1
if [ "$uninstall" = 1 ]; then
  # Uninstall: only what the state file records, and only where it is still there. pick goes back
  # to oldpick (or goes) if it is still MSR's, else the player's stays. From ext only the
  # recorded words still in it go; the key goes when nothing is left and the card had no ext (an
  # empty "ext =" would take [3ds]'s extensions away, systems-merge's header), or when the card had
  # no ext and the default's words are left; a card's own "ext =" comes back. Other keys and
  # sections, and an emptied [3ds] header, stay. Then the state file goes: a second run says
  # "nothing to take out" and writes nothing.
  [ -f "$state" ] || { echo "install: no $state: nothing to take out"; exit 0; }
  [ -f "$conf" ] || { rm -f "$state"; echo "install: no $conf: nothing to take out"; exit 0; }
  added=$(st added); oldext=$(st oldext)
  bpick=0; grep -q '^oldpick=' "$state" && bpick=1
  # The old pick reaches awk through the environment: -v would rewrite its backslashes.
  MSR_BPICK=$(st oldpick) \
  awk -v okp="$msr_pick" -v drop=" $added " -v dwords=" $dwords" -v oldext="$oldext" -v bpick="$bpick" '
    function trim(v) { sub(/^[^=]*=[ \t]*/, "", v); sub(/[ \t\r]+$/, "", v); return v }
    /^[ \t]*\[/ { s = ($0 ~ /^[ \t]*\[3ds\][ \t]*$/); print; next }
    s && /^[ \t]*pick[ \t]*=/ {
      if (okp != "1") print
      else if (bpick == "1") print "pick = " ENVIRON["MSR_BPICK"]
      next
    }
    s && /^[ \t]*ext[ \t]*=/ {
      n = split(trim($0), w, /[ \t]+/); left = ""; m = 0
      for (i = 1; i <= n; i++) if (w[i] != "" && index(drop, " " w[i] " ") == 0) { left = left (m++ ? " " : "") w[i]; set[w[i]] = 1 }
      same = 1
      for (x in set) if (index(dwords, " " x " ") == 0) same = 0
      k = split(dwords, d, " "); for (i = 1; i <= k; i++) if (d[i] != "" && !(d[i] in set)) same = 0
      delete set
      if (oldext != "1" && same) next
      print (m ? "ext = " left : "ext ="); next
    }
    { print }' "$conf" >"$tmp"
  if cmp -s "$tmp" "$conf"; then
    rm -f "$tmp" "$state"; echo "install: $conf has no MSR lines"; exit 0
  fi
  mv "$tmp" "$conf"
  rm -f "$state"
  echo "install: MSR's lines taken out of [3ds] in $conf"
  exit 0
fi
words=$( { ext_of "$default"; ext_of "$conf"; echo "sh cci 3ds cia cxi"; } |
  tr ' \t' '\n\n' | awk 'NF && !seen[$0]++' | tr '\n' ' ' | sed 's/ $//')
# The card's ext as the menu has it before this install: its own, else the default's.
if has_key "$conf" ext; then cext=$(ext_of "$conf" | wordset); cext_set=1; else cext=$dwords; cext_set=0; fi
new=$(minus "$words" "$cext")
if [ "$msr_pick" = 1 ] && [ -f "$state" ]; then
  # MSR is on the card already: keep what the card had before it.
  oldext=$(st oldext); added=$(printf '%s %s' "$(st added)" "$new" | wordset)
  bpick=0; grep -q '^oldpick=' "$state" && bpick=1; oldpick=$(st oldpick)
elif [ "$msr_pick" = 1 ]; then
  # ASSUMPTION: MSR's pick with no state file is an install made before the state file
  # existed (an older install.sh run by hand): the card had no pick, no ext of its own, and the
  # words added are "sh cci 3ds" less the default's (and what this install adds to the card's ext);
  # flips if such a card had its own pick or ext.
  oldext=0; added=$(printf '%s %s' "$(minus "sh cci 3ds" "$dwords")" "$new" | wordset); bpick=0; oldpick=
else
  oldext=$cext_set; added=$(printf '%s' "$new" | wordset); bpick=$cpick_set; oldpick=$cpick
fi
{ echo "ours=$pick"; [ "$bpick" = 1 ] && echo "oldpick=$oldpick"; echo "oldext=$oldext"; echo "added=$added"; } >"$state.msr-tmp"
mv "$state.msr-tmp" "$state"
[ -f "$conf" ] || : >"$conf.msr-new"
src=$conf; [ -f "$conf" ] || src="$conf.msr-new"
awk -v pick="$pick" -v ext="$words" '
  function ours() { print "pick = " pick; print "ext = " ext; done = 1 }
  /^[ \t]*\[/ {
    if (s) ours()
    s = ($0 ~ /^[ \t]*\[3ds\][ \t]*$/)
    print; next
  }
  s && /^[ \t]*(pick|ext)[ \t]*=/ { next }
  { print }
  END {
    if (s) ours()
    if (!done) { if (NR > 0) print ""; print "[3ds]"; ours() }
  }' "$src" >"$tmp"
rm -f "$conf.msr-new"
if [ -f "$conf" ] && cmp -s "$tmp" "$conf"; then
  rm -f "$tmp"; echo "install: $conf already has MSR's lines"; exit 0
fi
# The player's copy of the card's file before the first install (only made once; never read).
[ -f "$conf" ] && [ ! -e "$conf.before-msr" ] && cp "$conf" "$conf.before-msr"
mv "$tmp" "$conf"
echo "install: [3ds] in $conf: pick = $pick, ext = $words"
