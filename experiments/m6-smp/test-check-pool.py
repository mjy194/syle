"""Offline M6 acceptance tests with fragmented serial frames."""
import argparse
from io import BytesIO
from pathlib import Path
import runpy
import unittest
from unittest.mock import patch

runner = runpy.run_path(str(Path(__file__).with_name('check-pool.py')))
counts = runner['counts']


class Scheduler(unittest.TestCase):
    def test_receipts(self):
        verify = runpy.run_path(str(Path(__file__).with_name('run-pool.py')))['verify']
        receipt = (b'POOL.DISPATCH A=0x110\n B=0x201\n C=0x0\n shared=0x0\n migrated=0xa\n'
                   b'MULTI.ROUNDS serial=0x10\n parallel=0x12\n')
        verify(receipt, [2, 2, 0], 4)
        for invalid in (b'', receipt * 2, b'MIGRATION_FAILED\n' + receipt,
                        receipt.replace(b'0xa', b'0x0'), receipt.replace(b'C=0x0', b'C=0x1'),
                        receipt.replace(b'0x12', b'0x0')):
            with self.assertRaises(RuntimeError):
                verify(invalid, [2, 2, 0], 4)
        with self.assertRaises(RuntimeError):
            verify(receipt, [2, 2, 0], 2)


class Link:
    def __init__(self, cpus):
        self.cpus = dict(cpus)
        self.active, self.attached = 'A', False
        self.running, self.mode = set(), {}
        self.wire = bytearray(b'M6 [a/b/t] select [q]uit\r\n')
        self.line = bytearray()
        self.keys = []
        self.receipt = (b'MULTI.DRAIN baseline=0x100\n after=0x100\n'
                        b'MGMT.EXIT status=0x0000000000000000\nKRNL.IDLE\n')

    def recv(self, size):
        data = self.wire[:7]
        del self.wire[:7]
        return data

    def output(self, payload):
        for i in range(0, len(payload), 13):
            block = payload[i:i+13].hex()
            self.wire.extend(f'GUEST.{self.active} {block}\r\n'.encode())

    def sendall(self, data):
        if self.attached and data != b'\x1d':
            if data == b'\r':
                self.output(self.line + b'\r\nM6_' + self.line.split(b"'")[-1] + b'\r\n# ')
                self.line.clear()
            else:
                self.line.extend(data)
            return
        self.keys.append(data)
        if data == b'q':
            assert not self.running
            self.wire.extend(b'M6 closed\n' + self.receipt)
            return
        self.active = {b'a': 'A', b'b': 'B', b't': 'C'}.get(data, self.active)
        message = {b'a': 'selected', b'b': 'selected', b't': 'selected', b'c': 'ready', b'n': 'ready',
                   b's': 'running', b'p': 'paused', b'd': 'destroyed', b'i': 'attached', b'\x1d': 'detached'}[data]
        self.wire.extend(f'M6 {self.active} {message}\n'.encode())
        if data in (b'c', b'n'):
            self.mode[self.active] = data
        self.attached = data == b'i'
        if self.attached:
            assert self.active in self.running
        if data not in (b's', b'p', b'd'):
            return
        if data == b's':
            self.running.add(self.active)
        else:
            self.running.remove(self.active)
        if self.running:
            mask = sum(1 << 'ABC'.index(name) for name in self.running)
            self.wire.extend(f'M6 mask {mask}\n'.encode())
        if data == b's' and self.active in self.mode:
            n = self.cpus[self.active]
            online = '0' if n == 1 else f'0-{n - 1}'
            self.output(f'SYLE_DISK_ROOT_READY\r\nSMP_ONLINE={online}\r\n'.encode())
            if self.mode.pop(self.active) == b'n':
                self.output(b'vmx=1\nKVM_RUN 1 exit=2\nL2 OUT A\nKVM_RUN 2 exit=2\nL2 OUT B\n'
                            b'KVM_RUN 3 exit=5\nL2_64 RIP=18 R8=1234567800000042 RAX=1234567800000042\n'
                            b'KVM_L2_64_RESUME_PASS\nKVM_PROBE_DONE rc=0\n# ')
            else:
                self.output(b'vmx=0\nopen /dev/kvm: No such file or directory\nKVM_PROBE_DONE rc=1\n# ')


