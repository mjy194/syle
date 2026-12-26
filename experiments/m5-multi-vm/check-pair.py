"""Drive a fresh M5 m2/run.py --socket session with two independent disks."""
import argparse
import contextlib
from pathlib import Path
import re
import select
import secrets
import socket
import time


class Console:
    def __init__(self, stream, raw, logs, timeout):
        self.stream, self.raw, self.logs = stream, raw, logs
        self.timeout = timeout
        self.partial = bytearray()
        self.pending = {name: bytearray() for name in ('host', 'A', 'B')}
        self.releases = bytearray()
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
            prefix, tag, payload = line.partition(b'GUEST.')
            if tag:
                if not re.fullmatch(rb'[AB] (?:[0-9a-f]{2}){1,123}', payload):
                    raise RuntimeError(f'invalid guest frame {line!r}')
                name = chr(payload[0])
                chunk = bytes.fromhex(payload[2:].decode('ascii'))
                self.pending[name].extend(chunk)
                self.logs[name].write(chunk)
            if prefix:
                if re.search(rb'M5 .*?(failed|unavailable|powered off)|PANIC|RING3.USER_FAULT', prefix):
                    raise RuntimeError(prefix)
                self.pending['host'].extend(prefix + b'\n')
                self.releases.extend(prefix + b'\n')

    def expect(self, marker, name='host'):
        deadline = time.monotonic() + self.timeout
        buf = self.pending[name]
        while marker not in buf:
            if time.monotonic() >= deadline:
                raise TimeoutError(f'{name} missing {marker!r}, recent output {buf[-400:]!r}')
            self.receive()
        del buf[:buf.index(marker) + len(marker)]

    def command(self, name, key, message):
        if self.active != name:
            self.stream.sendall(name.lower().encode())
            self.expect(f'M5 {name} selected'.encode())
            self.active = name
        self.stream.sendall(key)
        self.expect(f'M5 {name} {message}'.encode())
        print(name, message, flush=True)

    def boot(self, name, nested=False, paired=False):
        self.pending[name].clear()
        self.command(name, b'n' if nested else b'c', 'ready')
        self.resume(name, paired)

    def resume(self, name, paired=True):
        self.command(name, b's', 'running')
        self.expect(b'M5 round' if paired else f'M5 step {name}'.encode())

    def pause(self, name):
        self.command(name, b'p', 'paused')
        self.expect(b'M5 step B' if name == 'A' else b'M5 step A')

    def linux(self, name, nested=False):
        self.expect(b'SYLE_DISK_ROOT_READY', name)
        if nested:
            for marker in (b'vmx=1', b'KVM_RUN 1 exit=2', b'L2 OUT A', b'KVM_RUN 2 exit=2',
                           b'L2 OUT B', b'KVM_RUN 3 exit=5',
                           b'L2_64 RIP=18 R8=1234567800000042 RAX=1234567800000042',
                           b'KVM_L2_64_RESUME_PASS', b'KVM_PROBE_DONE rc=0'):
                self.expect(marker, name)
        else:
            for marker in (b'vmx=0', b'open /dev/kvm: No such file or directory', b'KVM_PROBE_DONE rc=1'):
                self.expect(marker, name)
        self.expect(b'# ', name)
        print(name, 'Linux shell, Nested' if nested else 'Linux shell, ordinary', flush=True)

    def shell(self, name, token, readonly=False, require=b''):
        self.command(name, b'i', 'attached')
        command = require + b' && ' if require else b''
        if readonly:
            command += b'mount -t ext2 -o remount,ro /dev/vda2 / && '
        # A split literal keeps an echoed command from satisfying the response.
        command += b"echo 'M5_'" + token + b'\r'
        for byte in command:
            self.stream.sendall(bytes([byte]))
            time.sleep(0.02)
            if select.select([self.stream], [], [], 0)[0]:
                self.receive()
        self.expect(b'\nM5_' + token + b'\r', name)
        self.expect(b'# ', name)
        self.command(name, b'\x1d', 'detached')

    def finish(self, rounds):
        self.stream.sendall(b'q')
        self.expect(b'M5 closed')
        self.expect(b'MGMT.EXIT status=0x0000000000000000')
        self.expect(b'KRNL.IDLE')
        receipts = re.findall(rb'MULTI\.ROUNDS serial=(0x[0-9a-f]+)\s+parallel=(0x[0-9a-f]+)\s+'
                              rb'MULTI\.DRAIN baseline=(0x[0-9a-f]+)\s+after=(0x[0-9a-f]+)', self.releases)
        if len(receipts) != 1 or self.releases.count(b'MULTI.DRAIN') != 1:
            raise RuntimeError(f'missing or duplicate final host receipt {receipts!r}')
        serial, parallel, baseline, after = (int(v, 16) for v in receipts[0])
        if baseline != after:
            raise RuntimeError(f'host page counts changed from {baseline:#x} to {after:#x}')
        if not (serial or parallel) or (rounds == 'serial' and parallel) or (rounds == 'parallel' and serial):
            raise RuntimeError(f'unexpected round counts serial={serial} parallel={parallel}')
        print(f'Rounds serial={serial} parallel={parallel}, drained to {after:#x} pages')


