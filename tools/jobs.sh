#!/bin/sh
# How many compile jobs a build of the gate starts at once: the preflight's CMake build,
# tests/guest/build.sh and tools/linux/build.sh.
#
#   sh tools/jobs.sh      prints the number
#
# MSR_JOBS=<n> sets it (a positive number). Without it: half the cores, and no more than one job
# per 512 MiB of MemAvailable, at least 1. A build of all 182 objects with -j6 peaked at 1291 MiB,
# about 215 MiB a job (measured on the host, 16 cores, 2026-12-20, #229); 512 MiB leaves room for
# the larger units. MSR_MEMINFO names another meminfo file (the test's stand-in).
set -eu
if [ -n "${MSR_JOBS+x}" ]; then
  case "$MSR_JOBS" in
    '' | *[!0-9]* | 0 | 0*) echo "jobs: MSR_JOBS must be a positive number, not '$MSR_JOBS'" >&2; exit 2 ;;
  esac
  echo "$MSR_JOBS"
  exit 0
fi
cores=$(nproc 2>/dev/null || echo 1)
n=$((cores / 2))
mem=${MSR_MEMINFO:-/proc/meminfo}
if [ -r "$mem" ]; then
  kb=$(awk '$1 == "MemAvailable:" { print $2; exit }' "$mem")
  if [ -n "$kb" ]; then
    m=$((kb / 524288))
    [ "$m" -ge "$n" ] || n=$m
  fi
fi
[ "$n" -ge 1 ] || n=1
echo "$n"
