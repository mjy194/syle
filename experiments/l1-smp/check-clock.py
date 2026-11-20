"""Verify the unmodified SMP disk over the serial socket of an m2/run.py guest."""
import argparse
import json
from pathlib import Path
import re
import secrets
import socket
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'm2'))
from check_manual import Console


def check_l1_latency(data, path, cpus):
    samples = re.findall(rb'^SMP_LATENCY_CPU cpu=(\d+) samples=(\d+) max_ns=(\d+) over_period=(\d+)$',
                         data, re.MULTILINE)
    summary = re.findall(rb'^SMP_LATENCY cpus=(\d+) period_ns=(\d+) samples=(\d+) p50_ns=(\d+)'
                         rb' p99_ns=(\d+) max_ns=(\d+) over_period=(\d+)$', data, re.MULTILINE)
    rows = [tuple(map(int, row)) for row in samples]
    if len(summary) != 1 or [row[0] for row in rows] != list(range(cpus)):
        raise SystemExit(f'Missing or repeated L1 latency samples in {path}')
    count, period, total, median, p99, maximum, over = map(int, summary[0])
    if (count != cpus or period != 4_000_000 or total != 64 * cpus
            or any(n != 64 or late > n or bool(late) != (hi >= period) for _, n, hi, late in rows)
            or maximum != max(row[2] for row in rows) or over != sum(row[3] for row in rows)
            or not 0 <= median <= p99 <= maximum):
        raise SystemExit(f'Invalid L1 latency results in {path}')
    print(f'{path.parent.name}: 4 ms wakeup latency, p50 {median / 1e6:.3f} ms, '
          f'p99 {p99 / 1e6:.3f} ms, max {maximum / 1e6:.3f} ms, {over}/{total} ≥ 4 ms')
    skipped = re.findall(rb'^SMP_LATENCY_GRID cpu=(\d+) missed=(\d+)$', data, re.MULTILINE)
    skipped_total = re.findall(rb'^SMP_LATENCY_GRID total_missed=(\d+)$', data, re.MULTILINE)
    if skipped or skipped_total:
        if ([int(cpu) for cpu, _ in skipped] != list(range(cpus)) or len(skipped_total) != 1
                or int(skipped_total[0]) != sum(int(count) for _, count in skipped)):
            raise SystemExit(f'Invalid skipped-deadline counts in {path}')
        print(f'{path.parent.name}: {int(skipped_total[0])} expired periods skipped before arming')


def check_l1_latency_trace(data, path, cpus):
    guest_rows = [tuple(map(int, row)) for row in re.findall(
        rb'^SMP_LATENCY_TRACE cpu=(\d+) host_span_ns=(\d+) guest_wait_ns=(\d+) already_due=(\d+)$',
        data, re.MULTILINE)]
    host_rows = [
        {k: int(v, 16) for k, v in re.findall(rb'(\w+)=0x([0-9a-f]+)', row)}
        for row in re.findall(rb'^L1\.LAT cpu=0x[0-9a-f]+(?:\s+\w+=0x[0-9a-f]+)+', data, re.MULTILINE)
    ]
    if ([row[b'cpu'] for row in host_rows] != list(range(cpus))
            or [row[0] for row in guest_rows] != list(range(cpus))):
        raise SystemExit(f'Missing or repeated L1 timing windows in {path}')
    for (_, span, _, already_due), host in zip(guest_rows, host_rows):
        if span != 100 * host[b'span'] or host[b'ready_wait'] > host[b'span'] or already_due > 64:
            raise SystemExit(f'Unmatched L1 timing windows in {path}')
    slowest = max(host_rows[1:], key=lambda row: row[b'span'])
    cpu = slowest[b'cpu']
    print(f'{path.parent.name}: AP {cpu} window {slowest[b"span"] / 1e4:.3f} ms, '
          f'Syle ready wait {slowest[b"ready_wait"] / 1e4:.3f} ms, '
          f'Linux thread runqueue {guest_rows[cpu][2] / 1e6:.3f} ms, {slowest[b"irqs"]} LAPIC timer IRQs')
    print(f'{path.parent.name}: AP maxima, timer deadline to poll '
          f'{max(row[b"poll_max"] for row in host_rows[1:]) / 1e4:.3f} ms, poll to injection staging '
          f'{max(row[b"inject_max"] for row in host_rows[1:]) / 1e4:.3f} ms, '
          f'largest ready gap {max(row[b"ready_max"] for row in host_rows[1:]) / 1e4:.3f} ms')


