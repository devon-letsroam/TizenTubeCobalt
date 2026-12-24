#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
# Compare compact VP9 residuals against the regular ARM64 NEON transform.
set -eu
cd "$(dirname "$0")"
case "${1:-plain}" in
    plain) set -- -O3 ;;
    asan) set -- -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all ;;
    *) echo "usage: $0 [plain|asan]" >&2; exit 2 ;;
esac
out=$(mktemp -d "${TMPDIR:-/tmp}/tegra-axis.XXXXXXXX")
trap 'rm -rf "$out"' EXIT

# Compile only the IDCT math from the decoder's FFmpeg include. This
# test needs no FFmpeg binary or Android runtime. Fail if a section moves.
python3 - "$out/actual.h" <<'PY'
import sys
from pathlib import Path

text = Path('../record.inc').read_text()
def section(begin, end):
    start = text.index(begin)
    return text[start:text.index(end, start)]

Path(sys.argv[1]).write_text(
    section('// 16-bit vectorized IDCT', '// Process each eight-column') +
    section('// Whole 16/32 inter DCTs', '// Common inter case.'))
PY
"${CC:-cc}" -std=c17 -Wall -Wextra -I"$out" "$@" axis_test.c -o "$out/test"
"$out/test"
