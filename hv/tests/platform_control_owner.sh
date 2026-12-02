#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../firmware_persistent_observe.inc" "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
parts=[]
for start,end in [('persistent_cpu_reset','persistent_reset'),
                  ('persistent_cpu_config_probe','persistent_config_probe')]:
    a=s.index('struct persistent_platform_access {') if start=='persistent_cpu_reset' else s.index('static bool '+start+'(')
    b=s.index('static bool '+end+'(',a)
    parts.append(s[a:b])
Path(sys.argv[2]).write_text('\n'.join(parts))
PY
for flags in "" "-DSYLE_BOOT_PERF"; do
${CC:-cc} $flags -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined -I"$build" "$here/platform_control_owner.c" -o "$build/test"
"$build/test"
done
