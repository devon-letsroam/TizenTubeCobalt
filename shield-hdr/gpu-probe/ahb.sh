#!/bin/bash
# Usage: ./ahb.sh SERIAL [ADB_SERVER_PORT]
set -eu
cd "$(dirname "$0")"
ndk="${ANDROID_NDK_HOME:-${ANDROID_HOME:-$HOME/Library/Android/sdk}/ndk/27.1.12297006}"
tool="$ndk/toolchains/llvm/prebuilt/darwin-x86_64/bin/aarch64-linux-android26-clang++"
adb_cmd=(adb -P "${2:-5041}" -s "${1:?Supply the Shield serial from adb devices}")
bin=$(mktemp)
trap 'rm -f "$bin"' EXIT
"$tool" -std=c++17 -Wall -Wextra -Werror -O3 -static-libstdc++ ahb.cpp -landroid -o "$bin" -lEGL -lGLESv3
remote=/data/local/tmp/tegra-ahb
"${adb_cmd[@]}" shell "set -C; : > $remote"
trap 'rm -f "$bin"; "${adb_cmd[@]}" shell "rm -f $remote"' EXIT
"${adb_cmd[@]}" push "$bin" "$remote"
"${adb_cmd[@]}" shell "chmod 700 $remote && $remote"
