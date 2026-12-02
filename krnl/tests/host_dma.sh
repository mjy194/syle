#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../vtd_iommu.c" "$tmp/dma_impl.h" <<'PY'
import sys
from pathlib import Path
s=Path(sys.argv[1]).read_text()
Path(sys.argv[2]).write_text(s[s.index('static bool dma_ranges_valid'):s.index('static bool init_one_unit')])
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -I"$tmp" "$here/host_dma.c" -o "$tmp/test"
"$tmp/test"
