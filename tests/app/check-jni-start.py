#!/usr/bin/env python3
"""Source check of the app's start() across the JNI line: Java is not run on the host, and JNI
binds by name only, so an argument added on one side and not the other would shift every later
argument without an error. This reads the three declarations - Main.java's `native long start(`,
app/jni/app_android.cpp's Java_dev_msr_app_Main_start and the one tests/app/t_app.cpp calls - and
checks that their parameter types match one for one (Surface -> jobject, int -> jint, String ->
jstring; the C++ side first has JNIEnv* and jclass), that the last two are the stop frame and the
renderer's stop frame, and that Main.java's call passes the intent's stop_frame and
pica_stop_frame extras (default 0) there. Prints "JNI START CHECK: PASS <n> parameters" or the
first failing claim.
Usage: python3 tests/app/check-jni-start.py [<Main.java> <app_android.cpp> <t_app.cpp>]"""
import re
import sys

args = sys.argv[1:] or ["app/src/dev/msr/app/Main.java", "app/jni/app_android.cpp",
                        "tests/app/t_app.cpp"]
main_java, app_cpp, t_app = (open(p).read() for p in args)


def fail(why):
    print("JNI START CHECK: FAIL " + why)
    sys.exit(1)


def params(text, start, what):
    """The comma-separated parameters of the first declaration that begins with `start`."""
    at = text.find(start)
    if at < 0:
        fail("no " + what)
    end = text.find(")", at + len(start))
    return [p.strip() for p in text[at + len(start):end].split(",") if p.strip()]


java = params(main_java, "private static native long start(", "native start in Main.java")
JAVA_TO_JNI = {"Surface": "jobject", "int": "jint", "String": "jstring"}
java_types = []
for p in java:
    t = p.split()[0]
    if t not in JAVA_TO_JNI:
        fail("Main.java's start has a parameter of an unknown type: " + p)
    java_types.append(JAVA_TO_JNI[t])
for what, text in (("app_android.cpp", app_cpp), ("t_app.cpp", t_app)):
    cpp = params(text, "Java_dev_msr_app_Main_start(", "Java_dev_msr_app_Main_start in " + what)
    if len(cpp) < 2 or not cpp[0].startswith("JNIEnv*") or cpp[1].split()[0] != "jclass":
        fail(what + "'s start does not begin with JNIEnv* and jclass")
    cpp_types = [p.split()[0] for p in cpp[2:]]
    if cpp_types != java_types:
        for i, (a, b) in enumerate(zip(java_types, cpp_types)):
            if a != b:
                fail("parameter %d: Main.java %s (%s), %s %s" % (i + 1, a, java[i], what, cpp[i + 2]))
        fail("Main.java's start has %d parameters, %s's %d" % (len(java_types), what, len(cpp_types)))
if java[-2:] != ["int stopFrame", "int picaStopFrame"]:
    fail("Main.java's last parameters are not int stopFrame, int picaStopFrame: " + ", ".join(java[-2:]))
call = re.search(r"\brun = start\((.*?)\);", main_java, re.S)
if call is None:
    fail("no `run = start(...)` call in Main.java")
if not re.search(r',\s*i\.getIntExtra\("stop_frame", 0\),\s*i\.getIntExtra\("pica_stop_frame", 0\)\s*$',
                 call.group(1)):
    fail('Main.java\'s call does not pass i.getIntExtra("stop_frame", 0), '
         'i.getIntExtra("pica_stop_frame", 0) last')
print("JNI START CHECK: PASS %d parameters" % len(java_types))
