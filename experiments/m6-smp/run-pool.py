"""Build and exercise independent SMP guests against disposable disk snapshots."""
import argparse
from pathlib import Path
import re
import runpy
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
stop_group = runpy.run_path(str(HERE.parent / 'm4-linux-kvm/run-long64.py'))['stop_group']


def verify(log, widths, hosts):
    pattern = (rb'POOL\.DISPATCH A=(0x\w+)\s+B=(0x\w+)\s+C=(0x\w+)\s+shared=(0x\w+)\s+'
               rb'migrated=(0x\w+)\s+MULTI\.ROUNDS serial=(0x\w+)\s+parallel=(0x\w+)')
    receipts = re.findall(pattern, log)
    if len(receipts) != 1 or b'MIGRATION_FAILED' in log:
        raise RuntimeError('failed or missing scheduler receipt')
    a, b, c, shared, migrated, serial, parallel = [int(value, 16) for value in receipts[0]]
    if [bool(v) for v in (a, b, c)] != list(map(bool, widths)):
        raise RuntimeError('slot dispatch set differs from requested configuration')
    if (sum(widths) > hosts) != bool(shared) or (sum(widths) <= hosts and not parallel):
        raise RuntimeError('incorrect physical CPU sharing')
    if widths[0] + widths[1] <= hosts and not migrated:
        raise RuntimeError('missing migration after slot A stopped')
    print(f'Dispatch {a}/{b}/{c}, shared={shared}, migrations={migrated}, serial={serial}, parallel={parallel}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('seed', type=Path)
    parser.add_argument('efi_prefix', type=Path)
    parser.add_argument('code', type=Path)
    parser.add_argument('vars', type=Path)
    parser.add_argument('--host-cpus', choices=(2, 3, 4), type=int, required=True)
    parser.add_argument('--vcpus', required=True, metavar='A,B,C')
    parser.add_argument('--windows', type=Path, help='existing standalone Windows qcow2 for slot A')
    parser.add_argument('--observe-windows', type=Path, help='save four one-minute samples to a new directory')
    parser.add_argument('--nested', action='store_true')
    parser.add_argument('--dual-nested', action='store_true', help='run Nested Linux in A and C across rebuilds')
    parser.add_argument('--timeout', type=int, default=120)
    args = parser.parse_args()
    if args.observe_windows and not args.windows:
        parser.error('--observe-windows requires --windows')
    if args.dual_nested and (args.windows or args.vcpus.endswith(',0')):
        parser.error('--dual-nested requires Linux in A and C')
    profile = ['--nested'] if args.nested or args.dual_nested else []
    if args.windows:
        profile.append('--windows')
    with tempfile.TemporaryDirectory(prefix='syle-pool-') as tmp:
        work = Path(tmp)
        build, out = work / 'build', work / 'run'
        result = subprocess.run([sys.executable, ROOT / 'm2/build.py', build, args.efi_prefix, args.code, args.vars,
                                 '--vm-pool', args.vcpus, '--host-cpus', str(args.host_cpus), *profile,
                                 *(['--memory-mib', '4096'] if args.windows else [])],
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if result.returncode:
            sys.stderr.buffer.write(result.stdout[-5000:])
            result.check_returncode()
        disk = ['--disk', args.windows, '--disk-format', 'qcow2'] if args.windows else ['--disk', work / 'primary.img']
        vm = subprocess.Popen([sys.executable, ROOT / 'm2/run.py', build, out, '--seed', args.seed,
                               '--disk-snapshot', *disk, '--vars', '/usr/share/edk2/x64/OVMF_VARS.4m.fd', '--socket'],
                              start_new_session=True)
        try:
            if args.dual_nested:
                profile.append('--dual-nested')
            if args.observe_windows:
                profile.extend(['--observe-windows', args.observe_windows])
            subprocess.run([sys.executable, '-B', HERE / 'check-pool.py', out, '--timeout', str(args.timeout),
                            '--vcpus', args.vcpus, *profile], check=True, timeout=900)
            verify((out / 'serial.log').read_bytes(), list(map(int, args.vcpus.split(','))), args.host_cpus)
        except BaseException:
            print('M2 status', vm.poll(), file=sys.stderr)
            for name in ('serial.log', 'guest-A.log', 'guest-B.log', 'guest-C.log'):
                path = out / name
                if path.is_file():
                    data = path.read_bytes()
                    if name == 'serial.log':
                        data = b'\n'.join(line for line in data.splitlines() if not line.startswith(b'GUEST.'))
                    elif name == 'guest-A.log':
                        for line in data.splitlines():
                            if any(k in line for k in (b'command line', b'virtio', b'ttyS0', b'APIC', b'irq ', b'IRQ ', b'clockevent')):
                                print(line, file=sys.stderr)
                    print(name, data[-1600 if name == 'serial.log' else -380:], file=sys.stderr)
            raise
        finally:
            stop_group(vm)


if __name__ == '__main__':
    main()
