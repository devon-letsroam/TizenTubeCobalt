#!/bin/bash
set -eu
cd "$(dirname "$0")"
rev=19639941814ef9386f3c859a2dd114dff7ed964d
if [ ! -e player ]; then
  git clone --depth 1 https://github.com/kiwicolt/hdrtube.git player
  if [ "$(git -C player rev-parse HEAD)" != "$rev" ]; then
    git -C player fetch --depth=1 origin "$rev"
    git -C player switch --detach "$rev"
  fi
fi
python3 updates/apply_player.py
cd player
exec ./build-local.sh
