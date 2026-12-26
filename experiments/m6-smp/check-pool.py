"""Drive a fresh M6 serial socket and verify each Linux shell and final PMM drain."""
import argparse
import contextlib
import json
from pathlib import Path
import re
import secrets
import select
import socket
import time


KEY = {'A': b'a', 'B': b'b', 'C': b't'}
BIT = {'A': 1, 'B': 2, 'C': 4}


def counts(value):
    if not re.fullmatch(r'[0-9]+,[0-9]+,[0-9]+', value):
        raise argparse.ArgumentTypeError('expected A,B,C vCPU counts')
    a, b, c = map(int, value.split(','))
    if not (1 <= a <= 4 and 1 <= b <= 4 and 0 <= c <= 4):
        raise argparse.ArgumentTypeError('expected 1..4 CPUs per slot, or 0 to omit C')
    return {name: n for name, n in zip('ABC', (a, b, c)) if n}


class Console:
    def __init__(self, stream, raw, logs, timeout):
        self.stream, self.raw, self.logs, self.timeout = stream, raw, logs, timeout
        self.pending = {name: bytearray() for name in ('host', *logs)}
        self.partial = bytearray()
        self.drain_count = self.exit_count = 0
        self.mask = 0
        self.active = None

    def receive(self):
        try:
            data = self.stream.recv(65536)
        except TimeoutError:
            return
        if not data:
            raise EOFError('QEMU serial disconnected')
        self.raw.write(data)
        self.partial.extend(data)
        while b'\n' in self.partial:
            end = self.partial.index(10) + 1
            line = bytes(self.partial[:end]).rstrip(b'\r\n')
            del self.partial[:end]
            host, tag, payload = line.partition(b'GUEST.')
            if tag:
                if not re.fullmatch(rb'[ABC] (?:[0-9a-f]{2}){1,123}', payload) or chr(payload[0]) not in self.logs:
                    raise RuntimeError(f'invalid guest frame {line!r}')
                name = chr(payload[0])
                chunk = bytes.fromhex(payload[2:].decode())
                self.logs[name].write(chunk)
                self.pending[name].extend(chunk)
            if host:
                if re.search(rb'M6 .*?(failed|unavailable|powered off)|PANIC|RING3.USER_FAULT', host):
                    raise RuntimeError(host)
                self.drain_count += host.count(b'MULTI.DRAIN')
                self.exit_count += host.count(b'MGMT.EXIT')
                self.pending['host'].extend(host + b'\n')

    def expect(self, marker, name='host'):
        deadline = time.monotonic() + self.timeout
        buf = self.pending[name]
        while marker not in buf:
            if time.monotonic() >= deadline:
                raise TimeoutError(f'{name} missing {marker!r}, recent output {buf[-400:]!r}')
            self.receive()
        end = buf.index(marker) + len(marker)
        result = bytes(buf[:end])
        del buf[:end]
        return result

    def command(self, name, key, message):
        if self.active != name:
            self.stream.sendall(KEY[name])
            self.expect(f'M6 {name} selected\n'.encode())
            self.active = name
        self.stream.sendall(key)
        self.expect(f'M6 {name} {message}\n'.encode())
        if key in (b's', b'p', b'd'):
            if key == b's':
                self.mask |= BIT[name]
            else:
                self.mask &= ~BIT[name]
            if self.mask:
                self.expect(f'M6 mask {self.mask}\n'.encode())
        print(name, message, flush=True)

    def boot(self, name, nested):
        self.pending[name].clear()
        self.command(name, b'n' if nested else b'c', 'ready')
        self.command(name, b's', 'running')

    def linux(self, name, ncpu, nested):
        self.expect(b'SYLE_DISK_ROOT_READY', name)
        self.expect(b'SMP_ONLINE=', name)
        online = self.expect(b'\n', name).strip()
        expected = b'0' if ncpu == 1 else f'0-{ncpu - 1}'.encode()
        if online != expected:
            raise RuntimeError(f'{name} online CPUs {online!r}, expected {expected!r}')
        if nested:
            markers = (b'vmx=1', b'KVM_RUN 1 exit=2', b'L2 OUT A', b'KVM_RUN 2 exit=2',
                       b'L2 OUT B', b'KVM_RUN 3 exit=5',
                       b'L2_64 RIP=18 R8=1234567800000042 RAX=1234567800000042',
                       b'KVM_L2_64_RESUME_PASS', b'KVM_PROBE_DONE rc=0')
        else:
            markers = (b'vmx=0', b'open /dev/kvm: No such file or directory', b'KVM_PROBE_DONE rc=1')
        for marker in markers:
            self.expect(marker, name)
        self.expect(b'# ', name)
        print(name, 'Linux shell, online', online.decode(), 'nested', nested, flush=True)

    def shell(self, name, token, require=b''):
        self.command(name, b'i', 'attached')
        # Split the literal so the command echo cannot satisfy the response.
        command = (require + b' && ' if require else b'') + b"echo 'M6_'" + token + b'\r'
        for byte in command:
            self.stream.sendall(bytes([byte]))
            time.sleep(0.02)
            if select.select([self.stream], [], [], 0)[0]:
                self.receive()
        self.expect(b'\nM6_' + token + b'\r', name)
        self.expect(b'# ', name)
        self.command(name, b'\x1d', 'detached')

    def finish(self):
        self.stream.sendall(b'q')
        self.expect(b'M6 closed\n')
        receipt = self.expect(b'KRNL.IDLE')
        drain = re.search(rb'MULTI\.DRAIN baseline=(0x[0-9a-f]+)\s+after=(0x[0-9a-f]+)\s', receipt)
        if not drain or self.drain_count != 1:
            raise RuntimeError(f'missing or duplicate drain receipt {receipt!r}')
        baseline, after = (int(v, 16) for v in drain.groups())
        if baseline != after:
            raise RuntimeError(f'host page counts changed from {baseline:#x} to {after:#x}')
        if self.exit_count != 1 or b'MGMT.EXIT status=0x0000000000000000\n' not in receipt[drain.end():]:
            raise RuntimeError(f'bad management exit {receipt!r}')
        print(f'Drained to {after:#x} pages')


