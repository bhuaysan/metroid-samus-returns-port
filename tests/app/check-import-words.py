"""The import screen's words (GameImport.java) against this port's expected table: every refusal
kind in English and German, the refusal screen's title and the kinds that carry it. Reads the
dump of GameImportTest ("<lang>\\t<kind>\\t<line 1>\\t<line 2>", its rejected_title and rom_kinds
lines) on stdin, with no builder or other project imported. Prints "IMPORT WORDS: PASS <n> lines"
or each difference."""
import sys

EXPECTED = {
    "not_card": {
        "en": ["This is not a 3DS card image.",
               "Choose a decrypted .cci or .3ds. A .cia or .cxi is not accepted."],
        "de": ["Das ist kein 3DS-Kartenabbild.",
               "Wähle eine entschlüsselte .cci oder .3ds. Eine .cia oder .cxi geht nicht."],
    },
    "cut_short": {
        "en": ["The file is incomplete.",
               "It ends too early. Copy it again, or dump your card again."],
        "de": ["Die Datei ist unvollständig.",
               "Sie endet zu früh. Kopiere sie neu oder lies deine Karte neu aus."],
    },
    "no_game": {
        "en": ["The card image holds no game.", "Dump your card again."],
        "de": ["Das Kartenabbild enthält kein Spiel.", "Lies deine Karte neu aus."],
    },
    "encrypted": {
        "en": ["It is encrypted.",
               "Dump your card again as a decrypted image, then put the new file in the folder."],
        "de": ["Es ist verschlüsselt.",
               "Lies deine Karte entschlüsselt neu aus und lege die neue Datei in den Ordner."],
    },
    "verif": {
        "en": ["It is damaged or modified.",
               "Its checksums do not match. Dump your card again."],
        "de": ["Es ist beschädigt oder verändert.",
               "Die Prüfsummen stimmen nicht. Lies deine Karte neu aus."],
    },
    "unreadable": {
        "en": ["The file cannot be read.", "DETAIL"],
        "de": ["Die Datei lässt sich nicht lesen.", "DETAIL"],
    },
    "write": {
        "en": ["The game could not be stored.",
               "The device needs about 736 MB free. Free some space, then try again."],
        "de": ["Das Spiel ließ sich nicht speichern.",
               "Das Gerät braucht etwa 736 MB frei. Schaffe Platz und versuche es erneut."],
    },
    "stopped": {
        "en": ["The import was cancelled.", ""],
        "de": ["Der Import wurde abgebrochen.", ""],
    },
}
REJECTED_TITLE = {"en": "This ROM can’t be used", "de": "Dieses ROM ist nicht nutzbar"}
ROM_KINDS = ["not_card", "cut_short", "no_game", "encrypted", "verif", "unreadable"]

bad, n = [], 0
seen = set()
for line in sys.stdin.read().splitlines():
    fields = line.split("\t")
    if len(fields) != 4:
        bad.append(f"a dump line does not have four fields: {line!r}")
        continue
    lang, kind, one, two = fields
    if kind == "rom_kinds":
        n += 1
        if sorted(one.split()) != sorted(ROM_KINDS):
            bad.append(f"the app's ROM kinds {sorted(one.split())} are not {sorted(ROM_KINDS)}")
        seen.add(("-", kind))
        continue
    if kind == "rejected_title":
        n += 1
        if lang not in REJECTED_TITLE:
            bad.append(f"unknown language for rejected_title: {lang}")
        elif one != REJECTED_TITLE[lang]:
            bad.append(f"{lang} rejected_title: app \"{one}\", expected \"{REJECTED_TITLE[lang]}\"")
        seen.add((lang, kind))
        continue
    if lang not in ("en", "de") or kind not in EXPECTED:
        bad.append(f"unexpected dump line: {lang} {kind}")
        continue
    if (lang, kind) in seen:
        bad.append(f"duplicate dump line: {lang} {kind}")
    seen.add((lang, kind))
    want = EXPECTED[kind][lang]
    for i, (got, w) in enumerate(((one, want[0]), (two, want[1])), 1):
        n += 1
        if got != w:
            bad.append(f"{lang} {kind} line {i}: app \"{got}\", expected \"{w}\"")
if ("-", "rom_kinds") not in seen:
    bad.append("the app's ROM kinds are missing")
for lang in ("en", "de"):
    if (lang, "rejected_title") not in seen:
        bad.append(f"{lang}: the app's refusal title is missing")
    for kind in EXPECTED:
        if (lang, kind) not in seen:
            bad.append(f"{lang} {kind}: the expected kind has no words in the app")
for b in bad:
    print("FAIL", b)
print(f"IMPORT WORDS: {'PASS' if not bad else 'FAIL'} {n} lines")
sys.exit(1 if bad else 0)