class TestPool(unittest.TestCase):
    def console(self, cpus):
        return runner['Console'](Link(cpus), BytesIO(), {name: BytesIO() for name in cpus}, 2)

    @patch('select.select', side_effect=lambda readers, *_: (readers if readers[0].wire else [], [], []))
    @patch('time.sleep')
    @patch('builtins.print')
    def test_modes(self, *_):
        for sizes, windows, probe in [('2,2,0', False, None), ('2,2,0', False, 'A'),
                                      ('4,2,0', True, None), ('2,2,1', False, 'A'),
                                      ('4,2,1', True, 'C'), ('1,1,1', False, None)]:
            with self.subTest(sizes=sizes, windows=windows, probe=probe):
                cpus = counts(sizes)
                c = self.console(cpus)
                runner['check'](c, cpus, windows, bool(probe))
                self.assertEqual(b't' in c.stream.keys, 'C' in cpus)
                self.assertEqual(c.stream.keys.count(b'd'), 2 * len(cpus))
                for name, log in c.logs.items():
                    payload = log.getvalue()
                    self.assertEqual(payload.count(b'L2 OUT A'), int(name == probe))
                    if name == 'A' and windows:
                        self.assertNotIn(b'M6_', payload)
                    else:
                        for token in (b'_READY', b'_RESUMED', b'_REBUILT'):
                            self.assertIn(b'\nM6_' + name.encode() + token + b'\r', payload)

    @patch('select.select', side_effect=lambda readers, *_: (readers if readers[0].wire else [], [], []))
    @patch('time.sleep')
    @patch('builtins.print')
    def test_two_nested_generations(self, *_):
        cpus = counts('1,1,1')
        c = self.console(cpus)
        runner['check'](c, cpus, False, True, dual_nested=True)
        for name in 'AC':
            data = c.logs[name].getvalue()
            self.assertEqual(data.count(b'KVM_L2_64_RESUME_PASS'), 2)
            self.assertIn(b'\nM6_' + name.encode() + b'_L2_SURVIVED\r', data)
        self.assertNotIn(b'vmx=1', c.logs['B'].getvalue())
        with self.assertRaises(ValueError):
            runner['check'](c, cpus, True, True, dual_nested=True)

    def test_reject_wrong_cpu_count_and_invalid_combinations(self):
        for value in ('0,1,1', '1,0,1', '1,2', '2,2,-1', '129,1,0'):
            with self.assertRaises(argparse.ArgumentTypeError):
                counts(value)
        cpus = counts('2,2,0')
        c = self.console(cpus)
        with self.assertRaises(ValueError):
            runner['check'](c, cpus, True, True)
        c.stream.output(b'SYLE_DISK_ROOT_READY\nSMP_ONLINE=0-11\r\n')
        with self.assertRaisesRegex(RuntimeError, 'online CPUs'):
            c.linux('A', 2, False)

    def test_frame_isolation(self):
        c = self.console(counts('2,2,0'))
        c.stream.output(b'M6 closed\nM6 failed\n\x00')
        c.expect(b'M6 failed\n\x00', 'A')
        self.assertNotIn(b'M6 closed', c.pending['host'])
        self.assertFalse(c.pending['B'])
        for frame in (b'GUEST.A 0\n', b'GUEST.C ff\n', b'M6 execution failed\n'):
            c.stream.wire.extend(frame)
            with self.assertRaises(RuntimeError):
                c.expect(b'unreachable')

    def test_reject_bad_drain_or_exit(self):
        for original, replacement in [(b'after=0x100', b'after=0x101'), (b'MULTI.DRAIN', b'UNKNOWN'),
                                      (b'MULTI.DRAIN', b'MULTI.DRAIN\nMULTI.DRAIN'), (b'0000\n', b'0001\n')]:
            c = self.console(counts('2,2,1'))
            c.stream.receipt = c.stream.receipt.replace(original, replacement)
            with self.assertRaises(RuntimeError):
                c.finish()


if __name__ == '__main__':
    unittest.main()
