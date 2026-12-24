#!/bin/sh
# Plant a fresh host save directory for one guest test before it runs.
# Usage: sh tests/guest/save_dir.sh <test.c> <save-dir>
#
# Directives in the test source (one per line):
#   // save-file: <text>   savedata/read.bin with <text> and a line break
#   // save-link: <name>   savedata/<name> as a symbolic link to read.bin
#   // save-outlink: <name>   savedata/<name> (its directories made) as a symbolic link to the
#                       directory outside/ beside savedata/, which holds kept.txt
#   // save-fifo: <name>   savedata/<name> as a FIFO
#   // save-planted: <path> <text>   savedata/<path> (its directories made) with <text> and a
#                       line break; any number of them: a save from an earlier run
set -eu
src=$1
dir=$2
rm -rf "$dir"
mkdir -p "$dir"
savedata=$dir/savedata

text=$(sed -n 's|^// save-file: ||p' "$src" | head -n 1)
if [ -n "$text" ]; then
  mkdir -p "$savedata"
  printf '%s\n' "$text" >"$savedata/read.bin"
fi

link=$(sed -n 's|^// save-link: ||p' "$src" | head -n 1)
if [ -n "$link" ]; then
  mkdir -p "$savedata"
  ln -s read.bin "$savedata/$link"
fi

outlink=$(sed -n 's|^// save-outlink: ||p' "$src" | head -n 1)
if [ -n "$outlink" ]; then
  mkdir -p "$dir/outside" "$(dirname "$savedata/$outlink")"
  printf 'outside\n' >"$dir/outside/kept.txt"
  ln -s "$(cd "$dir/outside" && pwd)" "$savedata/$outlink"
fi

fifo=$(sed -n 's|^// save-fifo: ||p' "$src" | head -n 1)
if [ -n "$fifo" ]; then
  mkdir -p "$savedata"
  mkfifo "$savedata/$fifo"
fi

sed -n 's|^// save-planted: ||p' "$src" | while IFS=' ' read -r name text; do
  mkdir -p "$(dirname "$savedata/$name")"
  printf '%s\n' "$text" >"$savedata/$name"
done
