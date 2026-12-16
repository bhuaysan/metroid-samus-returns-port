#!/bin/sh
# Install the repository's local hooks.
#
# Hooks live in .git/hooks and are therefore not versioned, so this script is how
# a checkout gets them. It is deliberately thin: the hooks call the same
# tools/preflight.sh that defines green, so there is only one definition.
#   pre-commit  the fast stage (preflight --fast): build, guard, the areas the staged change touches
#   pre-push    the full stage (preflight): every test area and the guard
# .git/hooks is shared by every worktree of the checkout: install only from a checkout whose
# tools/preflight.sh has --fast, or every commit in the others breaks.
#
# Usage: sh tools/install-hooks.sh                  write both hooks
#        sh tools/install-hooks.sh --print <hook>   print one hook's text, write nothing
#
# Bypass for work in progress with `git commit --no-verify`; the pre-push hook is
# the one that matters, because that is the point where work becomes shared.
set -eu
cd "$(dirname "$0")/.."

hook_text() {
  case "$1" in
    pre-commit) cat <<'HOOK'
#!/bin/sh
# Fast stage on every commit (tools/preflight.sh --fast): the host build, the guard and the
# test areas the staged change touches (tools/test-areas.sh).
set -eu
cd "$(git rev-parse --show-toplevel)"
for v in $(git rev-parse --local-env-vars); do unset "$v"; done
exec sh tools/preflight.sh --fast
HOOK
      ;;
    pre-push) cat <<'HOOK'
#!/bin/sh
# Full stage before anything leaves this machine.
set -eu
cd "$(git rev-parse --show-toplevel)"
for v in $(git rev-parse --local-env-vars); do unset "$v"; done
exec sh tools/preflight.sh
HOOK
      ;;
    *) echo "install-hooks: no hook named '$1' (pre-commit, pre-push)" >&2; return 2 ;;
  esac
}

if [ "${1:-}" = --print ]; then
  hook_text "${2:-}"
  exit $?
fi

H=$(git rev-parse --git-path hooks)
mkdir -p "$H"
hook_text pre-commit >"$H/pre-commit"
hook_text pre-push >"$H/pre-push"
chmod +x "$H/pre-commit" "$H/pre-push"
printf 'installed:\n  %s/pre-commit  fast stage (preflight --fast)\n  %s/pre-push    full stage (preflight)\n' "$H" "$H"
