#!/bin/bash
# ./playback.sh /path/to/hdrtube SERIAL PORT clip.ivf [--compare|--motion|--hybrid|--verify]
# Build HDRTube first with ./build-local.sh. Use a short 1440p or 4K VP9
# profile 2 IVF clip with one displayed frame per packet, e.g. from ffmpeg.
set -eu
if [[ $# -lt 4 || $# -gt 5 || ( $# == 5 && $5 != --compare && $5 != --motion && $5 != --hybrid && $5 != --verify ) ]]; then
  echo "Usage: $0 HDRTUBE_DIR SERIAL ADB_SERVER_PORT clip.ivf [--compare|--motion|--hybrid|--verify]" >&2
  exit 2
fi
root=$(cd "$1" && pwd)
src="$root/app/src/main"
libs="$root/native/out/arm64-v8a"
adb_cmd=(adb -P "$3" -s "$2")
sample=$(python3 - "$4" <<'PY'
import pathlib, sys
p = pathlib.Path(sys.argv[1]).resolve()
if not p.is_file() or not 32 < p.stat().st_size <= 64 * 1024 * 1024:
    sys.exit("Expected a short IVF file up to 64 MiB")
print(p)
PY
)
cd "$(dirname "$0")"
ndk="${ANDROID_NDK_HOME:-${ANDROID_HOME:-$HOME/Library/Android/sdk}/ndk/27.1.12297006}"
tool="$ndk/toolchains/llvm/prebuilt/darwin-x86_64/bin/aarch64-linux-android26-clang"
tmp=$(mktemp -d)
remote=""
cleanup() {
  if [[ -n "$remote" ]]; then
    "${adb_cmd[@]}" shell "cd $remote && rm -f probe baseline clip.ivf && cd .. && rmdir $remote" || echo "Remove $remote on device" >&2
  fi
  rm -r "$tmp"
}
trap cleanup EXIT
python3 shaders.py "$src/java/app/hdrtube/render/Shaders.kt" > "$tmp/shaders.h"
if [[ ${5:-} == --motion ]]; then
  ff="$root/native/src/ffmpeg"
  # This copy alone observes decoded motion vectors just before residual addition.
  sed '/^            inter_pred_16bpp(td);$/a\
            #include "capture.inc"
' "$ff/libavcodec/vp9recon.c" > "$tmp/observe.c"
  grep -q 'capture.inc' "$tmp/observe.c"
  "$tool" -O3 -std=c17 -fPIC -DPIC -D_ISOC11_SOURCE -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE \
    -I"$libs/config" -I"$ff" -I"$ff/libavcodec" -I"$libs/include" -I"$ff/compat/stdbit" -I. \
    -c "$tmp/observe.c" -o "$tmp/recon.o"
  { echo 'const char* shader = R"GLSL('; cat predict.comp; echo ')GLSL";'; } > "$tmp/predict.h"
  "$tool" -O3 -DSD_NO_REMOTE -I"$libs/include" -c "$src/cpp/softdec.c" -o "$tmp/softdec.o"
  "$tool++" -std=c++17 -O3 -static-libstdc++ -I"$tmp" -I"$src/cpp" -I"$libs/include" \
    predict.cpp "$tmp/recon.o" "$tmp/softdec.o" -L"$libs/lib" -lavcodec -lavutil -ldav1d \
    -lEGL -lGLESv3 -llog -lm -o "$tmp/probe"
else
  "$tool" -O3 -DSD_TEGRA -DSD_NO_REMOTE -I"$libs/include" -c "$src/cpp/softdec.c" -o "$tmp/softdec.o"
  engine=("$src/cpp/tegra_pool.cc")
  if [[ ${5:-} == --hybrid || ${5:-} == --verify ]]; then
    ff="$root/native/src/ffmpeg"
    python3 hybrid.py "$ff/libavcodec" "$tmp" "$src/cpp"
    sed '1s/^#version 310 es/#version 450/' predict.comp > "$tmp/motion.comp"
    "$ndk/shader-tools/darwin-x86_64/glslc" -O -DHYBRID -mfmt=c "$tmp/motion.comp" -o "$tmp/motion.spv.h"
    engine=(-DHYBRID -march=armv8-a+crc hybrid.cpp)
    for file in vp9 vp9block vp9recon; do
      "$tool" -O3 -mtune=cortex-a57 -DHAVE_AV_CONFIG_H -std=c17 -fPIC -DPIC -D_ISOC11_SOURCE -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE \
        -I"$libs/config" -I"$ff" -I"$ff/libavcodec" -I"$libs/include" -I"$ff/compat/stdbit" \
        -Wno-switch -c "$tmp/$file.c" -o "$tmp/$file.o"
      engine+=("$tmp/$file.o")
    done
  fi
  if [[ ${5:-} == --verify ]]; then
    "$tool++" -std=c++17 -O3 -static-libstdc++ -DSD_TEGRA -DSD_NO_REMOTE -DCHECKSUM -march=armv8-a+crc \
      -I"$tmp" -I"$src/cpp" -I"$libs/include" playback.cpp "$src/cpp/tegra_pool.cc" "$tmp/softdec.o" \
      -L"$libs/lib" -lavcodec -lavutil -ldav1d -lvulkan -lEGL -lGLESv3 -landroid -llog -ldl -lm -o "$tmp/baseline"
    engine+=(-DCHECKSUM)
  fi
  "$tool++" -std=c++17 -O3 -static-libstdc++ -DSD_TEGRA -DSD_NO_REMOTE \
    -I"$tmp" -I"$src/cpp" -I"$libs/include" playback.cpp "${engine[@]}" "$tmp/softdec.o" \
    -L"$libs/lib" -lavcodec -lavutil -ldav1d -lvulkan -lEGL -lGLESv3 -landroid -llog -ldl -lm -o "$tmp/probe"
fi
dir=$("${adb_cmd[@]}" shell 'mktemp -d /data/local/tmp/tegra-playback.XXXXXXXX')
[[ "$dir" =~ ^/data/local/tmp/tegra-playback\.[a-zA-Z0-9]+$ ]] || exit 1
remote=$dir
"${adb_cmd[@]}" push "$tmp/probe" "$remote/probe"
"${adb_cmd[@]}" push "$sample" "$remote/clip.ivf"
if [[ ${5:-} == --verify ]]; then
  "${adb_cmd[@]}" push "$tmp/baseline" "$remote/baseline"
  for engine in baseline probe; do
    "${adb_cmd[@]}" shell "cd $remote && chmod 700 $engine && nice -n 3 ./$engine clip.ivf --verify" > "$tmp/$engine.log"
    grep -v '^crc ' "$tmp/$engine.log"
    grep '^crc ' "$tmp/$engine.log" > "$tmp/$engine.crc"
  done
  diff -u "$tmp/baseline.crc" "$tmp/probe.crc"
  echo "Matched all three planes of $(wc -l < "$tmp/probe.crc" | tr -d ' ') frames by CRC32C."
else
  "${adb_cmd[@]}" shell "cd $remote && chmod 700 probe && nice -n 3 ./probe clip.ivf ${5:-}"
fi
