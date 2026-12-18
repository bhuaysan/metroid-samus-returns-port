#!/usr/bin/env python3
"""Diff the game's service requests in two svc traces.

  python3 tools/trace-diff.py <ours.txt> <azahar.txt>   first differing request per thread
  python3 tools/trace-diff.py sites <trace.txt>          "addr imm" per svc site, for
                                                         tools/azahar-svctrace.py's TRACE_SITES

Both traces have the lines of the guest's --svc-trace (runtime/hle/svc.cpp) and of
tools/azahar-svctrace.py: "svc 0xNN th=T r0=.. r1=.. r2=.. r3=.. r4=.. lr=.. site=S
[cmd=w0,w1,w2,w3]" per call, and after each SendSyncRequest "ret th=T site=S r0=R
reply=w0,w1,w2,w3". Lines starting with '#' are comments.

Handles and thread numbers differ between the two, so neither is compared as a value:
- a session is named by the service it was asked for: the session RegisterClient (0x00010002)
  is sent on is "srv:"; GetServiceHandle (0x00050100) names the handle in its reply's word 3 by
  the name in its request's words 1-2 (length word 3); any
  other reply with two or more translate words names the handle in word 3
  "<service>/<command header>#<k>", k counting such replies per service and command;
- a thread is named by the site of its first request and its rank among the threads whose first
  request is there, in the order they first appear.
Then each thread's requests are compared in order: site, service, command header, the svc's
result (r0), the reply header and the reply's result (word 1). Exit 0: no difference; 1: a
difference; 2: a trace has no request.
"""
import difflib
import re
import sys

ENTRY = re.compile(r"^svc 0x([0-9a-f]{2}) th=(\d+) r0=([0-9a-f]{8}) r1=[0-9a-f]{8} r2=[0-9a-f]{8} "
                   r"r3=[0-9a-f]{8} r4=[0-9a-f]{8} lr=[0-9a-f]{8} site=([0-9a-f]{8})"
                   r"(?: cmd=([0-9a-f]{8}),([0-9a-f]{8}),([0-9a-f]{8}),([0-9a-f]{8}))?$")
RET = re.compile(r"^ret th=(\d+) site=([0-9a-f]{8}) r0=([0-9a-f]{8})"
                 r"(?: reply=([0-9a-f]{8}),([0-9a-f]{8}),([0-9a-f]{8}),([0-9a-f]{8}))?$")


def service_name(w1, w2, length):
    raw = w1.to_bytes(4, "little") + w2.to_bytes(4, "little")
    return raw[:min(length, 8)].split(b"\0")[0].decode("ascii", "replace")


def requests(path):
    """Per thread name, the list of (site, service, cmd0, r0, reply0, reply1)."""
    names, seen = {}, {}          # handle -> name; (service, cmd0) -> replies with a handle
    pending, unnamed = {}, {}     # thread -> its open request; thread -> unnamed handle count
    per_thread, order = {}, []    # gdb/guest thread -> requests; threads by first request
    for line in open(path, encoding="utf-8"):
        line = line.rstrip("\n")
        m = ENTRY.match(line)
        if m:
            if int(m.group(1), 16) == 0x32 and m.group(5) is not None:
                th = int(m.group(2))
                pending[th] = (int(m.group(3), 16), m.group(4), [int(m.group(i), 16) for i in range(5, 9)])
            continue
        m = RET.match(line)
        if not m or int(m.group(1)) not in pending or m.group(4) is None:
            continue
        th = int(m.group(1))
        handle, site, cmd = pending.pop(th)
        reply = [int(m.group(i), 16) for i in range(4, 8)]
        if cmd[0] == 0x00010002 and handle not in names:
            names[handle] = "srv:"
        if handle not in names:
            unnamed[th] = unnamed.get(th, 0) + 1
            names[handle] = "?%d" % unnamed[th]   # by first use on its thread
        service = names[handle]
        if reply[1] == 0 and (reply[0] & 0x3F) >= 2:
            if cmd[0] == 0x00050100:
                names[reply[3]] = service_name(cmd[1], cmd[2], cmd[3])
            else:
                k = seen.get((service, cmd[0]), 0) + 1
                seen[(service, cmd[0])] = k
                names[reply[3]] = "%s/%08x#%d" % (service, cmd[0], k)
        if th not in per_thread:
            per_thread[th] = []
            order.append(th)
        per_thread[th].append((site, service, cmd[0], int(m.group(3), 16), reply[0], reply[1]))
    named, rank = {}, {}
    for th in order:
        first = per_thread[th][0][0]
        rank[first] = rank.get(first, 0) + 1
        named["%s#%d" % (first, rank[first])] = (th, per_thread[th])
    return named


