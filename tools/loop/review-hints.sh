#!/bin/sh
# Lines of a change that a reviewer must not miss, found by a search instead of by attention:
# one session of two passed a change with title addresses in general code (measured on #35).
#
# Usage: sh tools/loop/review-hints.sh <base commit> <commit>
# Prints six lists in Markdown, each line as `file:line: text`. A line here is a question, not a
# fault. A list is cut after MAX_HINTS lines (80) and says so.
set -eu

MAX=${MAX_HINTS:-80}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# Every added line as <file>:<line>: <text>.
git diff -U0 --no-renames --no-ext-diff --no-textconv --no-color --no-prefix "$1" "$2" | awk '
  /^diff --git / { head = 1; next }
  head && /^\+\+\+ / { file = substr($0, 5); next }
  /^@@ / { head = 0; split($3, at, ","); n = substr(at[1], 2) + 0; next }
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
grep -iE 'ocarina|oot3d|zelda|hyrule|\b(oot|usa|jpn)\b|\b(ledger|card|round|roadmap|spike|falsif[a-z]*|overnight|planning) ?[0-9]*\b|§|\([A-Z]?[0-9]{2,3}[a-z]?(-[a-z])?[,)]|\(the note' \
  "$tmp/added" >"$tmp/leftovers" || true

# Page-aligned numbers of eight digits from 0x04000000 to 0x3fffffff: the guest's memory. #43 kept
# the address another title has for its linear heap, and two reviews passed it.
grep -E '^(runtime|app|tests|tools)/' "$tmp/added" |
  grep -E '0x(0[4-9A-Fa-f]|[123][0-9A-Fa-f])[0-9A-Fa-f]{3}000u?l*([^0-9A-Fa-f]|$)' >"$tmp/memory" || true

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
