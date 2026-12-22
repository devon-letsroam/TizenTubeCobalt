#!/bin/bash
set -eu
cd "$(dirname "$0")"
export JAVA_HOME="/Applications/Android Studio.app/Contents/jbr/Contents/Home"
export PATH="$JAVA_HOME/bin:$HOME/Library/Android/sdk/build-tools/36.0.0:$PATH"
java -jar apktool.jar b -p frameworks src -o unsigned.apk
zipalign -P 16 -f 4 unsigned.apk aligned.apk
apksigner sign --ks "$HOME/.android/debug.keystore" --ks-key-alias androiddebugkey --ks-pass pass:android --key-pass pass:android --out TizenTube-HDR.apk aligned.apk
apksigner verify TizenTube-HDR.apk
aapt dump badging TizenTube-HDR.apk | grep -E '^package:|^application-label:|native-code'
