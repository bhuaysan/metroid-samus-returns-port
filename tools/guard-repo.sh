#!/bin/sh
# Repository guard: fails if game data, derived artifacts or oversized blobs
# enter the repository. Run in CI and locally before committing.
set -eu
fail=0

die() { echo "GUARD: $1" >&2; fail=1; }

# A repository damaged into bare mode (or a directory outside any work tree) is not guarded:
# stop with a named line instead of running the checks against the wrong place.
inside=$(git rev-parse --is-inside-work-tree 2>/dev/null || true)
if [ "$inside" != true ]; then
  die "not inside a git work tree (git rev-parse --is-inside-work-tree: ${inside:-failed})"
  echo "GUARD: FAILED" >&2
  exit 1
fi

# 1. No ROM / container / extracted game data anywhere in the tree.
bad=$(git ls-files | grep -Ei '\.(cci|cia|cxi|3ds|app|ncch|romfs|zar|shbin|bcsar|bcstm|bffnt|zsi)$' || true)
[ -n "$bad" ] && die "game data tracked: $bad"

# 2. Generated game code must never be tracked.
bad=$(git ls-files | grep -E '^(build|gen|runtime/gen|extracted|assets|romfs)/' || true)
[ -n "$bad" ] && die "derived/build artifacts tracked: $bad"

# 3. No oversized blobs outside docs/ (screenshots of game content, dumps).
big=$(git ls-files -z | xargs -0 -r ls -l 2>/dev/null | awk '$5 > 1048576 {print $9}' \
      | grep -v '^docs/' || true)
[ -n "$big" ] && die "files over 1 MiB outside docs/: $big"

# 3b. A drop folder for the owner's own dumps must be ignored wholly, not just by
#     extension: a renamed or extension-less dump would otherwise pass rule 1.
for d in romfiles romfile ROMFILE savefiles Savefiles .roms dumps; do
  [ -d "$d" ] || continue
  bad=$(git ls-files "$d" || true)
  [ -n "$bad" ] && die "files under $d/ are tracked: $bad"
  git check-ignore -q "$d" || die "$d/ exists next to the repo but is not gitignored"
done

# 4. No secrets.
bad=$(git ls-files | grep -Ei '(\.jks|\.keystore|\.pem|keystore\.properties|^\.env)' || true)
[ -n "$bad" ] && die "signing material / secrets tracked: $bad"

if [ "$fail" -ne 0 ]; then
  echo "GUARD: FAILED" >&2
  exit 1
fi
echo "GUARD: ok"
