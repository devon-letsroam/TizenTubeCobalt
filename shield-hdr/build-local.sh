#!/bin/bash
# Build inputs for tizen-build/refresh.py from an already patched checkout.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
player="$here/player"
offline=false
while (( $# )); do
  case "$1" in
    --player) player="${2:?--player needs a patched checkout}"; shift 2 ;;
    --offline) offline=true; shift ;;
    *) echo "Usage: $0 [--player PATH] [--offline]" >&2; exit 2 ;;
  esac
done
cd "$player"
export JAVA_HOME="${JAVA_HOME:-/Applications/Android Studio.app/Contents/jbr/Contents/Home}"
export ANDROID_HOME="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}"
export ANDROID_NDK_HOME="${ANDROID_NDK_HOME:-$ANDROID_HOME/ndk/27.1.12297006}"
tools="$PWD/native/out/buildtools"
gradle=(./gradlew)
if "$offline"; then
  # The wrapper can otherwise download a distribution before Gradle sees --offline.
  dist=$(sed -n 's|^distributionUrl=.*/\(gradle-.*\)-bin.zip$|\1|p' gradle/wrapper/gradle-wrapper.properties)
  cached=("${GRADLE_USER_HOME:-$HOME/.gradle}/wrapper/dists/$dist-bin"/*/"$dist/bin/gradle")
  if [[ -z "$dist" || ${#cached[@]} != 1 || ! -x "${cached[0]}" ]]; then
    echo "Offline build needs the project's cached Gradle distribution" >&2
    exit 1
  fi
  gradle=("${cached[0]}" --offline)
  for dir in dav1d ffmpeg; do
    if [[ ! -d "${NATIVE_SRC_DIR:-native/src}/$dir" ]]; then
      echo "Offline build needs cached $dir sources" >&2
      exit 1
    fi
  done
fi
if [[ ! -x "$tools/bin/meson" || ! -x "$tools/bin/ninja" ]]; then
  if "$offline"; then
    echo "Offline build needs the Meson and Ninja environment in $tools" >&2
    exit 1
  fi
  python3 -m venv "$tools"
  "$tools/bin/python" -m pip install meson==1.13.1 ninja==1.13.2
fi
export PATH="$tools/bin:$PATH"
bash native/build_native.sh arm64-v8a
"$here/tegra/build.sh" "$PWD" "$PWD/native/out/arm64-v8a/translation" --player
# NewPipe's Rhino and jsoup dependencies are on the runtime classpath only.
# Resolve that classpath without assembling or signing a separate player APK.
exec "${gradle[@]}" -Phdrtube.abis=arm64-v8a :app:compileReleaseKotlin :app:checkReleaseDuplicateClasses
