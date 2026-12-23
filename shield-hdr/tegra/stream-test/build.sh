#!/bin/bash
# Build only. This script does not communicate with a device or download tools.
set -euo pipefail
umask 077
src=$(cd "$(dirname "$0")" && pwd -P)
outdir=${TMPDIR:-/tmp}
sdr=
while [[ $# -gt 0 ]]; do
    case "$1" in
        --out) outdir=${2:?Supply an existing output parent}; shift 2;;
        --sdr) sdr=${2:?Supply an SDR IVF}; shift 2;;
        *) echo "usage: $0 [--out EXISTING_PARENT] [--sdr INPUT.ivf]" >&2; exit 2;;
    esac
done
outdir=$(cd "$outdir" && pwd -P)
repo=$(cd "$src/../../.." && pwd -P)
case "$outdir/" in "$repo/"*) echo "Choose an output directory outside the checkout" >&2; exit 2;; esac
out=$(mktemp -d "$outdir/stream-test.XXXXXXXX")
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
mkdir -p "$out/classes" "$out/lib/armeabi-v7a"
javac --release 8 -Xlint:-options -classpath "$android" -d "$out/classes" "$src"/*.java
javac --release 8 -Xlint:-options -classpath "$out/classes" -d "$out/tests" "$src/tests/FrameTimingTest.java"
java -cp "$out/classes:$out/tests" app.hdrtube.tegra.streamtest.FrameTimingTest
if [[ -n "$sdr" ]]; then
    [[ -f "$sdr" ]] || { echo "Expected an SDR IVF file" >&2; exit 2; }
    mkdir -p "$out/assets"
    cp "$sdr" "$out/assets/second.ivf"
    java -cp "$out/classes" app.hdrtube.tegra.streamtest.SdrClip "$out/assets/second.ivf"
fi
"$cc" -std=c11 -O2 -Wall -Wextra -Werror -fPIC -fvisibility=hidden -shared \
    -Wl,--no-undefined,-soname,libstreamcheck.so,-z,max-page-size=16384 -DSTREAM_TEST "$src/../clock-test/fence.c" \
    -lmediandk -lnativewindow -landroid -lsync -o "$out/lib/armeabi-v7a/libstreamcheck.so"
d8 --min-api 30 --lib "$android" --output "$out" "$out"/classes/app/hdrtube/tegra/streamtest/*.class
aapt2 link -I "$android" --manifest "$src/AndroidManifest.xml" -o "$out/unsigned.apk"
(
    cd "$out"
    zip -q -X -0 unsigned.apk classes.dex lib/armeabi-v7a/libstreamcheck.so
    if [[ -n "$sdr" ]]; then zip -q -X -0 unsigned.apk assets/second.ivf; fi
)
zipalign -P 16 -f 4 "$out/unsigned.apk" "$out/aligned.apk"
apk="$out/stream-test.apk"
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
