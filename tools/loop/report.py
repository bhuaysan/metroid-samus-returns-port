#!/usr/bin/env python3
"""Write the maintainer's report on one milestone, in German, from what the driver recorded.

Usage: python3 -I report.py --runs <runs/> --milestone <number> --title <name> --base <branch>
       --goal <goal> --ended <complete, or why it stopped> [--model <provider and model>] [--pr <number>] [--retro <file>] [--left <file>]
       [--conflicts <pull request>:<tried or next>,...]

It reads runs/*/summary.txt, runs/tickets.json and runs/frontier.tsv and adds nothing of its own:
no model writes it. The report stays on this machine.
"""
import argparse
import glob
import json
import os


def read(path, most=100000):
    try:
        with open(path, encoding="utf8", errors="replace") as f:
            return f.read(most)
    except OSError:
        return ""


def summaries(runs, milestone):
    """The runs of this milestone, the oldest first: their fields, and their folder."""
    found = []
    for path in sorted(glob.glob(os.path.join(runs, "*", "summary.txt"))):
        fields = {"dir": os.path.dirname(path)}
        for line in read(path).splitlines():
            name, _, value = line.partition(" ")
            fields.setdefault(name, value)
        if fields.get("milestone") == milestone:
            found.append(fields)
    return found


def duration(seconds):
    minutes = round(seconds / 60)
    return f"{minutes // 60} Std. {minutes % 60} Min." if minutes >= 60 else f"{minutes} Min."


def stopped_because(ended):
    """Why the driver stopped; a line of run.sh it has no German words for stays as it is."""
    known = {"": "Abgebrochen, zum Beispiel mit Strg+C.",
             "no ticket is ready": "Kein Ticket ist mehr bereit. Was noch offen ist, steht unten.",
             "runs/STOP": "Du hast mit der Datei runs/STOP angehalten."}
    return known.get(ended, f"`{ended}`")


def first_lines(text, most=3):
    lines = [line.strip() for line in text.splitlines() if line.strip() and not line.startswith("#")]
    return " ".join(lines[:most])[:400]