def check_l2_busybox(console, clock_observe=0, cpus=2, boot_timeout=180):
    prompt = b'L2 busybox # '
    boot = console.expect(b'L2 | SYLE_LINUX_USERSPACE_READY', timeout=boot_timeout)
    console.expect(prompt)
    console.send(b'uname -s; cat /sys/devices/system/cpu/online\r')
    console.expect(b'\nLinux\r')
    console.expect(f'\n0-{cpus - 1}\r'.encode())
    console.expect(prompt)
    if b'L2 CPUID tsc_deadline=1' in boot:
        console.send(b'cat /sys/devices/system/clockevents/clockevent0/current_device\r')
        console.expect(b'\nlapic-deadline\r')
        console.expect(prompt)
    token = secrets.token_hex(6).encode()
    console.send(b"printf 'L2_BUSYBOX_%s\\n' " + token + b'\r')
    console.expect(b'\nL2_BUSYBOX_' + token + b'\r')
    console.expect(prompt)
    if clock_observe:
        console.send(f'l2-clock 1 {clock_observe}\r'.encode())
        for phase in range(1, 4):
            console.expect(f'L2_CLOCK_SOURCE phase={phase} source=tsc\r'.encode(),
                           timeout=90 + 2 * clock_observe if phase == 1 else 30)
        console.expect(prompt)
    console.send(b'halt -f\r')
    console.expect(b'L2_SMP_SHUTDOWN bsp_halted=1 ap_mp_state=3', timeout=180)


