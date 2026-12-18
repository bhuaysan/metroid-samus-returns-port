#!/bin/sh
# Lines of a change that a reviewer must not miss, found by a search instead of by attention:
# one session of two passed a change with title addresses in general code (measured on #35).
#
# Usage: sh tools/loop/review-hints.sh <base commit> <commit>
#   REFERENCE=<dir>   the reference checkout (default ~/Projekte/Okarina-RGDS; empty: none)
# Prints eight lists in Markdown, each line as `file:line: text`. A line here is a question, not a
# fault. A list is cut after MAX_HINTS lines (80) and says so.
set -eu

MAX=${MAX_HINTS:-80}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# Every added line as <file>:<line>: <text>, and every removed one with its old line number.
: >"$tmp/removed"
git diff -U0 --no-renames --no-ext-diff --no-textconv --no-color --no-prefix "$1" "$2" | awk -v removed="$tmp/removed" '
  /^diff --git / { head = 1; next }
  head && /^--- / { old = substr($0, 5); next }
  head && /^\+\+\+ / { file = substr($0, 5); next }
  /^@@ / { head = 0; split($2, at, ","); m = substr(at[1], 2) + 0; split($3, at, ","); n = substr(at[1], 2) + 0; next }
  !head && /^-/ { printf "%s:%d: %s\n", old, m, substr($0, 2) >removed; m++ }
  !head && /^\+/ { printf "%s:%d: %s\n", file, n, substr($0, 2); n++ }' >"$tmp/added"

list() { # list <title> <question> <file with the lines>
  count=$(wc -l <"$3")
  printf '\n## %s (%s)\n\n%s\n\n' "$1" "$count" "$2"
  head -n "$MAX" "$3" | cut -c1-240 | sed 's/^/    /'
  [ "$count" -le "$MAX" ] || printf '\n%s more lines are not shown; search for them yourself.\n' "$((count - MAX))"
}

# The guest loader places the image at 0x00100000 and prints its end as 0x007cf000; round numbers
# are sizes and masks more often than addresses.
grep -vE '^(docs/titles/|docs/reference/|runtime/guest/title\.cpp:)' "$tmp/added" |
  grep -E '0x(00)?[1-7][0-9A-Fa-f]{5}u?l*([^0-9A-Fa-f]|$)' |
  grep -vE '0x(00)?[1-7]0{5}u?l*([^0-9A-Fa-f]|$)' >"$tmp/addresses" || true
grep -vE '^docs/reference/' "$tmp/added" |
  grep -iE '3dbrew|gbatek|problemkaputt|khronos|arm arm|reference|documented|measured|the (wiki|page|manual|spec)' \
  >"$tmp/sources" || true
# `round(x)` and `c(20)` are calls, not a round or a card of the old project. Without them the list
# went from 132 lines to 28 on #58, #59, #61 and #62 (2026-12-17). Code is not told from comments
# otherwise: a line alone does not say whether it stands in a longer comment.
grep -iE 'ocarina|oot3d|zelda|hyrule|\b(oot|usa|jpn)\b|\b(ledger|card|round|roadmap|spike|falsif[a-z]*|overnight|planning)\b([^(]|$)|§|(^|[^A-Za-z0-9_])\([A-Z]?[0-9]{2,3}[a-z]?(-[a-z])?[,)]|\(the note' \
  "$tmp/added" >"$tmp/leftovers" || true

# Page-aligned numbers of eight digits from 0x04000000 to 0x3fffffff: the guest's memory. #43 kept
# the address another title has for its linear heap, and two reviews passed it. Each number once,
# where it comes first, with a count of the other lines that hold it.
{ grep -E '^(runtime|app|tests|tools)/' "$tmp/added" || true; } | awk '
  { rest = $0; sub(/^[^ ]+: /, "", rest); split("", seen)
    while (match(rest, /0[xX]0*[0-9A-Fa-f]+/)) {
      hex = tolower(substr(rest, RSTART, RLENGTH)); rest = substr(rest, RSTART + RLENGTH)
      if (hex !~ /^0x(0[4-9a-f]|[123][0-9a-f])[0-9a-f][0-9a-f][0-9a-f]000$/ || hex in seen) continue
      seen[hex] = 1
      if (!(hex in lines)) { order[++found] = hex; first[hex] = $0 }
      lines[hex]++ } }
  END { for (i = 1; i <= found; i++) { hex = order[i]
          # One line may be the first for several numbers; it is printed once.
          if (first[hex] in printed) { at = printed[first[hex]]; note[at] = note[at] ", " hex; more[at] += lines[hex] - 1; continue }
          out[++n] = first[hex]; printed[first[hex]] = n; note[n] = hex; more[n] = lines[hex] - 1 }
        for (i = 1; i <= n; i++) {
          sub(/: /, ": [" note[i] (more[i] ? ", " more[i] " more" : "") "] ", out[i]); print out[i] } }' >"$tmp/memory"

