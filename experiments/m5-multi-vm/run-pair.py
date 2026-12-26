"""Build a two-machine profile and run the serial acceptance test on disposable snapshots."""
import argparse
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
stop_group = runpy.run_path(str(HERE.parent / 'm4-linux-kvm/run-long64.py'))['stop_group']


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('seed', type=Path, help='64 MiB M4 long-mode Linux seed')
    parser.add_argument('efi_prefix', type=Path)
    parser.add_argument('code', type=Path)
    parser.add_argument('vars', type=Path)
    parser.add_argument('--host-cpus', choices=(1, 2), type=int, default=2)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--ordinary', action='store_true')
    mode.add_argument('--windows', type=Path, help='standalone qcow2 image for slot A')
    parser.add_argument('--timeout', type=int, default=120)
    args = parser.parse_args()
    profile = ['--windows', '--memory-mib', '4096'] if args.windows else ([] if args.ordinary else ['--nested'])
    check = ['--windows'] if args.windows else (['--ordinary'] if args.ordinary else [])
    with tempfile.TemporaryDirectory(prefix='syle-pair-') as tmp:
        work = Path(tmp)
        build, out = work / 'build', work / 'run'
        result = subprocess.run([sys.executable, ROOT / 'm2/build.py', build, args.efi_prefix, args.code, args.vars,
                                 '--multi-vm', '--host-cpus', str(args.host_cpus), *profile],
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if result.returncode:
            sys.stderr.buffer.write(result.stdout[-6000:])
            result.check_returncode()
        disk = ['--disk', args.windows, '--disk-format', 'qcow2'] if args.windows else ['--disk', work / 'primary.img']
        vm = subprocess.Popen([sys.executable, ROOT / 'm2/run.py', build, out, '--seed', args.seed,
                               '--disk-snapshot', *disk, '--vars', '/usr/share/edk2/x64/OVMF_VARS.4m.fd', '--socket'],
                              start_new_session=True)
        try:
            rounds = 'parallel' if args.host_cpus == 2 else 'serial'
            subprocess.run([sys.executable, '-B', HERE / 'check-pair.py', out, '--timeout', str(args.timeout),
                            '--rounds', rounds, *check],
                           check=True, timeout=600)
        except BaseException:
            print('M2 launcher status', vm.poll(), file=sys.stderr)
            for name in ('serial.log', 'guest-A.log', 'guest-B.log'):
                path = out / name
                if path.is_file():
                    print(name, path.read_bytes()[-900 if name == 'serial.log' else -300:], file=sys.stderr)
            raise
        finally:
            stop_group(vm)


if __name__ == '__main__':
    main()
