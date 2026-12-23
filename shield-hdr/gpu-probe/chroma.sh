#!/bin/bash
# ./chroma.sh /path/to/hdrtube SERIAL [ADB_SERVER_PORT]
set -eu
src="$(cd "${1:?Supply the HDRTube checkout}/app/src/main" && pwd)"
cd "$(dirname "$0")"
ndk="${ANDROID_NDK_HOME:-${ANDROID_HOME:-$HOME/Library/Android/sdk}/ndk/27.1.12297006}"
tool="$ndk/toolchains/llvm/prebuilt/darwin-x86_64/bin/aarch64-linux-android26-clang++"
adb_cmd=(adb -P "${3:-5041}" -s "${2:?Supply the Shield serial from adb devices}")
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 - "$src/java/app/hdrtube/render/Shaders.kt" > "$tmp/shaders.h" <<'PY'
import pathlib,re,sys
text=pathlib.Path(sys.argv[1]).read_text()
for name in ("VERTEX","FRAGMENT"):
    shader, = re.findall('const val '+name+' = """#version 300 es\n(.*?)"""',text,re.S)
    print(f'const char* {name}=R"GLSL({shader})GLSL";')
PY
"$tool" -std=c++17 -Wall -Wextra -Werror -O3 -static-libstdc++ -I"$tmp" -I"$src/cpp" chroma.cpp -o "$tmp/probe" -lEGL -lGLESv3
remote=/data/local/tmp/tegra-chroma-probe
"${adb_cmd[@]}" shell "set -C; : > $remote"
trap 'rm -rf "$tmp"; "${adb_cmd[@]}" shell "rm -f $remote"' EXIT
"${adb_cmd[@]}" push "$tmp/probe" "$remote"
"${adb_cmd[@]}" shell "chmod 700 $remote && $remote"
