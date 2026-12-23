#!/bin/bash
set -eu
cd "$(dirname "$0")"
export JAVA_HOME="/Applications/Android Studio.app/Contents/jbr/Contents/Home"
export PATH="$JAVA_HOME/bin:$HOME/Library/Android/sdk/build-tools/36.0.0:$PATH"
sdk="$HOME/Library/Android/sdk/platforms/android-36/android.jar"
mkdir -p compiled
sources=(bridge/*.java)
direct=false
bridge=src/smali_classes2/dev/cobalt/media/MediaCodecBridge.smali
if [[ -f "$bridge" ]] && grep -Fq 'mShieldDirect:Ldev/cobalt/media/ShieldDirect;' "$bridge"; then
    direct=true
    sources+=(direct/ShieldDirect.java direct/stubs/*.java)
fi
javac -source 8 -target 8 -classpath "$sdk" -d compiled "${sources[@]}"
classes=(compiled/dev/cobalt/coat/ShieldHdr*.class)
if [[ $direct == true ]]; then
    classes+=(compiled/dev/cobalt/media/ShieldDirect*.class)
fi
d8 --lib "$sdk" --min-api 26 --classpath compiled --output compiled "${classes[@]}"
cp compiled/classes.dex src/classes4.dex
cp qualityTabs.js src/assets/shield-range.js
./build.sh
unzip -l TizenTube-HDR.apk | grep classes4.dex
