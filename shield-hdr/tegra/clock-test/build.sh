#!/bin/bash
# Build only. This script does not communicate with a device or download tools.
set -euo pipefail
umask 077
src=$(cd "$(dirname "$0")" && pwd -P)
outdir=${TMPDIR:-/tmp}
if [[ ${1:-} == --out && $# -ge 2 ]]; then
    outdir=$2
    shift 2
fi
[[ $# -gt 0 ]] || { echo "usage: $0 [--out EXISTING_PARENT] CLIP.ivf [...]" >&2; exit 2; }
outdir=$(cd "$outdir" && pwd -P)
repo=$(cd "$src/../../.." && pwd -P)
case "$outdir/" in "$repo/"*) echo "Choose an output directory outside the checkout" >&2; exit 2;; esac
out=$(mktemp -d "$outdir/clock-test.XXXXXXXX")
export TMPDIR="$out"
export JAVA_HOME=${JAVA_HOME:-"/Applications/Android Studio.app/Contents/jbr/Contents/Home"}
export JAVA_TOOL_OPTIONS="-XX:-UsePerfData -Djava.io.tmpdir=$out"
sdk=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}
ndk=${ANDROID_NDK_HOME:-$sdk/ndk/27.1.12297006}
tools="$sdk/build-tools/${BUILD_TOOLS:-36.0.0}"
android="$sdk/platforms/android-${COMPILE_SDK:-36}/android.jar"
host=darwin-x86_64
if [[ $(uname -s) == Linux ]]; then host=linux-x86_64; fi
cc="$ndk/toolchains/llvm/prebuilt/$host/bin/armv7a-linux-androideabi30-clang"
export PATH="$JAVA_HOME/bin:$tools:$PATH"
keystore=${CLOCK_KEYSTORE:-$HOME/.android/debug.keystore}
[[ -f "$keystore" ]] || { echo "Supply the existing debug keystore for the target" >&2; exit 2; }
[[ -x "$cc" && -f "$android" && -x "$tools/d8" ]] || {
    echo "Check ANDROID_HOME, ANDROID_NDK_HOME, BUILD_TOOLS and COMPILE_SDK" >&2
    exit 2
}
mkdir -p "$out/classes" "$out/assets/clips" "$out/lib/armeabi-v7a"
javac --release 8 -Xlint:-options -classpath "$android" -d "$out/classes" "$src"/{Check,Clip}.java
for file in "$@"; do
    name=${file##*/}
    [[ -f "$file" && "$name" =~ ^[A-Za-z0-9._-]+\.ivf$ && ! -e "$out/assets/clips/$name" ]] || {
        echo "Supply distinct .ivf filenames using letters, digits, dot, dash or underscore" >&2
        exit 2
    }
    cp "$file" "$out/assets/clips/$name"
    java -cp "$out/classes" app.hdrtube.tegra.pqtest.Clip "$out/assets/clips/$name"
done
"$cc" -std=c11 -O2 -Wall -Wextra -Werror -fPIC -fvisibility=hidden -shared \
    -Wl,--no-undefined,-soname,libfcheck.so,-z,max-page-size=16384 "$src/fence.c" \
    -lmediandk -lnativewindow -landroid -lsync -o "$out/lib/armeabi-v7a/libfcheck.so"
d8 --min-api 30 --lib "$android" --output "$out" "$out"/classes/app/hdrtube/tegra/pqtest/*.class
aapt2 link -I "$android" --manifest "$src/AndroidManifest.xml" -o "$out/unsigned.apk"
(
    cd "$out"
    zip -q -X -0 unsigned.apk classes.dex lib/armeabi-v7a/libfcheck.so assets/clips/*.ivf
)
zipalign -P 16 -f 4 "$out/unsigned.apk" "$out/aligned.apk"
apk="$out/clock-test.apk"
sign=(--ks "$keystore" --ks-key-alias "${CLOCK_ALIAS:-androiddebugkey}")
if [[ -n ${CLOCK_STORE_PASS:-} ]]; then sign+=(--ks-pass env:CLOCK_STORE_PASS); fi
if [[ -n ${CLOCK_KEY_PASS:-} ]]; then sign+=(--key-pass env:CLOCK_KEY_PASS); fi
apksigner sign "${sign[@]}" --out "$apk" "$out/aligned.apk"
zipalign -c -P 16 4 "$apk"
apksigner verify "$apk"
if [[ -n ${HOST_APK:-} ]]; then
    digest() {
        apksigner verify --print-certs "$1" | sed -n 's/^Signer #1 certificate SHA-256 digest: //p'
    }
    target=$(digest "$HOST_APK")
    [[ -n "$target" && "$target" == "$(digest "$apk")" ]] || {
        echo "Instrumentation and Cobalt signers differ" >&2
        exit 1
    }
    aapt dump badging "$HOST_APK" > "$out/host-info.txt"
    grep -Fq "package: name='io.gh.reisxd.tizentube.cobalt.hdr'" "$out/host-info.txt"
    grep -Fq "native-code: 'armeabi-v7a'" "$out/host-info.txt"
    echo "Verified Cobalt target package, ABI and matching signer"
fi
echo "$apk"