def check_l2_clock(data, path, tick_hz=None):
    if not re.search(rb'^L2 \| [^\r\n]*clocksource: hpet: mask:', data, re.MULTILINE):
        raise SystemExit(f'L2 did not register its HPET watchdog reference in {path}')
    # The host reference counter has fixed 100 ns units. The tag associates
    # the host read with the actual RDTSC reported by the pinned L2 process.
    host_rows = re.findall(rb'L2\.CLOCK index=(0x[0-9a-f]+)\s+owner=(0x[0-9a-f]+)'
                           rb'\s+host_ref=(0x[0-9a-f]+)\s+host_exit_tsc=(0x[0-9a-f]+)'
                           rb'\s+offset=(0x[0-9a-f]+)\s+guest_tsc=(0x[0-9a-f]+)', data)
    guest_rows = re.findall(rb'L2_CLOCK_TSC index=(\d+) cpu=(\d+) tsc=(\d+)', data)
    irq_rows = re.findall(rb'L2_CLOCK_IRQ phase=(\d+) loc0=(\d+) loc1=(\d+)'
                          rb' irq0cpu0=(\d+) irq0cpu1=(\d+)', data)
    host = [tuple(int(field, 16) for field in row) for row in host_rows]
    guest = [tuple(map(int, row)) for row in guest_rows]
    irqs = [tuple(map(int, row)) for row in irq_rows]
    timers = {}
    for match in re.finditer(rb'^L2\.TIMER index=(0x[0-9a-f]+)((?:\s+\w+=0x[0-9a-f]+)+)',
                             data, re.MULTILINE):
        timers[int(match[1], 16)] = {
            name: int(value, 16)
            for name, value in re.findall(rb'(\w+)=(0x[0-9a-f]+)', match[2])
        }
    expected = list(range(8, 32))
    if ([row[0] for row in host] != expected or [row[0] for row in guest] != expected
            or [row[0] for row in irqs] != [1, 2, 3]):
        raise SystemExit(f'Missing or repeated L2 clock probe samples in {path}')
    if any((index, cpu, tsc) != (i, owner, value) or cpu != index % 2
           for (index, cpu, tsc), (i, owner, _, _, _, value) in zip(guest, host)):
        raise SystemExit(f'L2 and host samples do not match in {path}')
    if any(after[2] <= before[2] for before, after in zip(host, host[1:])):
        raise SystemExit(f'Host reference counter did not advance in {path}')
    biases = [row[5] - row[2] for row in host]
    spread = max(biases) - min(biases)
    if spread > 10_000:
        raise SystemExit(f'L2 TSC differs across samples or CPUs by {spread / 10:.1f} us in {path}')
    print(f'{path.parent.name}: L2 TSC max host-adjusted spread {spread / 10:.1f} us')
    tick_short = []
    for phase in range(2):
        for cpu in range(2):
            start, end = host[phase * 8 + cpu], host[(phase + 1) * 8 + cpu]
            elapsed = end[2] - start[2]
            ticks = end[5] - start[5]
            loc = irqs[phase + 1][1 + cpu] - irqs[phase][1 + cpu]
            pit = irqs[phase + 1][3 + cpu] - irqs[phase][3 + cpu]
            if elapsed < 10_000_000 or end[3] <= start[3] or loc <= 0 or pit < 0:
                raise SystemExit(f'Invalid L2 clock or timer sample duration in {path}')
            rate = loc * 1e7 / elapsed
            if tick_hz and abs(rate - tick_hz) > tick_hz * 0.05:
                tick_short.append(f'window {phase + 1} CPU{cpu} {rate:.1f}/s')
            print(f'  CPU{cpu}: {elapsed / 1e7:.3f}s host, TSC delta {ticks}, '
                  f'LOC +{loc} ({rate:.1f}/s), IRQ0 +{pit}')
            if timers:
                if start[0] not in timers or end[0] not in timers:
                    raise SystemExit(f'Incomplete layered timer trace in {path}')
                before, after = timers[start[0]], timers[end[0]]
                def delta(name):
                    return after[name] - before[name]
                expired = delta(b'l1_expired')
                batched = delta(b'l1_batched')
                late_us = delta(b'l1_late_ticks') / max(1, expired - batched) / 10
                vmx = after.get(b'l1_vmx_expired', 0) - before.get(b'l1_vmx_expired', 0)
                print(f"    L1 expiry +{expired}, processed +{delta(b'l1_accept') + delta(b'l1_reflect')}, "
                      f"batched +{batched}, observed late {late_us:.1f}us avg; "
                      f"L1 VMX expiry +{vmx}; L2 submit +{delta(b'l2_submit')}, deliver +{delta(b'l2_deliver')}")
    if tick_short:
        raise SystemExit(f'L2 LAPIC counts outside 5% of {tick_hz} Hz: {", ".join(tick_short)}')
    if re.search(rb'timekeeping watchdog[^\r\n]*unstable|Marking TSC unstable', data):
        raise SystemExit(f'L2 clocksource watchdog rejected TSC in {path}')


def check_interleaved(data, path):
    first_exit = data.find(b'SMP_L2_EXIT ')
    if first_exit < 0 or any(
        f'SMP_L2_READY cpu={cpu} api=12 vmx=1'.encode() not in data[:first_exit]
        for cpu in range(2)
    ):
        raise SystemExit(f'Both KVM workers must be ready before the first L2 exit in {path}')

    expected = []
    r8 = [0x1234567800000040, 0x9876543200000060]
    mask = (1 << 64) - 1
    memory = [~(value ^ 0x2a98dde414f031da) & mask for value in r8]
    for step in range(9):
        for cpu in range(2):
            if step < 8:
                memory[cpu] = (memory[cpu] + r8[cpu]) & mask
                r8[cpu] += 1
            reason = 'IO' if step < 8 else 'HLT'
            expected.append(
                f'SMP_L2_EXIT cpu={cpu} round={step} exit={reason} '
                f'r8={r8[cpu]:016x} mem={memory[cpu]:016x}'.encode()
            )
    actual = re.findall(rb'SMP_L2_EXIT [^\r\n]+', data)
    if sorted(actual[:2]) != expected[:2] or actual[2:] != expected[2:]:
        raise SystemExit(f'L2 exit order or register/memory state mismatch in {path}')
    if b'SMP_L2_INTERLEAVE_PASS' not in data:
        raise SystemExit(f'Missing L2 interleave completion in {path}')


