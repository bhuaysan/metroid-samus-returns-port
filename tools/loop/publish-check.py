#!/usr/bin/env python3
"""Refuse text that carries bytes of the game, before it becomes public.

Usage: <text> | python3 -I tools/loop/publish-check.py <build/import/code.elf> [public-files]
public-files: `git ls-tree -r` of a commit that is public already.

The driver (run.sh) sends everything a ticket would publish through this: the diff of every
commit, the commit messages and the pull request's title and text. Two things are refused:

  * 16 bytes in a row that also stand in the game image, written as hex words (0x...), as \\x
    escapes or as a plain hex string. Windows with fewer than 6 different byte values are passed
    over: zeros and small counters are in every program.
  * a binary file: nobody can read in the diff what it holds. One that is byte for byte a file of
    public-files passes; git's blob name in the diff's index line (--full-index) says so.

It compares with code.elf only, not with the RomFS, and it knows hex only: a guard against an
accident, not against intent. It prints line numbers, never the bytes.

Exit: 0 and "PUBLISH: ok", 1 and "PUBLISH: STOP ...", 2 for a wrong call.
"""
import re
import sys

WINDOW = 16
MIN_VALUES = 6
INDEX = re.compile(r"index [0-9a-f]{40}\.\.([0-9a-f]{40})( [0-7]{6})?")
TOKEN = re.compile(r"0[xX]([0-9a-fA-F]+)|\\x([0-9a-fA-F]{2})|\b((?:[0-9a-fA-F]{2}[ :,]?){16,})(?![0-9a-zA-Z])")


def token_bytes(m):
    """The bytes one match stands for: a 0x word little-endian, the others in written order."""
    if m.group(1):
        digits = m.group(1)
        size = next((s for s in (1, 2, 4, 8) if len(digits) <= 2 * s), None)
        if size is None:
            return bytes.fromhex(digits if len(digits) % 2 == 0 else "0" + digits)
        return int(digits, 16).to_bytes(size, "little")
    return bytes.fromhex(m.group(2) or re.sub(r"[ :,]", "", m.group(3)))


def check(lines, image, public=frozenset()):
    """The finding as text, or None."""
    run = bytearray()   # the bytes of hex tokens on lines without a break between them
    first = 0           # the line the run started on
    seen = set()
    before = ""         # the line before this one
    for n, line in enumerate(lines, 1):
        last, before = before, line
        if line.startswith("Binary files ") and line.rstrip().endswith(" differ"):
            blob = INDEX.fullmatch(last.rstrip())
            if blob and blob.group(1) in public:
                continue
            return f"a binary file (line {n} of the text to publish)"
        if line.startswith("-"):
            continue    # a removed line is public already
        found = [token_bytes(m) for m in TOKEN.finditer(line)]
        if not found:
            run.clear()
            continue
        if not run:
            first = n
        for data in found:
            start = max(0, len(run) - WINDOW + 1)
            run += data
            for i in range(start, len(run) - WINDOW + 1):
                window = bytes(run[i:i + WINDOW])
                if window in seen or len(set(window)) < MIN_VALUES:
                    continue
                seen.add(window)
                if window in image:
                    return f"{WINDOW} bytes of the game image (lines {first}-{n} of the text to publish)"
    return None


def main():
    if len(sys.argv) not in (2, 3):
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 2
    with open(sys.argv[1], "rb") as f:
        image = f.read()
    if len(image) < WINDOW:
        print("PUBLISH: STOP the game image is empty", file=sys.stderr)
        return 2
    public = set()
    if len(sys.argv) == 3:
        with open(sys.argv[2], encoding="utf8", errors="replace") as f:
            public = {line.split()[2] for line in f if " blob " in line}
    text = sys.stdin.buffer.read().decode("utf8", "replace")
    finding = check(text.split("\n"), image, public)
    if finding:
        print(f"PUBLISH: STOP {finding}")
        return 1
    print("PUBLISH: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