def observe(c, directory, frames):
    frames.mkdir(mode=0o700)
    with socket.socket(socket.AF_UNIX) as qmp:
        qmp.settimeout(10)
        qmp.connect(str(directory / 'qmp.sock'))
        with qmp.makefile('rb') as replies:
            json.loads(replies.readline())

            def call(command, **arguments):
                qmp.sendall(json.dumps({'execute': command, 'arguments': arguments}).encode() + b'\n')
                while True:
                    response = json.loads(replies.readline())
                    if 'error' in response:
                        raise RuntimeError(response['error'])
                    if 'return' in response:
                        return

            call('qmp_capabilities')
            for i in range(1, 5):
                until = time.monotonic() + 60
                while time.monotonic() < until:
                    c.receive()
                frame = frames.resolve() / f'frame{i}.png'
                call('screendump', filename=str(frame), format='png')
                c.shell('B', f'DURING_WINDOWS_{i}'.encode())
                print(frame, 'Linux B responded', flush=True)


def check(c, vcpus, windows, nested, observer=None, dual_nested=False):
    linux = [name for name in vcpus if not windows or name != 'A']
    probes = {'A', 'C'} if dual_nested else ({'C' if windows else 'A'} if nested else set())
    if not probes.issubset(linux):
        raise ValueError('each Nested probe requires an enabled Linux slot')
    c.expect(b'M6 [a/b/t] select')
    c.expect(b'[q]uit\n')
    for name in vcpus:
        c.boot(name, name in probes)
    for name in linux:
        c.linux(name, vcpus[name], name in probes)
    if observer:
        observer(c)

    # Write a private marker on B. Other disks and a fresh B must lack it.
    marker = b'/m6-b-' + secrets.token_hex(6).encode()
    absent = b'! read value 2>/dev/null < ' + marker
    readonly = b'mount -t ext2 -o remount,ro /dev/vda2 /'
    for name in ['B'] + [slot for slot in linux if slot != 'B']:
        require = b'echo B > ' + marker if name == 'B' else absent
        c.shell(name, name.encode() + b'_READY', require + b' && ' + readonly)
    for name in vcpus:
        c.command(name, b'p', 'paused')
        peer = next((slot for slot in linux if slot != name), None)
        if peer:
            c.shell(peer, b'PAUSED_' + name.encode())
        c.command(name, b's', 'running')
        if name in linux:
            c.shell(name, name.encode() + b'_RESUMED')

    if dual_nested:
        for name in 'AC':
            c.command(name, b'p', 'paused')
        c.shell('B', b'B_ALONE')
        for name in 'CA':
            c.command(name, b's', 'running')

    for name in vcpus:
        c.command(name, b'd', 'destroyed')
        if dual_nested and name in probes:
            survivor = 'C' if name == 'A' else 'A'
            c.shell(survivor, survivor.encode() + b'_L2_SURVIVED', b'/bin/l2-probe --long-mode')
        peer = next((slot for slot in linux if slot != name), None)
        if peer:
            require = absent
            if name == 'A':
                require = b'read value < ' + marker + b' && case $value in B) :;; *) false;; esac'
            c.shell(peer, b'DESTROYED_' + name.encode(), require)
        rebuild_nested = dual_nested and name in probes
        c.boot(name, rebuild_nested)
        if name in linux:
            c.linux(name, vcpus[name], rebuild_nested)
            c.shell(name, name.encode() + b'_REBUILT', absent + b' && ' + readonly)
    for name in vcpus:
        c.command(name, b'd', 'destroyed')
    c.finish()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path, metavar='RUN_DIRECTORY')
    parser.add_argument('--vcpus', required=True, type=counts, metavar='A,B,C')
    parser.add_argument('--windows', action='store_true', help='Windows lifecycle only on A')
    parser.add_argument('--observe-windows', type=Path)
    parser.add_argument('--nested', action='store_true', help='first generation of A, or C with Windows')
    parser.add_argument('--dual-nested', action='store_true', help='both generations of Linux A and C')
    parser.add_argument('--timeout', type=int, default=120, help='seconds per marker')
    args = parser.parse_args()
    if args.dual_nested and (args.windows or 'C' not in args.vcpus):
        parser.error('--dual-nested requires Linux in A and C')
    if args.observe_windows and not args.windows:
        parser.error('--observe-windows requires --windows')
    if args.timeout <= 0:
        parser.error('timeout must be positive')
    if args.windows and args.nested and 'C' not in args.vcpus:
        parser.error('Windows with nested Linux requires C')
    with contextlib.ExitStack() as stack:
        stream = stack.enter_context(socket.socket(socket.AF_UNIX))
        stream.settimeout(1)
        deadline = time.monotonic() + args.timeout
        while True:
            try:
                stream.connect(str(args.directory.resolve() / 'serial.sock'))
                break
            except (FileNotFoundError, ConnectionRefusedError):
                if time.monotonic() >= deadline:
                    raise TimeoutError('serial socket unavailable')
                time.sleep(0.1)

        def log(name):
            return stack.enter_context((args.directory / name).open('xb', buffering=0))

        logs = {name: log(f'guest-{name}.log') for name in args.vcpus}
        observer = (lambda c: observe(c, args.directory, args.observe_windows)) if args.observe_windows else None
        check(Console(stream, log('serial.log'), logs, args.timeout), args.vcpus, args.windows, args.nested,
              observer, args.dual_nested)
    print('PASS: Linux online CPUs, independent commands, pause, resume, rolling replacement and drain')


if __name__ == '__main__':
    main()