def check_migration(data, path):
    entries = re.findall(rb'SMP_L2_MIGRATE_(?:ENTER|EXIT) [^\r\n]+', data)
    fd = re.search(rb'fd=([0-9]+)', entries[0]) if entries else None
    if fd is None:
        raise SystemExit(f'Missing migration entries in {path}')

    expected = []
    r8 = 0x1234567800000040
    sentinel = r8 ^ 0x2a98dde414f031da
    mask = (1 << 64) - 1
    memory = ~sentinel & mask
    for step, cpu in enumerate((0, 1, 0)):
        if step < 2:
            memory = (memory + r8) & mask
            r8 += 1
        suffix = f'step={step} cpu={cpu} fd={fd[1].decode()}'
        expected.append(f'SMP_L2_MIGRATE_ENTER {suffix}'.encode())
        reason, rip = ('IO', 0x19) if step < 2 else ('HLT', 0x1e)
        expected.append((
            f'SMP_L2_MIGRATE_EXIT {suffix} exit={reason} rip={rip:x} rcx={2 - step:x} '
            f'r8={r8:016x} r9={memory:016x} r10={sentinel:016x} '
            f'mem={memory:016x} sentinel={sentinel:016x}'
        ).encode())
    if entries != expected or b'SMP_L2_MIGRATE_PASS' not in data:
        raise SystemExit(f'L2 migration order, file descriptor or state mismatch in {path}')


def check_host_parallel(data, directory, cpus=2):
    affinity = json.loads((directory / 'affinity.json').read_text())
    if ([cpu['syle_cpu'] for cpu in affinity] != list(range(cpus)) or
            len({(cpu['package'], cpu['core']) for cpu in affinity}) != cpus):
        raise SystemExit(f'The QEMU vCPU threads did not use separate physical cores in {directory}')
    owners = re.findall(rb'FMG.HOST_AP_OWNER vmcs=0x([0-9a-f]+)\s+vmxon=0x([0-9a-f]+)', data)
    create = re.search(rb'FMG.CREATE generation=0x[0-9a-f]+\s+vmcs=0x([0-9a-f]+)', data)
    if (not create or len(owners) != cpus - 1 or
            len({create[1], *(vmcs for vmcs, _ in owners)}) != cpus or
            len({vmxon for _, vmxon in owners}) != cpus - 1):
        raise SystemExit(f'Missing independent VMX owners in {directory}')
    before_release = data.rpartition(b'FMG.RELEASE generation=')[0]
    report = re.findall(rb'^FMG.HOST_PARALLEL ((?:[^\r\n]|\r\n (?!\r\n))*)',
                        before_release, re.MULTILINE)
    counts = ('ap_entries', 'l1_overlap_pairs', 'l2_overlap_pairs', 'l2_overlap_tsc',
              'cross_ipis', 'shared_ept_ack', 'bsp_l2_invept', 'ap_l2_invept')
    rows = []
    for cpu, summary in enumerate(report, 1):
        values = {key.decode(): int(value, 16)
                  for key, value in re.findall(rb'(\w+)=0x([0-9a-f]+)', summary)}
        if (values.get('l1_cpu', 1 if cpus == 2 else -1) != cpu
                or any(values.get(key, 0) <= 0 for key in counts)
                or values.get('host_ipi_ack', 0) < values['shared_ept_ack']
                or any(values.get(key, -1) != 0 for key in ('ap_vmx_active', 'ap_vmxon', 'ap_vmcs'))
                or (cpus > 2 and values.get('all_l1_overlap_groups', 0) <= 0)):
            raise SystemExit(f'Incomplete parallelism or cleanup for CPU {cpu} in {directory}: {values}')
        rows.append(values)
    if (len(rows) != cpus - 1 or f'L2_SMP_WORK_PASS workers={cpus}'.encode() not in data
            or b'FMG.RESUME same_guest=1' not in data):
        raise SystemExit(f'Incomplete host parallelism or AP cleanup evidence in {directory}')
    for cpu, values in enumerate(rows, 1):
        print(f"{directory.name}: CPU{cpu} VM-entry overlaps L1={values['l1_overlap_pairs']} "
              f"L2={values['l2_overlap_pairs']}, shared EPT acknowledgements={values['shared_ept_ack']}")
    if cpus > 2:
        print(f"{directory.name}: four-way VM-entry overlap groups "
              f"L1={rows[0]['all_l1_overlap_groups']} "
              f"L2={rows[0].get('all_l2_overlap_groups', 0)}")


