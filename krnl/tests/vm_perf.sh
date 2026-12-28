#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CXX:-g++} -std=c++20 -DSYLE_PERF -DSYLE_KERNEL -I"$root/include" -I"$root/hvpp" \
    -Wall -Wextra -Werror -O1 -pthread -flto -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    "$root/krnl/tests/vm_perf.cpp" "$root/hvpp/mach/host_devs.cpp" -o "$tmp/perf"
# Check the linked section, since constinit alone also permits .data.
objdump -tC "$tmp/perf" | awk '
    $NF == "syle::mach::detail_rt::perf_windows" && $4 == ".bss" { ++pools }
    END { if (pools != 1) { print "expected one perf_windows pool in .bss"; exit 1 } }'
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0} "$tmp/perf" > "$tmp/capture"
python3 -B "$root/tools/vm_perf.py" "$tmp/capture"
python3 -B "$root/tools/vm_perf.py" "$tmp/capture" --json > "$tmp/out.json"
PYTHONPATH="$root/tools" python3 -B - "$tmp" <<'PY'
import json, struct, sys
from pathlib import Path
from vm_perf import REASON, uint, windows

root = Path(sys.argv[1])
data = (root / 'capture').read_bytes()
first, second, left, right = json.loads((root / 'out.json').read_text())
assert [left['vm'], right['vm']] == [0, 1]
assert all(w['start_ns'] + w['wall_ns'] == 10000000020 for w in (left, right))
assert len(list(windows(b'SYLELOG1' + struct.pack('<II', len(data), 0) + data))) == 4
# Corrupt the first window and check recovery at the second.
data = data[:data.rindex(b'PERF.WINDOW vm=0')]
assert first['vm'] == 0 and first['wall_ns'] == 5000000000 and second['wall_ns'] == 1000
a, b = first['vcpus']
assert a['exits']['10']['avg_us'] == 0.005 and a['skipped'] == 1
assert a['guest_switch_pct'] == 80 and b['guest_switch_pct'] == 60
assert b['ept_devices']['lapic'] == b['exits']['48'] and b['invalid'] == 1
assert b['acquire']['count'] == 2 and first['host']['write']['count'] == 2
assert second['vm'] == 1 and second['vcpus'][0]['exits']['80']['count'] == 1
assert len(list(windows(data.replace(b'post=10', b'post=20', 1)))) == 1
assert len(list(windows(data[:data.rfind(b'PERF.END')]))) == 1
assert not list(windows(b'PERF ms=5000 steps=100\n'))
assert [REASON[k] for k in (*range(18, 28), 50, 53)] == [
    'VMCALL', 'VMCLEAR', 'VMLAUNCH', 'VMPTRLD', 'VMPTRST', 'VMREAD',
    'VMRESUME', 'VMWRITE', 'VMXOFF', 'VMXON', 'INVEPT', 'INVVPID']
assert uint(str(2**64 - 1)) == 2**64 - 1
for old, bad in [(b'guest=80', b'guest=' + b'9' * 400),
                 (b'guest=80', b'guest=18446744073709551616'),
                 (b'x10=', b'x81='), (b'x10=', b'x024='), (b'x10=', b'x024=1,10,10 x24='),
                 (b'x10=', b'x24=1,10,10 x24='), (b'x10=', b'x' + b'0' * 400 + b'=')]:
    recovered = list(windows(data.replace(old, bad, 1)))
    assert [w['vm'] for w in recovered] == [1], bad
PY
