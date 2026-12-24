#!/bin/bash
# Build the private decoder or its offscreen benchmark using the patched HDRTube checkout.
set -euo pipefail
[[ $# == 2 || ( $# == 3 && ${3:-} == --player ) ]] || {
    echo "usage: $0 HDRTUBE_DIR OUTPUT_DIR [--player]" >&2
    exit 2
}
root=$(cd "$1" && pwd)
src=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$2"
cd "$2"
ndk="${ANDROID_NDK_HOME:-${ANDROID_HOME:-$HOME/Library/Android/sdk}/ndk/27.1.12297006}"
host=darwin-x86_64
if [[ "$(uname -s)" == Linux ]]; then host=linux-x86_64; fi
cc="$ndk/toolchains/llvm/prebuilt/$host/bin/aarch64-linux-android30-clang"
shaders="$ndk/shader-tools/$host"
ff="$root/native/src/ffmpeg"
libs="$root/native/out/arm64-v8a"
common=(-fvisibility=hidden -O3 -ffile-prefix-map="$root"=player -ffile-prefix-map="$src"=tegra
        -mtune=cortex-a57 -march=armv8-a+crc -I"$libs/include" -I"$src")
link=(-L"$libs/lib" -lavcodec -lavutil -ldav1d -llog -lm -ldl -static-libstdc++)
python3 "$src/translate.py" "$ff"
for name in inter4 inter8 inter16 intra filter output large; do
    shader="${name%%[0-9]*}"
    "$shaders/glslc" -O --target-env=vulkan1.1 -DTILE="${name#$shader}" "$src/$shader.comp" -o "$name.spv"
    "$shaders/spirv-val" --target-env vulkan1.1 "$name.spv"
done
"$shaders/glslc" -O --target-env=vulkan1.1 -DFILTER_STRIPS "$src/filter.comp" -o strips.spv
"$shaders/spirv-val" --target-env vulkan1.1 strips.spv
"$shaders/glslc" -O --target-env=vulkan1.1 -DFILTER_8X8 "$src/filter.comp" -o narrow.spv
"$shaders/spirv-val" --target-env vulkan1.1 narrow.spv
for n in 4 8 16; do
    "$shaders/glslc" -O --target-env=vulkan1.1 -DTILE="$n" -DDIRECT_INTER "$src/inter.comp" -o "direct$n.spv"
    "$shaders/spirv-val" --target-env vulkan1.1 "direct$n.spv"
done
for name in translate_frame translate_block; do
    "$cc" "${common[@]}" -Wno-switch -std=c17 -fPIC -DPIC -D_ISOC11_SOURCE \
        -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE -I"$libs/config" -I"$ff" \
        -I"$ff/libavcodec" -I"$ff/compat/stdbit" -c "$name.c" -o "$name.o"
done
"$shaders/glslc" -O --target-env=vulkan1.1 -DTILE=8 -DCOMPOUND_INTER -DDIRECT_INTER "$src/inter.comp" -o compound8.spv
"$shaders/spirv-val" --target-env vulkan1.1 compound8.spv
for shader in triangle.vert pq.frag; do
    name="${shader%%.*}"
    "$shaders/glslc" -O --target-env=vulkan1.1 "$src/$shader" -o "$name.spv"
    "$shaders/spirv-val" --target-env vulkan1.1 "$name.spv"
    "$shaders/glslc" -O --target-env=vulkan1.1 -mfmt=c "$src/$shader" -o "$name.inc"
done
if [[ ${3:-} == --player ]]; then
    # Opt in with TEGRA_TIMING=1 for sustained decoder wall-time samples.
    if [[ ${TEGRA_TIMING:-0} == 1 ]]; then common+=(-DTEGRA_TIMING); fi
    python3 "$src/shaders.py" > shaders.h
    "$cc++" "${common[@]}" -I. -DTEGRA_PLAYER -fPIC -std=c++17 -shared \
        -Wl,--no-undefined,--exclude-libs,ALL,-z,max-page-size=16384 \
        -Wl,-Bsymbolic,-soname,libtegravp9.so "$src/runtime.cc" "$src/direct.cc" "$src/player.cc" \
        translate_frame.o translate_block.o "${link[@]}" -lvulkan -landroid -lnativewindow \
        -o libtegravp9.so
    exit
fi
"$cc++" "${common[@]}" -std=c++17 -DTEGRA_BENCH -I. "$src/test.cc" "$src/runtime.cc" \
    translate_frame.o translate_block.o "${link[@]}" -lvulkan -o translator
"$cc++" "${common[@]}" -std=c++17 -DREFERENCE "$src/test.cc" "${link[@]}" -o ref
