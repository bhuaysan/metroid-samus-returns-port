#!/bin/sh
# Run the guest loader on this host, under qemu-arm.
# Usage: sh tools/run-guest.sh <image.elf> [seconds] [guest-binary] [guest options...]
#        defaults: 30 seconds, build/guest/guest; options go to the guest after the image,
#        so seconds and guest-binary must be given first.
# Exit code: the guest's own (0 EXIT, 2 refused, 3 STOP), or 137 when the time limit killed it.
#
# Two things here are load-bearing:
#   unshare -Urpf   a private pid namespace. The 32-bit C library refuses process ids above
#                   65535, and a desktop hands those out; inside the namespace they start at 1.
#   timeout         as a child of the namespace's first process. As that first process
#                   itself it fails with exit 125, and outside the namespace it cannot kill
#                   the guest - a hanging guest would then hang the caller.
#   --foreground    timeout stays in the caller's process group instead of making its own.
#                   A terminal's ^C or hangup is sent to the whole foreground group, so it
#                   reaches qemu-arm too. On the time limit timeout signals only its direct
#                   child (qemu-arm, one process; its guest threads die with it) and not the
#                   group; the namespace ends with its first process, which takes anything
#                   left with it.
# A guest that crashes writes no core file: qemu's would be the guest's memory in the
# working directory.
set -eu
ulimit -c 0
IMAGE=${1:?usage: run-guest.sh <image.elf> [seconds] [guest-binary]}
SECONDS_LIMIT=${2:-30}
GUEST=${3:-build/guest/guest}
# The default binary is built only by tools/build-guest.sh; preflight does not refresh it.
if [ -z "${3:-}" ] && [ -e "$GUEST" ] &&
   [ -n "$(find runtime -type f -newer "$GUEST" 2>/dev/null | head -n 1)" ]; then
  echo "run-guest: warning: $GUEST is older than runtime/ sources — run sh tools/build-guest.sh" >&2
fi
if [ $# -gt 3 ]; then shift 3; else shift $#; fi
exec unshare -Urpf --mount-proc sh -c \
  'g=$1 i=$2 s=$3; shift 3; timeout --foreground -s KILL "$s" qemu-arm "$g" "$i" "$@"; exit $?' \
  run-guest "$GUEST" "$IMAGE" "$SECONDS_LIMIT" "$@"
