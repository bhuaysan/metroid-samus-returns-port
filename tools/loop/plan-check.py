#!/usr/bin/env python3
"""Check the tickets a planner proposes, before the driver creates them.

Usage: python3 -I plan-check.py <directory with 1.md, 2.md, 3.md> <tickets.json>
tickets.json: every ticket of the repository, [{"number", "title", "state"}].

A proposal is a Markdown file: "# <title>", then the sections "## Source", "## What comes",
"## What stays out" and "## Done when", the last with one command in backticks. "Blocked by #12"
names a ticket, "Blocked by proposal 1" an earlier proposal.

Prints one JSON object per accepted proposal: {"file", "title", "body", "blockers", "proposals",
"guarded"}. `guarded`: it asks for a change only the maintainer may make: "What comes" names a
guarded path that "What stays out" does not name too. #163 and #164 named AGENTS.md and
ALLOWED-HOSTS in "What comes" only to cite them, and kept both out. Each refusal is one line on
stderr: "plan: STOP <file>: <why>".
"""
import json
import os
import re
import sys

MOST = 3
SECTIONS = ("Source", "What comes", "What stays out", "Done when")
COMMAND = re.compile(r"`[^`\n]*\b(sh tests/run\.sh|sh tools/|cmake |python3 tools/)[^`\n]*`")
GUARDED = re.compile(r"AGENTS\.md|CLAUDE\.md|ALLOWED-HOSTS|tools/loop/|tools/(preflight|guard-repo|install-hooks|"
                     r"fetch-reference)\.sh|tests/lib\.sh|tests/(?:tools|loop)/")


def plain(title):
    return re.sub(r"[^a-z0-9]+", " ", title.lower()).strip()


def sections(body):
    """The text under each second-level heading."""
    parts = re.split(r"^## +(.+?) *$", body, flags=re.M)
    return dict(zip(parts[1::2], parts[2::2]))


def named(text):
    """The guarded paths a text names, each to its end: tools/loop/run.sh, not tools/loop/."""
    return {(m.group(0) + re.match(r"[\w./-]*", text[m.end():]).group(0)).rstrip(".")
            for m in GUARDED.finditer(text)}


def guarded(found):
    """Whether "What comes" names a guarded path that "What stays out" does not name as well."""
    return bool(named(found["What comes"]) - named(found.get("What stays out", "")))


def check(text, known, taken, earlier):
    """The accepted proposal, or a string that says why not."""
    first, _, body = text.partition("\n")
    title, body = first[2:].strip(), body.strip()
    if not first.startswith("# ") or not 10 <= len(title) <= 120:
        return "the first line is not a title of 10 to 120 characters"
    if plain(title) in taken:
        return f"a ticket has this title already: {title}"
    if not 200 <= len(body) <= 12000:
        return "the text is not between 200 and 12000 characters long"
    found = sections(body)
    for name in SECTIONS:
        if not found.get(name, "").strip():
            return f"the section '## {name}' is missing or empty"
    if not COMMAND.search(found["Done when"]):
        return "'## Done when' has no check command of this repository in backticks"
    lines = [line for line in body.split("\n") if "Blocked by" in line]
    blockers = sorted({int(n) for line in lines for n in re.findall(r"#(\d+)", line)})
    proposals = sorted({int(n) for line in lines for n in re.findall(r"proposal (\d+)", line)})
    for n in blockers:
        if n not in known:
            return f"it is blocked by #{n}, which is no ticket"
    for n in proposals:
        if n not in earlier:
            return f"it is blocked by proposal {n}, which was not accepted before it"
    return {"title": title, "body": body, "blockers": blockers, "proposals": proposals,
            "guarded": guarded(found)}


def main():
    folder, tickets = sys.argv[1], json.load(open(sys.argv[2], encoding="utf8"))
    known = {t["number"] for t in tickets}
    taken = {plain(t["title"]) for t in tickets}
    earlier = set()
    names = sorted(os.listdir(folder)) if os.path.isdir(folder) and not os.path.islink(folder) else []
    for name in names:
        path = os.path.join(folder, name)
        number = re.fullmatch(r"([1-9])\.md", name)
        if not number or int(number[1]) > MOST:
            result = f"only 1.md to {MOST}.md are read"
        elif os.path.islink(path) or not os.path.isfile(path):
            result = "not a plain file"
        else:
            with open(path, "rb") as f:
                result = check(f.read(20000).decode("utf8", "replace"), known, taken, earlier)
        if isinstance(result, str):
            print(f"plan: STOP {name}: {result}", file=sys.stderr)
            continue
        earlier.add(int(number[1]))
        taken.add(plain(result["title"]))
        print(json.dumps({"file": int(number[1]), **result}))


if __name__ == "__main__":
    main()
