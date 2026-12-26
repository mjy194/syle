"""Run the M5 serial acceptance client against fragmented host/guest frames."""
from io import BytesIO
from pathlib import Path
import runpy
import unittest
from unittest.mock import patch

runner = runpy.run_path(str(Path(__file__).with_name('check-pair.py')))


class Link:
    def __init__(self):
        self.wire = bytearray(b'M5 [a/b] select [q]uit\r\n')
        self.active, self.attached = 'A', False
        self.running, self.mode = set(), {}
        self.line = bytearray()
        self.after = b'0x100'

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
            if data != b'\r':
                self.line.extend(data)
                return
            self.output(b'\r\nM5_' + self.line.split(b"'")[-1] + b'\r\n# ')
            self.line.clear()
            return
        if data == b'q':
            self.wire.extend(b'M5 closed\nMULTI.ROUNDS serial=0x4\n parallel=0x0\n'
                             b'MULTI.DRAIN baseline=0x100\n after=' + self.after +
                             b'\nMGMT.EXIT status=0x0000000000000000\nKRNL.IDLE\n')
            return
        if data in (b'a', b'b'):
            self.active = data.upper().decode()
        message = {b'a': 'selected', b'b': 'selected', b'c': 'ready', b'n': 'ready', b's': 'running',
                   b'p': 'paused', b'd': 'destroyed', b'i': 'attached', b'\x1d': 'detached'}[data]
        self.wire.extend(f'M5 {self.active} {message}\n'.encode())
        if data in (b'c', b'n'):
            self.mode[self.active] = data
        self.attached = data == b'i'
        if data not in (b's', b'p', b'd'):
            return
        if data == b's':
            self.running.add(self.active)
        else:
            self.running.remove(self.active)
        if len(self.running) == 2:
            self.wire.extend(b'M5 round\n')
        elif self.running:
            self.wire.extend(f'M5 step {next(iter(self.running))}\n'.encode())
        if data == b's' and self.active in self.mode:
            self.output(b'SYLE_DISK_ROOT_READY\n')
            if self.mode.pop(self.active) == b'n':
                self.output(b'vmx=1\nKVM_RUN 1 exit=2\nL2 OUT A\nKVM_RUN 2 exit=2\nL2 OUT B\n'
                            b'KVM_RUN 3 exit=5\nL2_64 RIP=18 R8=1234567800000042 RAX=1234567800000042\n'
                            b'KVM_L2_64_RESUME_PASS\nKVM_PROBE_DONE rc=0\n# ')
            else:
                self.output(b'vmx=0\nopen /dev/kvm: No such file or directory\nKVM_PROBE_DONE rc=1\n# ')


class TestPair(unittest.TestCase):
    def console(self):
        return runner['Console'](Link(), BytesIO(), {'A': BytesIO(), 'B': BytesIO()}, 2)

    @patch('select.select', side_effect=lambda readers, *_: (readers if readers[0].wire else [], [], []))
    @patch('time.sleep')
    @patch('builtins.print')
    def test_modes(self, *_):
        for windows, nested in ((False, True), (False, False), (True, False)):
            c = self.console()
            runner['check'](c, windows, nested)
            self.assertEqual(b'L2 OUT A' in c.logs['A'].getvalue(), nested)
            self.assertNotIn(b'L2 OUT A', c.logs['B'].getvalue())
            self.assertIn(b'M5_B_SURVIVES_DESTROY', c.logs['B'].getvalue())

    def test_no_guest_management_injection(self):
        c = self.console()
        c.stream.output(b'M5 closed\nM5 failed\n\x00')
        c.expect(b'M5 failed\n\x00', 'A')
        self.assertNotIn(b'M5 closed', c.pending['host'])
        self.assertFalse(c.pending['B'])

    def test_reject_bad_frame_and_page_leak(self):
        c = self.console()
        c.stream.wire.extend(b'GUEST.B 0\n')
        with self.assertRaises(RuntimeError):
            c.expect(b'unreachable')
        c = self.console()
        c.stream.after = b'0x101'
        with self.assertRaisesRegex(RuntimeError, 'page counts changed'):
            c.finish(None)
        with self.assertRaisesRegex(RuntimeError, 'unexpected round counts'):
            self.console().finish('parallel')


if __name__ == '__main__':
    unittest.main()
