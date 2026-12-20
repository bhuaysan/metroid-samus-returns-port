#!/bin/sh
# Build the app's APK without Gradle (aapt2 -> javac -> d8 -> zip -> zipalign -> apksigner), plus
# the native library (NDK aarch64, runtime/pica and its GL half) and, in the arm64 library
# directory the installer extracts, the 32-bit guest and the synthetic program it runs
# (tests/guest/f_boundary_draw.c; no game data).
# Usage: sh app/build.sh <out-dir>     (ANDROID_SDK may override the SDK)
# Prints "APP BUILD: PASS <out-dir>/msr.apk". The debug keystore is the SDK's standard one in
# ~/.android and never enters the repo.
set -eu
OUT=${1:?usage: app/build.sh <out-dir>}
[ $# -eq 1 ] || { echo "usage: app/build.sh <out-dir> (nothing after it)"; exit 2; }
cd "$(dirname "$0")/.."
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
SDK=${ANDROID_SDK:-$HOME/Tools/android-sdk}
BT=$SDK/build-tools/35.0.0
JAR=$SDK/platforms/android-34/android.jar
BIN=$SDK/ndk/27.2.12479018/toolchains/llvm/prebuilt/linux-x86_64/bin
LIB=$OUT/apk/lib/arm64-v8a
rm -rf "$OUT/classes" "$OUT/dex" "$OUT/apk"
mkdir -p "$OUT/classes" "$OUT/dex" "$LIB" "$OUT/guest"

# The guest and its synthetic program.
sh tools/build-guest.sh "$OUT/guest" >/dev/null
cp "$OUT/guest/guest" "$LIB/libguest.so"
sh tests/guest/build.sh "$OUT/guest" >/dev/null
cp "$OUT/guest/f_boundary_draw.elf" "$LIB/libf_boundary_draw.so"

# The native library: every runtime/pica source, the replay's GL half without its two programs,
# and the app. --no-undefined: a source missing here fails the build, not the library's load on
# the device.
PICA=$(ls runtime/pica/*.cpp runtime/pica/replay/*.cpp | grep -v -e '/replay/main.cpp$' -e '/replay/live.cpp$')
# shellcheck disable=SC2086
"$BIN/aarch64-linux-android34-clang++" -std=c++20 -O2 -shared -fPIC -Wall -Wextra -Werror \
  -g1 -fno-exceptions -fno-rtti -I runtime/pica -I runtime/pica/replay -I runtime/guest \
  -I romtool/src -DROMTOOL_NO_MAIN -Wl,--no-undefined \
  -o "$OUT/libmsr.unstripped.so" app/jni/app.cpp app/jni/app_android.cpp app/jni/audio.cpp \
  app/jni/input.cpp app/jni/input_core.cpp app/jni/motion.cpp app/jni/motion_core.cpp \
  app/jni/import.cpp romtool/src/romtool.cpp app/jni/shaders.cpp app/jni/shader_link.cpp \
  app/linux/text.cpp runtime/guest/title.cpp $PICA \
  -landroid -llog -lEGL -lGLESv3 -laaudio -static-libstdc++
# The APK carries the library without its line tables; the one with them (-g1: function names and
# source lines, no change to the code) stays beside it.
"$BIN/llvm-strip" --strip-debug -o "$LIB/libmsr.so" "$OUT/libmsr.unstripped.so"
# The library's mode, by the line only the developer build logs at a run's start (app.cpp).
WANT="developer mode: a renderer STOP"
grep -q -a "$WANT" "$LIB/libmsr.so" ||
  { echo "APP BUILD: FAIL the native library is not built in the developer mode ($WANT)"; exit 1; }

"$BT/aapt2" link -o "$OUT/base.apk" --manifest app/AndroidManifest.xml -I "$JAR"
javac --release 11 -Xlint:-options -cp "$JAR" -d "$OUT/classes" \
  app/src/dev/msr/app/Main.java app/src/dev/msr/app/Input.java \
  app/src/dev/msr/app/Start.java \
  app/src/dev/msr/app/Settings.java app/src/dev/msr/app/Volume.java \
  app/src/dev/msr/app/GameImport.java app/src/dev/msr/app/SharedFolder.java \
  app/src/dev/msr/app/SettingsScreen.java app/src/dev/msr/app/SettingsText.java \
  app/src/dev/msr/app/Look.java app/src/dev/msr/app/Ui.java app/src/dev/msr/app/Shaders.java \
  app/src/dev/msr/app/Pad.java
# xargs -0: the path may hold spaces, which a $(find) would split.
find "$OUT/classes" -name '*.class' -print0 |
  xargs -0 "$BT/d8" --lib "$JAR" --min-api 26 --output "$OUT/dex"
cp "$OUT/dex/classes.dex" "$OUT/apk/"
cp "$OUT/base.apk" "$OUT/unsigned.apk"
(cd "$OUT/apk" && zip -q -r ../unsigned.apk classes.dex lib)
"$BT/zipalign" -f -p 4 "$OUT/unsigned.apk" "$OUT/aligned.apk"

KS=$HOME/.android/debug.keystore
if [ ! -f "$KS" ]; then
  mkdir -p "$HOME/.android"
  keytool -genkeypair -keystore "$KS" -storepass android -keypass android -alias androiddebugkey \
    -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Android Debug,O=Android,C=US" >/dev/null 2>&1
fi
"$BT/apksigner" sign --ks "$KS" --ks-pass pass:android --key-pass pass:android \
  --out "$OUT/msr.apk" "$OUT/aligned.apk"
"$BT/apksigner" verify "$OUT/msr.apk"
echo "APP BUILD: PASS $OUT/msr.apk"
