#!/bin/sh
# Builds the assistant probe with the SDK's own tools, no Gradle: javac
# against android.jar and the stand-ins in stub/, d8 over the probe's own
# classes only (the stand-ins stay out, so the device's classes are run),
# aapt2, zipalign, apksigner with the debug key. Output in $BUILD_DIR.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
sdk=${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}
tools=$sdk/build-tools/$(ls "$sdk/build-tools" | sort -V | tail -1)
platform=$sdk/platforms/android-33/android.jar
out=${BUILD_DIR:-$here/build}
case $out in /*) ;; *) echo "BUILD_DIR must be absolute" >&2; exit 2 ;; esac
rm -rf "$out/classes" "$out/stub" "$out/dex"
mkdir -p "$out/classes" "$out/stub" "$out/dex"
javac --release 11 -cp "$platform" -d "$out/stub" $(find "$here/stub" -name '*.java')
javac --release 11 -cp "$platform:$out/stub" -d "$out/classes" $(find "$here/src" -name '*.java')
"$tools/d8" --min-api 29 --lib "$platform" --output "$out/dex" $(find "$out/classes" -name '*.class')
"$tools/aapt2" link -o "$out/unaligned.apk" -I "$platform" --manifest "$here/AndroidManifest.xml"
(cd "$out/dex" && zip -q -j "$out/unaligned.apk" classes.dex)
"$tools/zipalign" -f 4 "$out/unaligned.apk" "$out/aligned.apk"
"$tools/apksigner" sign --ks "$HOME/.android/debug.keystore" --ks-pass pass:android \
	--out "$out/assistant-probe.apk" "$out/aligned.apk"
rm -f "$out/unaligned.apk" "$out/aligned.apk"
echo "$out/assistant-probe.apk"