FIELDS = ("site", "service", "cmd", "r0", "reply", "result")


def show(r):
    return "site %s %s cmd %08x -> r0 %08x reply %08x result %08x" % r


def diff(ours_path, theirs_path):
    ours, theirs = requests(ours_path), requests(theirs_path)
    if not ours or not theirs:
        print("trace-diff: no request in %s" % (ours_path if not ours else theirs_path))
        return 2
    found = 0
    for key in sorted(set(ours) | set(theirs)):
        if key not in ours or key not in theirs:
            side = "ours" if key in ours else "azahar"
            print("thread %s: only in %s (%d requests)" % (key, side, len((ours.get(key) or theirs[key])[1])))
            found = 1
            continue
        (tho, ro), (tha, ra) = ours[key], theirs[key]
        head = "thread %s (ours th=%d, azahar th=%d)" % (key, tho, tha)
        # Align by (site, service, command) first (difflib), so that a request one side makes
        # more often (a poll) shows as one inserted run instead of shifting every later pair;
        # then compare the results of the aligned pairs. A trace cut off by its limit ends early:
        # the run after the shorter side's last request is not compared.
        ko, ka = [r[:3] for r in ro], [r[:3] for r in ra]
        sm = difflib.SequenceMatcher(None, ko, ka, autojunk=False)
        kinds, first, pairs = {}, None, 0
        for op, i1, i2, j1, j2 in sm.get_opcodes():
            if op == "equal":
                for a, b in zip(range(i1, i2), range(j1, j2)):
                    pairs += 1
                    if ro[a] != ra[b]:
                        what = ",".join(f for f, x, y in zip(FIELDS, ro[a], ra[b]) if x != y)
                        k = ("reply", re.sub(r"#\d+$", "", ro[a][1]), ro[a][2], what)
                        kinds.setdefault(k, [0, a + 1])[0] += 1
                        if first is None or a < first[0]:
                            first = (a, ro[a], ra[b])
            elif not (i2 == len(ro) or j2 == len(ra)) or (i1 < len(ro) and j1 < len(ra) and op == "replace"):
                if i1 == len(ro) or j1 == len(ra):
                    continue   # the shorter trace ended: not a difference
                for side, rs, lo, hi in (("ours", ro, i1, i2), ("azahar", ra, j1, j2)):
                    for x in range(lo, hi):
                        k = ("only in " + side, re.sub(r"#\d+$", "", rs[x][1]), rs[x][2], "request")
                        kinds.setdefault(k, [0, i1 + 1])[0] += 1
                if first is None or i1 < first[0]:
                    first = (i1, ro[i1] if i1 < len(ro) else None, ra[j1] if j1 < len(ra) else None)
        if first is None:
            print("%s: no difference in %d aligned requests (ours %d, azahar %d)" % (head, pairs, len(ro), len(ra)))
            continue
        found = 1
        print("%s: first difference at our request %d (%d aligned, ours %d, azahar %d)"
              % (head, first[0] + 1, pairs, len(ro), len(ra)))
        print("  ours:   " + (show(first[1]) if first[1] else "-"))
        print("  azahar: " + (show(first[2]) if first[2] else "-"))
        for (how, svc, cmd, what), (count, at) in sorted(kinds.items(), key=lambda kv: kv[1][1]):
            print("  %s: %s cmd %08x (%s): %d, first at our request %d" % (how, svc, cmd, what, count, at))
    print("trace-diff: %s" % ("difference" if found else "no difference"))
    return found


def sites(path):
    out = {}
    for line in open(path, encoding="utf-8"):
        m = ENTRY.match(line.rstrip("\n"))
        if m:
            out[m.group(4)] = m.group(1)
    for site in sorted(out):
        print("%x %x" % (int(site, 16), int(out[site], 16)))
    return 0


if __name__ == "__main__":
    a = sys.argv[1:]
    if len(a) == 2 and a[0] == "sites":
        sys.exit(sites(a[1]))
    if len(a) == 2:
        sys.exit(diff(a[0], a[1]))
    sys.stderr.write(__doc__)
    sys.exit(2)
