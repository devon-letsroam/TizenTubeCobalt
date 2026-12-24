#!/bin/bash
set -eu
cd "$(dirname "$0")"
export JAVA_HOME="${JAVA_HOME:-/Applications/Android Studio.app/Contents/jbr/Contents/Home}"
export ANDROID_HOME="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}"
export PATH="$JAVA_HOME/bin:$ANDROID_HOME/build-tools/36.0.0:$PATH"
sdk="$ANDROID_HOME/platforms/android-36/android.jar"
mkdir -p compiled
sources=(bridge/*.java)
direct=false
bridge=src/smali_classes2/dev/cobalt/media/MediaCodecBridge.smali
if [[ -f "$bridge" ]] && grep -Fq 'mShieldDirect:Ldev/cobalt/media/ShieldDirect;' "$bridge"; then
    direct=true
    sources+=(direct/ShieldDirect.java direct/stubs/*.java)
fi
if [[ -f webm.js ]]; then
    [[ $direct == true ]] || { echo "WebM support requires the direct codec" >&2; exit 1; }
    sources+=(direct/ShieldWebm.java)
fi
javac -source 8 -target 8 -classpath "$sdk" -d compiled "${sources[@]}"
classes=(compiled/dev/cobalt/coat/ShieldHdr*.class)
if [[ $direct == true ]]; then
    classes+=(compiled/dev/cobalt/media/ShieldDirect*.class)
fi
if [[ -f webm.js ]]; then
    classes+=(compiled/dev/cobalt/media/ShieldWebm*.class)
    cp webm.js src/assets/shield-webm.js
elif [[ -e src/assets/shield-webm.js ]]; then
    echo "Unexpected WebM extension asset in stock build" >&2
    exit 1
fi
d8 --lib "$sdk" --min-api 26 --classpath compiled --output compiled "${classes[@]}"
cp compiled/classes.dex src/classes4.dex
cp qualityTabs.js src/assets/shield-range.js
./build.sh
unzip -l TizenTube-HDR.apk | grep classes4.dex
