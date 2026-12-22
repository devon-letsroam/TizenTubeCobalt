#!/bin/bash
set -eu
cd "$(dirname "$0")"
if [ ! -d player/.git ]; then
  git clone --depth 1 https://github.com/kiwicolt/hdrtube.git player
fi
cd player
rev=19639941814ef9386f3c859a2dd114dff7ed964d
if [ "$(git rev-parse HEAD)" != "$rev" ]; then
  git fetch --depth=1 origin "$rev"
  git switch --detach "$rev"
fi
if git apply --check ../player.patch 2>/dev/null; then
  git apply ../player.patch
else
  git apply --reverse --check ../player.patch
fi
exec ./build-local.sh
