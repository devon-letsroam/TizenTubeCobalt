#!/bin/bash
set -eu
cd "$(dirname "$0")"
if [[ $# -gt 1 || ( $# == 1 && ${1:-} != --offline ) ]]; then
  echo "Usage: $0 [--offline]. For a patched checkout, use build-local.sh --player PATH." >&2
  exit 2
fi
if [[ ${1:-} == --offline && ! -d player ]]; then
  echo "Offline build needs the pinned player checkout in $PWD/player" >&2
  exit 1
fi
rev=19639941814ef9386f3c859a2dd114dff7ed964d
if [ ! -e player ]; then
  git clone --depth 1 https://github.com/kiwicolt/hdrtube.git player
  if [ "$(git -C player rev-parse HEAD)" != "$rev" ]; then
    git -C player fetch --depth=1 origin "$rev"
    git -C player switch --detach "$rev"
  fi
fi
python3 updates/apply_player.py
exec ./build-local.sh "$@"
