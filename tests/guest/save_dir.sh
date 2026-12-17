#!/bin/sh
# Plant a fresh host save directory for one guest test before it runs.
# Usage: sh tests/guest/save_dir.sh <test.c> <save-dir>
#
# Directives in the test source (one per line):
#   // save-file: <name> <size>   savedata/<name> with the synthetic byte pattern and marker
#   // save-link: <name> <target> savedata/<name> as a symbolic link to <target>
#   // save-fifo: <name>          savedata/<name> as a FIFO
set -eu
src=$1
dir=$2
rm -rf "$dir"
mkdir -p "$dir"
savedata=$dir/savedata

while IFS= read -r line || [ -n "$line" ]; do
  case "$line" in
    "// save-file:"*)
      set -- ${line#// save-file:}
      name=${1:?save-file needs a name}
      size=${2:?save-file needs a size}
      mkdir -p "$savedata"
      python3 - "$savedata/$name" "$size" <<'PY'
import sys
path = sys.argv[1]
size = int(sys.argv[2], 0)
data = bytearray((i ^ (i >> 8)) & 0xFF for i in range(size))
marker = b"guest save 052"
offset = 0x40
if offset + len(marker) <= size:
    data[offset:offset + len(marker)] = marker
with open(path, "wb") as f:
    f.write(data)
PY
      ;;
    "// save-link:"*)
      set -- ${line#// save-link:}
      name=${1:?save-link needs a name}
      target=${2:?save-link needs a target}
      mkdir -p "$savedata"
      ln -s "$target" "$savedata/$name"
      ;;
    "// save-fifo:"*)
      set -- ${line#// save-fifo:}
      name=${1:?save-fifo needs a name}
      mkdir -p "$savedata"
      mkfifo "$savedata/$name"
      ;;
  esac
done < "$src"
