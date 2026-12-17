#!/usr/bin/env python3
"""A stand-in for `gh` that remembers: tickets, milestones and pull requests in one JSON file, the
branches in a bare repository. It knows the calls the loop makes and refuses every other one.

FAKE_GH names the folder: state.json, origin.git, and `log`, where every call is written down.
state.json: {"issues": [{number, title, body, state, author, labels, milestone, comments}],
"milestones": [{number, title, description, state}], "prs": [{number, title, body, head, base,
state, comments}]}. Like GitHub, it closes a ticket for `Closes #n` only on a merge into main.
"""
import json
import os
import re
import subprocess
import sys
import tempfile

HOME = os.environ["FAKE_GH"]
STATE = os.path.join(HOME, "state.json")
ORIGIN = os.path.join(HOME, "origin.git")


def refuse(why):
    print(f"fake gh: {why}: {' '.join(sys.argv[1:])}", file=sys.stderr)
    sys.exit(1)


def git(*args, cwd=ORIGIN):
    return subprocess.run(["git", "-c", "user.name=gh", "-c", "user.email=gh@example.com", *args], cwd=cwd,
                          check=True, capture_output=True, text=True).stdout.strip()


def options(args):
    """The words and the options of a call; an option given twice keeps both values."""
    words, opts = [], {}
    flags = {"--squash", "--force"}
    i = 0
    while i < len(args):
        if args[i].startswith("-") and args[i] not in flags:
            opts.setdefault(args[i], []).append(args[i + 1])
            i += 1
        elif args[i].startswith("-"):
            opts[args[i]] = [True]
        else:
            words.append(args[i])
        i += 1
    return words, opts


def answer(value, opts):
    text = json.dumps(value)
    if "--jq" in opts:
        text = subprocess.run(["jq", "-r", opts["--jq"][0]], input=text, capture_output=True, text=True, check=True).stdout
    sys.stdout.write(text if text.endswith("\n") or not text else text + "\n")


def merge(base, head, message, squash):
    """Merge one branch of origin.git into another; False when they conflict."""
    with tempfile.TemporaryDirectory() as tree:
        git("clone", "-q", ORIGIN, tree, cwd=HOME)
        git("checkout", "-q", base, cwd=tree)
        try:
            git("merge", "-q", *(["--squash"] if squash else ["--no-ff", "-m", message]), f"origin/{head}", cwd=tree)
        except subprocess.CalledProcessError:
            return False
        if squash:
            git("commit", "-q", "-m", message, cwd=tree)
        git("push", "-q", "origin", base, cwd=tree)
    return True


def main():
    args = sys.argv[1:]
    with open(os.path.join(HOME, "log"), "a", encoding="utf8") as f:
        f.write(" ".join(args).replace("\n", " ") + "\n")
    with open(STATE, encoding="utf8") as f:
        s = json.load(f)
    words, o = options(args)
    one = lambda name, default=None: o.get(name, [default])[0]
    body = lambda: open(one("--body-file"), encoding="utf8").read()
    call = " ".join(words[:2])
    number = int(words[2]) if len(words) > 2 and words[2].isdigit() else None
    find = lambda kind: next((x for x in s[kind] if x["number"] == number), None) or refuse(f"no such {kind}")
    fresh = lambda: max([x["number"] for x in s["issues"] + s["prs"]], default=0) + 1

    if call == "repo view":
        answer({"owner": {"login": "owner"}}, o)
    elif call == "issue list":
        if "--label" in o or "--search" in o:
            refuse("GitHub's search index lags")
        want = one("--state").upper()
        answer([i for i in s["issues"] if want in ("ALL", i["state"])], o)
    elif call == "issue view":
        answer(find("issues"), o)
    elif call == "issue edit":
        i = find("issues")
        i["labels"] = [x for x in i["labels"] if x["name"] not in o.get("--remove-label", [])]
        for name in o.get("--add-label", []):
            if name not in [x["name"] for x in i["labels"]]:
                i["labels"].append({"name": name})
    elif call == "issue comment":
        find("issues")["comments"].append({"author": {"login": "owner"}, "body": body()})
    elif call == "issue close":
        i = find("issues")
        i["state"] = "CLOSED"
        i["comments"].append({"author": {"login": "owner"}, "body": one("--comment")})
    elif call == "issue create":
        m = next((m for m in s["milestones"] if m["title"] == one("--milestone")), None)
        if "--milestone" in o and not m:
            refuse("no such milestone")
        n = fresh()
        s["issues"].append({"number": n, "title": one("--title"), "body": body(), "state": "OPEN",
                            "author": {"login": "owner"}, "comments": [], "milestone": m and {"number": m["number"], "title": m["title"]},
                            "labels": [{"name": name} for name in o.get("--label", [])]})
        print(f"https://github.com/owner/repo/issues/{n}")
    elif call == "pr list":
        want = one("--state", "open").upper()
        answer([{**p, "headRefName": p["head"], "author": {"login": "owner"}, "isCrossRepository": False} for p in sorted(s["prs"], key=lambda p: -p["number"])
                if want in ("ALL", p["state"]) and one("--head", p["head"]) == p["head"] and one("--base", p["base"]) == p["base"]], o)
    elif call == "pr create":
        git("rev-parse", f"refs/heads/{one('--head')}")
        s["prs"].append({"number": fresh(), "title": one("--title"), "body": body(), "head": one("--head"),
                         "base": one("--base"), "state": "OPEN", "comments": []})
    elif call == "pr comment":
        find("prs")["comments"].append(body())
    elif call == "pr edit":
        find("prs").update({"body": body(), "title": one("--title", find("prs")["title"])})
    elif call == "pr merge":
        p = find("prs")
        if one("--match-head-commit", "") not in ("", git("rev-parse", f"refs/heads/{p['head']}")):
            refuse("the head moved")
        if not merge(p["base"], p["head"], f"{p['title']} (#{number})", "--squash" in o):
            refuse("conflict")
        p["state"] = "MERGED"
        if p["base"] == "main":
            for n in re.findall(r"Closes #(\d+)", p["body"]):
                next(i for i in s["issues"] if i["number"] == int(n))["state"] = "CLOSED"
    elif words[0] == "api" and words[1].split("?")[0].endswith("/milestones"):
        for m in s["milestones"]:
            m["open_issues"] = sum(i["state"] == "OPEN" and (i["milestone"] or {}).get("number") == m["number"] for i in s["issues"])
        answer([m for m in s["milestones"] if m["state"] == "open"], o)
    elif words[0] == "api" and one("-X") == "PATCH" and "/milestones/" in words[1]:
        number = int(words[1].rsplit("/", 1)[1])
        find("milestones")["state"] = dict(f.split("=", 1) for f in o["-f"])["state"]
    elif words[0] == "api" and one("-X") == "POST" and words[1].endswith("/merges"):
        f = dict(f.split("=", 1) for f in o["-f"])
        if not merge(f["base"], f["head"], f["commit_message"], False):
            refuse("merge conflict (409)")
    else:
        refuse("unknown call")
    with open(STATE + ".new", "w", encoding="utf8") as f:
        json.dump(s, f, indent=1)
    os.replace(STATE + ".new", STATE)


if __name__ == "__main__":
    main()
