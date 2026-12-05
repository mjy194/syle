#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$build/adapter.inc" "$build/storage.inc" "$build/ap_disk.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s.index('static bool dispatch_retiring_io(')
b=s.index('\n#endif\n/* Platform admission shared',a)
Path(sys.argv[2]).write_text(s[a:b])
c=s.index('static bool fmg_select_storage(')
d=s.index('\n#endif\nstatic bool fmg_prepare_runtime(',c)
Path(sys.argv[3]).write_text(s[c:d])
e=s.index(' case VM_PIO_DISK_CONFIG:',s.index('static bool firmware_ap_pio_device('))
f=s.index(' case VM_PIO_PCI_PM:',e)
Path(sys.argv[4]).write_text(s[e:f])
PY
for flags in "" "-DSYLE_WINDOWS_GUEST"; do
${CC:-cc} -std=c11 -Wall -Wextra -Werror $flags \
 -fsanitize=undefined -fno-sanitize-recover=undefined -I"$build" \
 "$here/retiring_io_dispatch.c" -o "$build/test"
"$build/test"
done
