"""Rebuild M2 and exercise the documented long-mode L2 seed on disposable media.

Usage: python3 experiments/m4-linux-kvm/run-long64.py SEED EFI_PREFIX CODE VARS
The outer QEMU uses the same system OVMF pair as m2/run.py. CODE and VARS
are the L1 guest firmware inputs. No existing guest disk is opened for writes.
"""
import argparse
import hashlib
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
M2 = ROOT / 'm2'
SEED_SHA256 = '0a20bfaa0abb3a85716bcd5793d6ec6bba3fc17e501f386e63ad4eac9ab1b3c4'


def group_running(pgid):
    # The launcher can exit first. Zombies hold no files and cannot run, so
    # killpg(pgid, 0) alone cannot tell whether cleanup has finished on Linux.
    for path in Path('/proc').glob('[0-9]*/stat'):
        try:
            fields = path.read_text().rsplit(')', 1)[1].split()
        except (FileNotFoundError, ProcessLookupError):
            continue
        if int(fields[2]) == pgid and fields[0] not in ('Z', 'X'):
            return True
    return False


def stop_group(vm, grace=8):
    def send(sig):
        try:
            os.killpg(vm.pid, sig)
        except ProcessLookupError:
            pass

    def drained(timeout):
        deadline = time.monotonic() + timeout
        while True:
            vm.poll()  # Reap the direct child independently of the group.
            if not group_running(vm.pid):
                return True
            if time.monotonic() >= deadline:
                return False
            time.sleep(0.05)

    send(signal.SIGTERM)
    if not drained(grace):
        send(signal.SIGKILL)
        if not drained(grace):
            raise TimeoutError(f'process group {vm.pid} survived SIGKILL')
    vm.wait(timeout=grace)


def run(work, seed):
    run_dir = work / 'session'
    serial = run_dir / 'serial.log'
    args = [sys.executable, M2 / 'run.py', work / 'build', run_dir,
            '--seed', seed, '--disk', work / 'disk.img', '--disk-snapshot',
            '--vars', '/usr/share/edk2/x64/OVMF_VARS.4m.fd', '--socket']
    vm = subprocess.Popen(args, start_new_session=True)
    try:
        deadline = time.monotonic() + 30
        while not (run_dir / 'serial.sock').is_socket():
            if vm.poll() is not None:
                raise RuntimeError(f'M2 launcher exited before serial startup ({vm.returncode})')
            if time.monotonic() > deadline:
                raise TimeoutError('serial socket unavailable')
            time.sleep(0.05)
        checker = Path(__file__).with_name('check-switch.py')
        subprocess.run([sys.executable, '-B', checker, run_dir, '--long-mode'],
                       check=True, timeout=300)
        status = vm.wait(timeout=15)
        if status:
            raise RuntimeError(f'M2 launcher returned {status}')
    except BaseException:
        if serial.exists():
            data = serial.read_bytes().decode(errors='replace')
            probe = data.rfind('KVM_PROBE cpuid')
            if probe >= 0:
                print(data[probe:probe + 4000], file=sys.stderr)
            print(data[-1200:], file=sys.stderr)
        raise
    finally:
        stop_group(vm)
    markers = ('vmx=', 'KVM_RUN ', 'L2 OUT ', 'L2_64 ', 'KVM_L2_', 'KVM_PROBE_DONE',
               'FMG.RELEASE', 'pages_baseline=', 'pages_after=', 'vmx_active=', 'vmxon=',
               ' vmcs=', 'ept_released=', 'adapter_revoked=', 'MGMT.EXIT')
    for line in serial.read_text(errors='replace').splitlines():
        if any(marker in line for marker in markers):
            print(line)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('seed', 'efi_prefix', 'code', 'vars'):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    if args.seed.stat().st_size != 64 * 1024 * 1024 or hashlib.sha256(args.seed.read_bytes()).hexdigest() != SEED_SHA256:
        parser.error('expected the M4 long-mode seed documented in README.md')
    if not os.access('/dev/kvm', os.R_OK | os.W_OK):
        parser.error('requires accessible /dev/kvm with nested VMX')
    with tempfile.TemporaryDirectory(prefix='syle-l2-') as tmp:
        work = Path(tmp)
        result = subprocess.run([sys.executable, M2 / 'build.py', work / 'build',
                                 args.efi_prefix.resolve(), args.code.resolve(), args.vars.resolve(), '--nested'],
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if result.returncode:
            sys.stderr.buffer.write(result.stdout[-5000:])
            result.check_returncode()
        run(work, args.seed.resolve())


if __name__ == '__main__':
    main()