def check(c, windows, nested, rounds=None):
    marker = b'/m5-b-' + secrets.token_hex(6).encode()
    absent = b'! read value 2>/dev/null < ' + marker
    c.expect(b'M5 [a/b] select')
    c.expect(b'[q]uit')
    c.boot('A', nested)
    c.boot('B', paired=True)
    if not windows:
        c.linux('A', nested)
    c.linux('B')
    c.pause('A')
    c.shell('B', b'B_SURVIVES_PAUSE', readonly=True, require=b'echo B > ' + marker)
    c.resume('A')
    c.pause('B')
    if not windows:
        c.shell('A', b'A_SURVIVES_PAUSE', readonly=True, require=absent)
    c.resume('B')
    c.command('A', b'd', 'destroyed')
    c.expect(b'M5 step B')
    c.shell('B', b'B_SURVIVES_DESTROY', require=b'read value < ' + marker + b' && case $value in B) :;; *) false;; esac')
    c.boot('A', paired=True)
    if not windows:
        c.linux('A')
    c.command('B', b'd', 'destroyed')
    c.expect(b'M5 step A')
    if not windows:
        c.shell('A', b'A_SURVIVES_DESTROY', readonly=True, require=absent)
    c.boot('B', paired=True)
    c.linux('B')
    c.shell('B', b'B_REBUILT', readonly=True, require=absent)
    c.command('B', b'd', 'destroyed')
    c.expect(b'M5 step A')
    c.command('A', b'd', 'destroyed')
    c.finish(rounds)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--ordinary', action='store_true', help='two ordinary Linux profiles')
    mode.add_argument('--windows', action='store_true', help='Windows lifecycle on A, ordinary Linux shell on B')
    parser.add_argument('--rounds', choices=['serial', 'parallel'], help='require the selected execution path exclusively')
    parser.add_argument('--timeout', type=int, default=120, help='seconds per expected marker')
    args = parser.parse_args()
    if args.timeout <= 0:
        parser.error('timeout must be positive')
    with contextlib.ExitStack() as stack:
        stream = stack.enter_context(socket.socket(socket.AF_UNIX))
        stream.settimeout(1)
        for _ in range(300):
            try:
                stream.connect(str(args.directory.resolve() / 'serial.sock'))
                break
            except (FileNotFoundError, ConnectionRefusedError):
                time.sleep(0.1)
        else:
            raise TimeoutError('serial socket unavailable')
        def log(name):
            return stack.enter_context((args.directory / name).open('xb', buffering=0))
        c = Console(stream, log('serial.log'), {name: log(f'guest-{name}.log') for name in 'AB'}, args.timeout)
        check(c, args.windows, not (args.windows or args.ordinary), args.rounds)
    print('PASS: independent pause, resume, rolling replacement, paired execution and drain')


if __name__ == '__main__':
    main()
