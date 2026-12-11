#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../vtd_iommu.c" "$here/../../hvpp/mach/pci_passthrough.cpp" "$tmp" <<'PY'
import sys
from pathlib import Path
s=Path(sys.argv[1]).read_text()
Path(sys.argv[3],'dma_pages.h').write_text(s[s.index('static uint64_t alloc_zero_page'):s.index('static uint32_t config_read')])
Path(sys.argv[3],'dma_shutdown.h').write_text(s[s.index('bool host_dma_disable(void)'):s.index('void host_dma_log_status(void)')])
Path(sys.argv[3],'dma_flush.h').write_text(s[s.index('bool host_dma_flush_iotlb(uint16_t bdf)'):])
s=Path(sys.argv[2]).read_text()
Path(sys.argv[3],'pci_shutdown.h').write_text(s[s.index('bool pci_pt_shutdown(void)'):])
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -I"$tmp" "$here/host_dma_lifecycle.c" -o "$tmp/test"
"$tmp/test"
