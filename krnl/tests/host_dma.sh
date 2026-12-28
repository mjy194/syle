#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../mem/vtd_iommu.cpp" "$tmp/dma_impl.h" <<'PY'
import sys
from pathlib import Path
s=Path(sys.argv[1]).read_text()
# Extract the two table-building helpers without the hardware probe that follows.
start = s.index('static bool dma_ranges_valid(')
build = s.index('static bool build_slpt_shared(', start)
end = s.index('\n}', build) + 2
Path(sys.argv[2]).write_text(s[start:end] + '\n')
PY
${CXX:-c++} -x c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=undefined -I"$tmp" "$here/host_dma.c" -o "$tmp/test"
"$tmp/test"
