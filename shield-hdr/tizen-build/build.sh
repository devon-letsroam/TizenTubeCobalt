#!/bin/bash
set -eu
cd "$(dirname "$0")"
export JAVA_HOME="${JAVA_HOME:-/Applications/Android Studio.app/Contents/jbr/Contents/Home}"
export ANDROID_HOME="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}"
export PATH="$JAVA_HOME/bin:$ANDROID_HOME/build-tools/36.0.0:$PATH"
java -jar apktool.jar b -p frameworks src -o unsigned.apk
python3 - <<'PY'
import mmap
import struct
import zipfile

# Apktool stamps entries with the wall clock. Set both ZIP timestamps to
# 1980-01-01 before zipalign and signing, preserving the compressed payload.
with open("unsigned.apk", "r+b") as file, zipfile.ZipFile(file) as apk, mmap.mmap(file.fileno(), 0) as data:
    central = apk.start_dir
    for entry in apk.infolist():
        local = entry.header_offset
        if data[local:local+4] != b"PK\x03\x04" or data[central:central+4] != b"PK\x01\x02":
            raise SystemExit("Unexpected APK ZIP layout")
        struct.pack_into("<HH", data, local + 10, 0, 33)
        struct.pack_into("<HH", data, central + 12, 0, 33)
        central += 46 + sum(struct.unpack_from("<HHH", data, central + 28))
PY
zipalign -P 16 -f 4 unsigned.apk aligned.apk
apksigner sign --ks "$HOME/.android/debug.keystore" --ks-key-alias androiddebugkey --ks-pass pass:android --key-pass pass:android --out TizenTube-HDR.apk aligned.apk
apksigner verify TizenTube-HDR.apk
aapt dump badging TizenTube-HDR.apk | grep -E '^package:|^application-label:|native-code'