def check_runtime_host_parallel(data, directory, cpus, nested=False):
    affinity = json.loads((directory / 'affinity.json').read_text())
    hosts = len(affinity)
    if (not 2 <= hosts <= 128 or [cpu['syle_cpu'] for cpu in affinity] != list(range(hosts))
            or len({(cpu['package'], cpu['core']) for cpu in affinity}) != hosts):
        raise SystemExit('Runtime SMP requires distinct physical host cores')
    assignments = [
        tuple(int(field, 16) for field in row)
        for row in re.findall(rb'FMG\.HOST_VCPU id=(0x[0-9a-f]+)\s+owner=(0x[0-9a-f]+)'
                             rb'\s+entries=(0x[0-9a-f]+)', data)
    ]
    if ([(cpu, owner) for cpu, owner, _ in assignments] != [(i, i % hosts) for i in range(1, cpus)]
            or any(not entries for _, _, entries in assignments)):
        raise SystemExit('Missing execution evidence for assigned runtime vCPUs')
    reports = [
        dict((key, int(value, 16)) for key, value in re.findall(rb'(\w+)=0x([0-9a-f]+)', row))
        for row in re.findall(rb'FMG\.HOST_PARALLEL (?:\s*\w+=0x[0-9a-f]+)+', data)
    ]
    if ([row[b'l1_cpu'] for row in reports] != list(range(1, hosts))
            or any(any(row[key] for key in (b'ap_vmx_active', b'ap_vmxon', b'ap_vmcs'))
                   for row in reports)
            or any(not row[b'shared_ept_ack'] or row[b'host_ipi_ack'] < row[b'shared_ept_ack']
                   for row in reports)
            or any(not row[b'l1_overlap_pairs'] for row in reports[:min(cpus - 1, hosts - 1)])
            or (cpus > 1 and not reports[0][b'cross_ipis'])
            or (cpus >= hosts and not reports[0][b'all_l1_overlap_groups'])):
        raise SystemExit('Missing host overlap, IPI, shared EPT or VMX release evidence')
    if nested:
        active = reports[:min(cpus - 1, hosts - 1)]
        if any(not row[b'l2_overlap_pairs'] or not row[b'ap_l2_invept'] for row in active):
            raise SystemExit('Missing concurrent L2 execution or owner-local EPT invalidation')
        print(f'{directory.name}: L2 entry overlap pairs per remote owner '
              f'{[row[b"l2_overlap_pairs"] for row in active]}')
    counts = [sum(owner == i for _, owner, _ in assignments) + (i == 0) for i in range(hosts)]
    groups = reports[0][b'all_l1_overlap_groups']
    print(f'{directory.name}: vCPUs per host core {counts}, {hosts}-way overlap groups {groups}, '
          f'cross-owner IPIs {reports[0][b"cross_ipis"]}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run_directory', type=Path)
    parser.add_argument('--observe', type=int, default=15,
                        help='seconds to observe after the affinity probe passes')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--nested', action='store_true', help='check the sequential L2 probes')
    mode.add_argument('--concurrent', action='store_true', help='check the interleaved L2 probes')
    mode.add_argument('--migrate', action='store_true', help='check one L2 vCPU migrating 0→1→0')
    mode.add_argument('--l2-smp', action='store_true', help='check one L2 Linux guest with the configured vCPU count')
    parser.add_argument('--host-parallel', action='store_true',
                        help='require distinct physical cores, hardware overlap and AP teardown')
    parser.add_argument('--vcpus', type=int, choices=range(2, 129), default=2, metavar='2..128',
                        help='check the configured L1 CPU count')
    parser.add_argument('--runtime-vcpus', action='store_true',
                        help='set the L1 vCPU count in the manager before creating the guest')
    parser.add_argument('--l1-shutdown', action='store_true',
                        help='require all L1 CPUs to halt after the pinned workload')
    parser.add_argument('--l1-latency', action='store_true',
                        help='check 4 ms wakeup latency samples from every L1 CPU')
    parser.add_argument('--l1-latency-trace', action='store_true',
                        help='match the L1 firmware and guest timing windows')
    parser.add_argument('--l1-tsc-watch', action='store_true',
                        help='require TSC to stay selected through the post-probe watchdog window')
    parser.add_argument('--l1-boot-timeout', type=int, default=120, metavar='SECONDS')
    parser.add_argument('--l2-clock', type=int, default=0, metavar='SECONDS',
                        help='check three L2 TSC snapshots spaced by SECONDS; requires --trace-l2-clock build')
    parser.add_argument('--l2-boot-timeout', type=int, default=180, metavar='SECONDS',
                        help='maximum time to reach the L2 BusyBox console')
    parser.add_argument('--l2-tick-hz', type=int, metavar='HZ',
                        help='require both L2 LAPIC interrupt rates to be within 5%% of HZ')
    args = parser.parse_args()
    if args.l2_smp and args.vcpus > 16:
        parser.error('the L2 Linux SMP fixture supports at most 16 vCPUs')
    if args.host_parallel:
        if args.runtime_vcpus and (not (args.l1_shutdown or args.l2_smp)
                                   or args.nested or args.concurrent or args.migrate):
            parser.error('runtime --host-parallel requires an L1 shutdown or L2 SMP fixture')
        if not args.runtime_vcpus and (not args.l2_smp or args.vcpus not in (2, 4)):
            parser.error('fixed --host-parallel checks two or four vCPUs with --l2-smp')
    if args.l1_shutdown and (not args.runtime_vcpus or args.l2_smp):
        parser.error('--l1-shutdown requires an L1 runtime vCPU fixture')
    if args.l1_latency and not args.l1_shutdown:
        parser.error('--l1-latency requires --l1-shutdown')
    if args.l1_latency_trace and not args.l1_latency:
        parser.error('--l1-latency-trace requires --l1-latency')
    if args.l1_tsc_watch and not args.l1_latency:
        parser.error('--l1-tsc-watch requires --l1-latency')
    if args.vcpus > 2 and (args.concurrent or args.migrate or args.l2_clock):
        parser.error('interleave, migration and L2 clock probes currently check two vCPUs')
    if args.l2_clock and (not args.l2_smp or not 1 <= args.l2_clock <= 300):
        parser.error('--l2-clock requires --l2-smp and an interval of 1–300 seconds')
    if args.l2_tick_hz is not None and (not args.l2_clock or args.l2_tick_hz < 1):
        parser.error('--l2-tick-hz requires --l2-clock and a positive rate')
    if args.observe < 1:
        parser.error('--observe must be positive')
    if min(args.l1_boot_timeout, args.l2_boot_timeout) < 1:
        parser.error('boot timeouts must be positive')
    directory = args.run_directory.resolve()
    with socket.socket(socket.AF_UNIX) as stream:
        deadline = time.monotonic() + 30
        while True:
            try:
                stream.connect(str(directory / 'serial.sock'))
                break
            except (FileNotFoundError, ConnectionRefusedError):
                if time.monotonic() >= deadline:
                    raise
                time.sleep(0.1)
        stream.settimeout(0.5)
        path = directory / 'serial.log'
        with path.open('xb', buffering=0) as log:
            console = Console(stream, log)
            console.expect(b'[q]uit')
            if args.runtime_vcpus:
                console.send(b'v')
                console.expect(b'M2 vCPUs (1-128)')
                console.send(f'{args.vcpus}\n'.encode())
                console.expect(b'M2 vCPU count set')
            nested = args.nested or args.concurrent or args.migrate or args.l2_smp
            for key, marker in [(b'n' if nested else b'c', b'M2 ready'), (b's', b'M2 running')]:
                console.send(key)
                console.expect(marker, 120)
            console.send(b'a')
            if args.l2_smp:
                check_l2_busybox(console, args.l2_clock, args.vcpus, args.l2_boot_timeout)
                console.expect(b'L2_SMP_RUNNER_DONE rc=0')
            else:
                marker = (b'SMP_DUAL_PASS' if args.vcpus == 2 else
                          f'SMP_VCPU_PASS count={args.vcpus}'.encode())
                console.expect(marker, timeout=args.l1_boot_timeout)
                if args.l1_shutdown:
                    console.expect(f'FMG.L1_HALTED cpus=0x{args.vcpus:016x}'.encode(), timeout=120)
            deadline = time.monotonic() + args.observe
            while time.monotonic() < deadline:
                console.receive()
            console.detach()
            console.send(b'p')
            console.expect(b'M2 paused')
            if args.host_parallel or args.vcpus > 2:
                console.send(b's')
                console.expect(b'M2 running')
                console.send(b'p')
                console.expect(b'M2 paused')
            console.send(b'q')
            console.expect(b'M2 closed')
    data = path.read_bytes()
    if args.l2_clock:
        check_l2_clock(data, path, args.l2_tick_hz)
    if args.host_parallel and args.runtime_vcpus:
        check_runtime_host_parallel(data, directory, args.vcpus, args.l2_smp)
    elif args.host_parallel:
        check_host_parallel(data, directory, args.vcpus)
    l1 = b'\n'.join(line for line in data.splitlines() if not line.startswith(b'L2 | '))
    sources = re.findall(rb'\bSwitched to clocksource ([\w-]+)', l1)
    if b'clocksource: hpet: mask:' not in data:
        raise SystemExit(f'Guest did not register the HPET clocksource in {path}')
    markers = [f'SMP_ONLINE=0-{args.vcpus - 1}'.encode()]
    markers += [f'SMP_PIN requested={i} actual={i}'.encode() for i in range(args.vcpus)]
    if args.concurrent:
        check_interleaved(data, path)
    if args.migrate:
        check_migration(data, path)
    if args.l2_smp:
        markers = [b'L2_BSP_WORKER online l1_cpu=0', b'L2_SMP_USERSPACE_PASS',
                   b'L2_SMP_SHUTDOWN bsp_halted=1 ap_mp_state=3', b'L2_SMP_RUNNER_DONE rc=0',
                   f'L2_SMP_WORK_PASS workers={args.vcpus}'.encode()]
        markers += [f'L2_AP_WORKER online l1_cpu={cpu}'.encode() for cpu in range(1, args.vcpus)]
        markers += [f'L2_SMP_PIN actual={cpu}'.encode() for cpu in range(args.vcpus)]
        if args.vcpus > 2:
            markers += [f'L2_SMP_AP_HALTED id={cpu}'.encode() for cpu in range(1, args.vcpus)]
    if args.vcpus > 2:
        pages = re.findall(rb'FMG.AP parked vmcs=(0x[0-9a-f]+)\s+ept=0x[0-9a-f]+\s+cpu=(0x[0-9a-f]+)', data)
        if ([int(cpu, 16) for _, cpu in pages] != list(range(1, args.vcpus))
                or len({page for page, _ in pages}) != args.vcpus - 1):
            raise SystemExit(f'Missing distinct AP VMCS pages in {path}')
        if b'FMG.RESUME same_guest=1' not in data:
            raise SystemExit(f'Missing same-guest resume evidence in {path}')
    if args.concurrent or args.migrate or args.l2_smp or args.vcpus > 2:
        release = data.rpartition(b'FMG.RELEASE generation=')[2].split(b'M2 closed', 1)[0]
        fields = dict(re.findall(rb'(\w+)=0x([0-9a-f]+)', release))
        if (not fields.get(b'pages_baseline') or fields[b'pages_baseline'] != fields.get(b'pages_after')
                or any(int(fields.get(key, b'1'), 16) for key in (b'vmx_active', b'vmxon', b'vmcs'))
                or any(int(fields.get(key, b'0'), 16) != 1 for key in (b'ept_released', b'adapter_revoked'))):
            raise SystemExit(f'Guest resources did not return to baseline in {path}')
        print(f'{directory.name}: guest resource release passed', flush=True)
    if args.nested:
        for cpu in range(args.vcpus):
            begin = f'SMP_PIN requested={cpu} actual={cpu}'.encode()
            end = f'SMP_KVM_L2_RESUME_PASS cpu={cpu}'.encode()
            _, start, tail = data.partition(begin)
            probe, finish, _ = tail.partition(end)
            expected = [b'vmx=1', b'KVM_GET_API_VERSION=12', b'KVM_RUN 1 exit=2', b'L2 OUT A',
                        b'KVM_RUN 2 exit=2', b'L2 OUT B', b'KVM_RUN 3 exit=5',
                        b'L2_64 RIP=18 R8=1234567800000042 RAX=1234567800000042', b'KVM_L2_64_RESUME_PASS']
            if not start or not finish:
                raise SystemExit(f'Missing L2 result on CPU {cpu} in {path}')
            for marker in expected:
                _, found, probe = probe.partition(marker)
                if not found:
                    raise SystemExit(f'Missing {marker!r} on CPU {cpu} in {path}')
    if not all(marker in data for marker in markers):
        raise SystemExit(f'Missing CPU affinity evidence in {path}')
    if args.l1_shutdown:
        pins = re.findall(rb'SMP_PIN requested=(\d+) actual=(\d+)\r?\n', l1)
        work = re.findall(rb'SMP_WORK cpu=(\d+) value=([0-9a-f]{8})\r?\n', l1)
        expected_work = []
        for cpu in range(args.vcpus):
            value = cpu
            for _ in range(4096):
                value = (value * 1664525 + 1013904223) & 0xffffffff
            expected_work.append((cpu, value))
        if ([(int(a), int(b)) for a, b in pins] != [(cpu, cpu) for cpu in range(args.vcpus)]
                or [(int(cpu), int(value, 16)) for cpu, value in work] != expected_work
                or b'reboot: System halted' not in l1 or b'SMP_VCPU_FAIL' in l1):
            raise SystemExit(f'Pinned work or orderly L1 halt failed in {path}')
    if args.l1_latency:
        check_l1_latency(l1, path, args.vcpus)
    if args.l1_latency_trace:
        check_l1_latency_trace(l1, path, args.vcpus)
    if args.l1_tsc_watch:
        # A timestamped printk can interrupt a userspace write on ttyS0.
        watch = re.sub(rb'\[ *\d+\.\d+\] [^\n]*\n', b'', l1)
        phases = re.findall(rb'SMP_TSC_WATCH phase=(\d+) source=(\S+)', watch)
        elapsed = re.findall(rb'SMP_TSC_WATCH elapsed_ns=(\d+)', watch)
        if phases != [(b'1', b'tsc'), (b'2', b'tsc')] or len(elapsed) != 1 or int(elapsed[0]) < 70_000_000_000:
            raise SystemExit(f'Post-load TSC observation failed in {path}')
    if (args.l1_tsc_watch or not args.l1_shutdown) and (b'tsc' not in sources
            or any(name != b'tsc' for name in sources[sources.index(b'tsc'):])
            or b'Marking TSC unstable' in l1):
        raise SystemExit(f'Clocksource check failed in {path}: {sources!r}')
    if args.l2_smp:
        result = f'{args.vcpus}-vCPU L2 BusyBox round trip and halt'
    elif args.migrate:
        result = 'L2 migration'
    elif args.concurrent:
        result = 'interleaved L2 state'
    elif args.nested:
        result = 'minimal L2 entry, exit and resume on every L1 CPU'
    elif args.l1_shutdown:
        result = 'L1 pinned work and halt'
    else:
        result = 'L1 affinities'
    clock = sources[-1].decode() if sources else 'no clocksource switch reported'
    print(f'{directory.name}: {clock}, CPUs 0-{args.vcpus - 1}, {result} passed, {args.observe}s observed')


if __name__ == '__main__':
    main()