# Checks that are gone from tests/. #62 wrote a script anew and lost two guards against a run
# without a test. A line that stands somewhere in the new tests is only moved.
grep -E '^tests/' "$tmp/added" | sed -E 's/^[^ ]+: //; s/^[[:space:]]+//; s/[[:space:]]+$//' | sort -u >"$tmp/now" || true
{ grep -E '^tests/' "$tmp/removed" || true; } |
  { grep -E 'FAIL|CHECK|ok:|assert|\[ .* -(gt|ge|eq|ne|lt|le) [0-9]+ \]|: [[:space:]]*(expect|check) ' || true; } |
  awk -v now="$tmp/now" 'BEGIN { while ((getline line < now) > 0) kept[line] = 1 }
    { text = $0; sub(/^[^ ]+: /, "", text); sub(/^[ \t]+/, "", text); sub(/[ \t]+$/, "", text) }
    !(text in kept)' >"$tmp/gone"

# Checks of the reference that a test taken from it lacks: a line of the reference's file at the
# same path that checks or names an expected end, and that stands nowhere in the new file. #87 and
# #95 imported tests cut short, and the list above saw none of it: a new file removes no lines
# (milestone 3). REFERENCE is the reference checkout at the reference commit. In the sandbox the
# loop mounts it at the default path; the driver names its own. Empty: no reference, no list. The
# runners (run.sh, lib.sh) gather every area's tests and are left out: an import takes only a
# part of them. Blanks and a trailing // comment do not count. A line that stands in the new file
# with other numbers is marked: this title's linear heap moved 23 stop lines of #96 so.
REFERENCE=${REFERENCE-$HOME/Projekte/Okarina-RGDS}
: >"$tmp/cut"
if [ -n "$REFERENCE" ] && [ -d "$REFERENCE/tests" ]; then
  git diff --no-renames --name-only --diff-filter=AM "$1" "$2" -- tests/ |
    { grep -vE '(^|/)(run|lib)\.sh$' || true; } |
    while read -r f; do
      [ -f "$REFERENCE/$f" ] || continue
      git show "$2:$f" | awk -v file="$f" '
        function norm(s) {
          sub(/^[ \t]+/, "", s); sub(/[ \t\r]+$/, "", s)
          if (s !~ /^\/\//) sub(/[ \t]+\/\/.*$/, "", s)
          gsub(/[ \t]+/, " ", s); return s }
        function checks(raw,  s) {
          if (raw ~ /^\/\/[ \t]*(expect-[a-z-]+|frames|save-[a-z]+|romfs):/) return 1
          s = raw; sub(/^[ \t]+/, "", s)
          if (s ~ /^(\/\/|\/\*|\*|#)/) return 0
          return s ~ /FAIL|CHECK|ok:|assert|expect|\[ .* -(gt|ge|eq|ne|lt|le) [0-9]+ \]/ }
        function shape(s) { gsub(/0[xX][0-9A-Fa-f]+|[0-9]+/, "#", s); return s }
        FILENAME == "-" { have[norm($0)] = 1; like[shape(norm($0))] = 1; next }
        checks($0) && !(norm($0) in have) {
          printf "%s:%d: %s%s\n", file, FNR, shape(norm($0)) in like ? "[other numbers] " : "", norm($0) }' - "$REFERENCE/$f"
    done >"$tmp/cut"
  cut_question="The line numbers are the reference's, in $REFERENCE. Was the check changed for this game, or cut? A cut check comes back, or the ticket keeps it out, or later.md names the ticket that brings it."
else
  cut_question="No reference checkout at '${REFERENCE}': compare an imported test with its reference by hand."
fi

# An assumption is a claim about the code beside it and about what nobody knows. #51 waited for the
# maintainer because the first was wrong.
grep -E 'ASSUMPTION' "$tmp/added" >"$tmp/assumptions" || true

# Named pages that the change's SOURCES.md does not list.
git show "$2:docs/reference/SOURCES.md" 2>/dev/null | grep -oE '<https://[^>]+>' | tr -d '<>' >"$tmp/listed" || true
{ grep -vE '^docs/reference/' "$tmp/added" || true; } | { grep -oE '^[^ ]+: |https://[^] )>"`,;]+' || true; } | awk '
  /^https:/ { sub(/[.:]+$/, ""); sub(/#.*/, ""); print at " " $0; next } { at = $1 }' |
  while read -r at page; do grep -qxF -- "$page" "$tmp/listed" || echo "$at $page"; done >"$tmp/unlisted"

list "Numbers that may be addresses of a game" \
  "Is it an address in a game's image? Then it belongs in the title row or in docs/titles/, not here." "$tmp/addresses"
list "Claims with a source" \
  "Is the named page listed in docs/reference/SOURCES.md, and does it say this? Was the measurement made in this repository?" "$tmp/sources"
list "Possible leftovers of the imported project" \
  "Does the line still point to a game, a card, a round or a note that does not exist here?" "$tmp/leftovers"
list "New assumptions" \
  "Read the whole comment. Does the code beside it do what it says? Does a saved page, docs/titles/msr.md or the game's image answer it already? Then it is a fact with a source, or it is wrong." "$tmp/assumptions"
list "Pages that SOURCES.md does not list" \
  "Save the page with tools/fetch-reference.sh and compare the claim with it, or take the claim out. An address that is no source may stay." "$tmp/unlisted"
list "Memory addresses and sizes" \
  "Does it hold for every title? Read the page it comes from for a condition, such as a kernel version, and check it against docs/titles/msr.md." "$tmp/memory"
list "Checks removed from tests/" \
  "The line numbers are the old ones. Does another check see the same fault now? If not, the check comes back." "$tmp/gone"
list "Checks of the reference that an imported test lacks" "$cut_question" "$tmp/cut"
