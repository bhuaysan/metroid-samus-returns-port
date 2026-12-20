"""The caller of app/src/dev/msr/app/SharedFolder.java: Main.java settles the shared folder
Samus-Returns/ before anything of its start touches the ROM or save folder, and a refusal stops it.

SharedFolderTest checks the rule itself; this checks that it is applied, in the order that keeps
the setup from refusing itself: Main.sharedSaveDir() makes Samus-Returns/saves and
importedRomfs()/showImport() read and make the ROM folder, so a settle after them would find the
folder only after they touched it, and a settle whose refusal is ignored would start a run on a
folder it could not use.

Checked (text of the source, no Android build):
  Main.startRun: each sharedSaveDir()/importedRomfs()/showImport() call comes after the storage
    access check and `if (!settleFolder()) return;`;
  Main.settleFolder: SharedFolder.settle and .refusal, refuse(why), `return false` on a refusal.

Usage: python3 tests/app/check-shared-folder-order.py [<Main.java>]
Last line "SHARED FOLDER ORDER: PASS" or "SHARED FOLDER ORDER: FAIL <n>"."""
import re
import sys

args = sys.argv[1:] or ["app/src/dev/msr/app/Main.java"]
failures = 0


def fail(what):
    global failures
    print("FAIL " + what)
    failures += 1


def body(text, head, name):
    """The braces-balanced body of the first method whose declaration contains head."""
    at = text.find(head)
    if at < 0:
        fail("no %s" % name)
        return ""
    start = text.find("{", at)
    depth = 0
    for k in range(start, len(text)):
        if text[k] == "{":
            depth += 1
        elif text[k] == "}":
            depth -= 1
            if depth == 0:
                return text[start:k + 1]
    fail("%s is not closed" % name)
    return ""


def code_only(s):
    """Comments removed, so a call named in a comment counts for nothing."""
    s = re.sub(r"/\*.*?\*/", "", s, flags=re.S)
    return re.sub(r"//[^\n]*", "", s)


main = code_only(open(args[0], encoding="utf-8").read())

run = body(main, "private void startRun()", "Main.startRun")
SETTLE = "if (!settleFolder()) return;"
if "hasStorage()" not in run or "waitForStorage(" not in run:
    fail("Main.startRun lacks the storage access check and its waiting path")
calls = [m.start() for m in re.finditer(r"\b(?:sharedSaveDir|importedRomfs|showImport)\(\)", run)]
if not calls:
    fail("Main.startRun calls none of sharedSaveDir/importedRomfs/showImport")
for p in calls:
    storage = run.rfind("hasStorage()", 0, p)
    s = run.rfind(SETTLE, 0, p)
    if storage < 0 or s < storage:
        line = run.count("\n", 0, p) + 1
        fail("Main.startRun line %d: %s without `%s` after the storage check before it"
             % (line, run[p:run.find("(", p)], SETTLE))
if run.count("settleFolder()") != run.count(SETTLE):
    fail("Main.startRun calls settleFolder() without returning on its refusal")

settle = body(main, "private boolean settleFolder()", "Main.settleFolder")
for need in ("SharedFolder.settle(", "SharedFolder.refusal(", "if (why == null) return true;",
             "refuse(why);", "return false;"):
    if need not in settle:
        fail("Main.settleFolder lacks `%s`" % need)
if settle and settle.find("refuse(why);") > settle.find("return false;"):
    fail("Main.settleFolder returns before it refuses")

print("SHARED FOLDER ORDER: PASS" if failures == 0 else "SHARED FOLDER ORDER: FAIL %d" % failures)
sys.exit(1 if failures else 0)
