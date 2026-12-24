#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
# Run from any directory. Optional modes require a compiler with the
# corresponding sanitizer runtime, e.g. CXX=clang++ ./run_payload_tests.sh tsan.
set -eu
cd "$(dirname "$0")"
case "${1:-plain}" in
    plain) set -- ;;
    asan) set -- -fsanitize=address,undefined -fno-sanitize-recover=all ;;
    tsan) set -- -fsanitize=thread ;;
    *) echo "usage: $0 [plain|asan|tsan]" >&2; exit 2 ;;
esac
out=$(mktemp -d "${TMPDIR:-/tmp}/tegra-payload.XXXXXXXX")
trap 'rm -rf "$out"' EXIT
# The shader reads the exact four words written by the CPU. Exercise the
# production packer directly, independently of FFmpeg and the GPU driver.
sed -n '/^static av_always_inline void tr_chroma_pair(/,/^}/p' ../record.inc > "$out/chroma_pair.h"
for name in payload_arena_test payload_queue_test chroma_pair_test; do
    "${CXX:-c++}" -std=c++17 -pthread -Wall -Wextra -O1 -g -fno-omit-frame-pointer \
        -I"$out" "$@" "$name.cc" -o "$out/$name"
    "$out/$name"
    echo "PASS $name"
done