def main():
    p = argparse.ArgumentParser()
    for name in ("runs", "milestone", "title", "base", "goal", "ended"):
        p.add_argument("--" + name, required=True)
    p.add_argument("--model", default="")
    p.add_argument("--pr", default="")
    p.add_argument("--retro", default="")
    p.add_argument("--left", default="")
    p.add_argument("--conflicts", default="")
    a = p.parse_args()

    runs = summaries(a.runs, a.milestone)
    tickets = [t for t in json.loads(read(os.path.join(a.runs, "tickets.json"), -1) or "[]")
               if str((t.get("milestone") or {}).get("number", "")) == a.milestone]
    done = sorted((t for t in tickets if t["state"] == "CLOSED"), key=lambda t: t["number"])
    left = sorted((t for t in tickets if t["state"] == "OPEN"), key=lambda t: t["number"])
    work = {}
    for r in runs:
        if "ticket" in r:
            work.setdefault(int(r["ticket"]), []).append(r)
    complete = a.ended == "complete"
    conflicts = dict(c.split(":") for c in a.conflicts.split(",") if c)
    cost = sum(float(r.get("cost", 0)) for r in runs)
    seconds = sum(int(r.get("seconds", 0)) for r in runs)
    out = [f"# Meilenstein {a.milestone}: {a.title}: {'fertig' if complete else 'angehalten'}", ""]

    # What the last session found missing. Without its file nobody looked.
    looked = bool(a.left) and os.path.isfile(a.left)
    missing = looked and any(line.startswith("- ") for line in read(a.left).splitlines())
    if complete and missing:
        out += ["**Vor dem Merge lesen:** Es fehlt noch etwas, siehe \"Liegen geblieben\".", ""]
    if complete:
        out += [f"**Was du jetzt tun musst:** Pull-Request #{a.pr} ansehen und nach `main` mergen (als Merge-Commit)."
                " Danach startest du mit `sh tools/loop/start.sh` den nächsten Meilenstein.", ""]
    else:
        out += [f"**Warum angehalten:** {stopped_because(a.ended)}", "",
                "Mit `sh tools/loop/start.sh` geht es an derselben Stelle weiter.", ""]

    if complete:
        out += ["## Liegen geblieben", ""]
        if missing:
            out += ["Das hat die letzte Sitzung des Modells gefunden. Kein Ticket hat es gebracht.", "", read(a.left).strip()]
        elif looked:
            out.append("Nichts, sagt die letzte Sitzung des Modells.")
        else:
            out.append("Das hat niemand geprüft: die letzte Sitzung hat nichts dazu geschrieben.")
        out.append("")

    out += ["## Zahlen", "",
            f"- Tickets: {len(done)} erledigt, {len(left)} offen",
            f"- Arbeitszeit der Schleife: {duration(seconds)} (nur die Sitzungen des Modells)",
            f"- Kosten: {cost:.2f} USD",
            f"- Ziel: `{a.goal}`"]
    if a.model:
        out.append(f"- Modell: `{a.model}`")
    lines = [row.split("\t") for row in read(os.path.join(a.runs, "frontier.tsv")).splitlines()]
    lines = [row for row in lines if len(row) > 3 and row[3] == a.base]
    if lines:
        out += [f"- Das Spiel endete am Anfang mit: `{lines[0][2]}`", f"- und zuletzt mit: `{lines[-1][2]}`"]
    out.append("")

    waiting = [t for t in left if {"needs-human", "blocked"} & {label["name"] for label in t["labels"]}]
    if waiting:
        out += ["## Wartet auf dich", ""]
        for t in waiting:
            labels = {label["name"] for label in t["labels"]}
            tries = work.get(t["number"]) or [{}]
            # A try to resolve a conflict that came to nothing has no verdict; the one before counts.
            last = ([r for r in tries if r.get("verdicts", "none") != "none"] or tries)[-1]
            out.append(f"- **#{t['number']} {t['title']}** ({'braucht dich' if 'needs-human' in labels else 'gescheitert'})")
            if last.get("outcome", "").startswith("pr #"):
                out.append(f"  - Pull-Request {last['outcome'][3:]} ist offen, Urteil der Prüfer: {last.get('verdicts')},"
                           f" geschützte Dateien geändert: {'ja' if last.get('protected') == 'yes' else 'nein'}.")
                stuck = conflicts.get(last["outcome"][4:])
                if stuck:
                    out.append("  - Er hat einen Konflikt und lässt sich so nicht mergen. " + (
                        "Die Schleife hat versucht, ihn zu lösen, und es nicht geschafft." if stuck == "tried"
                        else "Die Schleife löst ihn beim nächsten Start selbst, sobald kein Ticket mehr bereit ist."))
                if stuck != "next":
                    out.append(f"  - In Ordnung: den Pull-Request {'ohne Konflikt machen und ' if stuck else ''}mergen."
                               " Nicht in Ordnung: ihn schließen und dem Ticket das Label `ready` geben.")
            else:
                reason = first_lines(read(os.path.join(last["dir"], "comment.md"))) if last else ""
                if reason:
                    out.append(f"  - Grund: {reason}")
                out.append("  - Wenn das geklärt ist: Antwort als Kommentar ins Ticket, dann das Label auf `ready` ändern.")
        out.append("")
    rest = [t for t in left if t not in waiting]
    if rest:
        out += ["## Noch offen", ""] + [f"- #{t['number']} {t['title']}" for t in rest] + [""]

    if done:
        out += ["## Erledigt", "", "| Ticket | Pull-Request | Urteile | Reparaturen | Kosten |", "| --- | --- | --- | --- | --- |"]
        for t in done:
            tries = work.get(t["number"], [])
            last = tries[-1] if tries else {}
            pr = last.get("outcome", "")[3:] if last.get("outcome", "").startswith("pr #") else "außerhalb der Schleife"
            out.append(f"| #{t['number']} {t['title']} | {pr} | {last.get('verdicts', '')} | {last.get('rework', '')}"
                       f" | {sum(float(r.get('cost', 0)) for r in tries):.2f} USD |")
        out.append("")
    new = [n for r in runs for n in r.get("new_tickets", "").split()]
    if new:
        out += ["## Vom Planer neu angelegt", "", ", ".join("#" + n for n in new), ""]

    retro = read(a.retro) if a.retro else ""
    if complete and retro.strip():
        out += ["## Vorschläge aus dem Rückblick", "",
                "Von einer Sitzung des Modells geschrieben. Nichts davon ist umgesetzt.", "", retro.strip(), ""]
    print("\n".join(out))


if __name__ == "__main__":
    main()
