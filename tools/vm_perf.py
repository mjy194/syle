"""Decode detailed Syle VMX timing windows from serial or SYLELOG1 captures."""
import argparse
import json
from pathlib import Path
import re
import sys

if __package__:
    from .boot_perf import payload
else:
    from boot_perf import payload


REASON = {0: 'Exception/NMI', 1: 'External IRQ', 2: 'Triple fault', 7: 'IRQ window',
          8: 'NMI window', 10: 'CPUID', 12: 'HLT', 18: 'VMCALL', 19: 'VMCLEAR',
          20: 'VMLAUNCH', 21: 'VMPTRLD', 22: 'VMPTRST', 23: 'VMREAD', 24: 'VMRESUME',
          25: 'VMWRITE', 26: 'VMXOFF', 27: 'VMXON', 28: 'CR access', 29: 'DR access',
          30: 'PIO', 31: 'RDMSR',
          32: 'WRMSR', 40: 'PAUSE', 43: 'TPR threshold', 44: 'APIC access', 45: 'EOI',
          48: 'EPT violation', 49: 'EPT misconfig', 50: 'INVEPT', 52: 'Preemption timer',
          53: 'INVVPID', 56: 'APIC write',
          80: 'VMX >= 80'}
HOST = 'dispatch join remote poll notify display read write flush memory shootdown'.split()
PHASES = 'prepare guest post relock'.split()
RECORD = re.compile(r'PERF\.(WINDOW|HOST|CPU|END) (.*)')


def uint(value):
    if len(value) > 20 or not value.isascii() or not value.isdecimal():
        raise ValueError('invalid unsigned field')
    n = int(value)
    if n >= 1 << 64:
        raise ValueError('unsigned field out of range')
    return n


def decode(rows):
    header = rows[0][1]
    end = rows[-1][1]
    khz = uint(header['khz'])
    n = uint(header['cpus'])
    if not khz or not 1 <= n <= 128 or end['start_ns'] != header['start_ns']:
        raise ValueError('invalid window identity or calibration')
    if [kind for kind, _ in rows] != ['WINDOW', 'HOST'] + ['CPU'] * n + ['END']:
        raise ValueError('incomplete window')

    def metric(value):
        count, ticks, peak = map(uint, value.split(','))
        if not peak <= ticks <= count * peak:
            raise ValueError('inconsistent cost')
        return dict(count=count, total_ms=ticks / khz, max_us=peak * 1000 / khz,
                    avg_us=ticks * 1000 / khz / count if count else 0)

    result = {k: uint(header[k]) for k in ('vm', 'gen', 'start_ns', 'wall_ns', 'khz')}
    result['log_ms'] = uint(end['log_ticks']) / khz
    result['host'] = {k: metric(rows[1][1][k]) for k in HOST}
    result['vcpus'] = []
    for i, (_, row) in enumerate(rows[2:-1]):
        cpu = {key: uint(row[key]) for key in ('id', 'steps', 'skipped', 'invalid')}
        costs = {}
        for key, value in row.items():
            if not key.startswith('x'):
                continue
            code = uint(key[1:])
            if code > 80 or key != f'x{code}':
                raise ValueError('invalid VMX exit field')
            costs[code] = value
        exits = {k: metric(v) for k, v in costs.items()}
        count = sum(v['count'] for v in exits.values())
        if (cpu['id'] != i or count + cpu['skipped'] + cpu['invalid'] != cpu['steps'] or
                sum(uint(v.split(',')[1]) for v in costs.values()) != uint(row['post'])):
            raise ValueError('inconsistent vCPU totals')
        times = {k: uint(row[k]) / khz for k in PHASES}
        classified = sum(times.values())
        cpu['guest_switch_pct'] = 100 * times['guest'] / classified if classified else None
        cpu.update(phases_ms=times, skipped_ms=uint(row['skipped_ticks']) / khz,
                   acquire=metric(row['acquire']), exits=exits,
                   ept_devices={k: metric(row[k]) for k in ('lapic', 'ioapic', 'hpet') if k in row})
        result['vcpus'].append(cpu)
    return result


def windows(data):
    rows = []
    for line in payload(data).decode('ascii', errors='replace').splitlines():
        match = RECORD.search(line)
        if not match:
            continue
        kind, body = match.groups()
        if kind == 'WINDOW':
            if rows:
                print('Skipping unfinished window', file=sys.stderr)
            rows = []
        elif not rows:
            continue
        try:
            pairs = body.split()
            row = dict(pair.split('=') for pair in pairs)
            if len(row) != len(pairs) or len(rows) > 130:
                raise ValueError('duplicate field or oversized window')
            rows.append((kind, row))
            if kind == 'END':
                yield decode(rows)
                rows = []
        except (ValueError, KeyError) as exc:
            print(f'Skipping damaged window ({exc})', file=sys.stderr)
            rows = []
    if rows:
        print('Skipping unfinished window', file=sys.stderr)


def report(w):
    print(f"VM {w['vm']} gen {w['gen']}  start {w['start_ns']} ns  wall {w['wall_ns']/1e6:.2f} ms"
          f"  log {w['log_ms']:.2f} ms  TSC {w['khz']} kHz")
    print(' vCPU   steps  prepare_ms  guest+switch_ms   share  post_ms  relock_ms  acquire_ms  skipped  invalid')
    totals = {}
    for cpu in w['vcpus']:
        t = cpu['phases_ms']
        share = '-' if cpu['guest_switch_pct'] is None else f"{cpu['guest_switch_pct']:.1f}%"
        print(f" {cpu['id']:4} {cpu['steps']:7} {t['prepare']:11.3f} {t['guest']:16.3f} {share:>7} {t['post']:8.3f}"
              f" {t['relock']:10.3f} {cpu['acquire']['total_ms']:11.3f} {cpu['skipped']:8} {cpu['invalid']:8}")
        for code, cost in cpu['exits'].items():
            name = REASON.get(code, f'VMX {code}')
            acc = totals.setdefault(name, dict(count=0, total_ms=0, max_us=0))
            acc['count'] += cost['count']
            acc['total_ms'] += cost['total_ms']
            acc['max_us'] = max(acc['max_us'], cost['max_us'])
    for label, costs in [('Post-exit by reason', totals), ('Host (inclusive)', w['host'])]:
        print(f'{label:21}    count   total_ms     avg_us     max_us')
        for name, c in sorted(costs.items(), key=lambda p: -p[1]['total_ms']):
            if c['count']:
                print(f" {name:20} {c['count']:8} {c['total_ms']:10.3f}"
                      f" {c['total_ms']*1000/c['count']:10.3f} {c['max_us']:10.3f}")
    for cpu in w['vcpus']:
        for name, c in cpu['ept_devices'].items():
            print(f" vCPU {cpu['id']} EPT subset {name}  {c['count']} exits  {c['total_ms']:.3f} ms")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    parser.add_argument('--json', action='store_true', help='output all windows as a JSON array')
    args = parser.parse_args()
    try:
        results = list(windows(args.log.read_bytes()))
    except (OSError, ValueError) as exc:
        parser.exit(1, f'Cannot read capture ({exc})\n')
    if not results:
        parser.exit(1, 'No complete PERF.WINDOW records. Build with --perf and capture serial output.\n')
    if args.json:
        print(json.dumps(results, indent=2))
    else:
        for w in results:
            report(w)


if __name__ == '__main__':
    main()
