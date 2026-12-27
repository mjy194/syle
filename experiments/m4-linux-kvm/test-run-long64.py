"""Linux host-only process cleanup and domain receipt tests."""
import ctypes
import importlib.util
import io
from pathlib import Path
import os
import runpy
import signal
import socket
import subprocess
import sys
import unittest

sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location('long64', Path(__file__).with_name('run-long64.py'))
long64 = importlib.util.module_from_spec(spec)
spec.loader.exec_module(long64)


class Domains(unittest.TestCase):
    def test_fast_management_exit(self):
        console = runpy.run_path(str(Path(__file__).resolve().parents[2] / 'm2/check_manual.py'))['Console']
        client, peer = socket.socketpair()
        with client, peer:
            # Make the last response and EOF readable together, as on a fast exit.
            peer.sendall(b'MGMT.EXIT status=0x0000000000000000\r\nKRNL.IDLE\r\n')
            peer.shutdown(socket.SHUT_WR)
            terminal = console(client, io.BytesIO())
            terminal.send(b'q')
            self.assertEqual(peer.recv(1), b'q')
            terminal.expect(b'MGMT.EXIT status=0x0000000000000000')
            terminal.expect(b'KRNL.IDLE')
            with self.assertRaises(EOFError):
                terminal.expect(b'missing marker')

    def test_three_generations(self):
        log = ''.join('DOMAIN.PAIR same=0x40\n parallel=0x40\n retry=0x8\n irq_pairs=0x80\n'
                      f'DOMAIN.CLOSED switches=0x10\n l2_active=0x{nested}\nFMG.RELEASE generation={i}\n'
                      for i, nested in enumerate((1, 0, 1), 1))
        long64.check_domains(log)
        for field in ('same=0x40', 'parallel=0x40', 'retry=0x8', 'irq_pairs=0x80', 'l2_active=0x1',
                      'l2_active=0x0', 'switches=0x10', 'FMG.RELEASE'):
            with self.subTest(field=field), self.assertRaises(RuntimeError):
                replacement = 'l2_active=0x1' if field == 'l2_active=0x0' else field.split('=')[0] + '=0x0'
                long64.check_domains(log.replace(field, replacement, 1))
        for extra in ('DOMAIN.PAIR', 'DOMAIN.CLOSED', 'DOMAIN.FAIL'):
            with self.assertRaises(RuntimeError):
                long64.check_domains(log + extra)


class Cleanup(unittest.TestCase):
    def test_launcher_exits_before_stubborn_child(self):
        libc = ctypes.CDLL(None, use_errno=True)
        previous = ctypes.c_int()
        self.assertEqual(libc.prctl(37, ctypes.byref(previous), 0, 0, 0), 0)
        self.assertEqual(libc.prctl(36, 1, 0, 0, 0), 0)  # Adopt/reap orphaned test children.
        try:
            for exits_first in (False, True):
                with self.subTest(exits_first=exits_first):
                    code = '''
import os, signal, sys
r, w = os.pipe()
pid = os.fork()
if pid == 0:
    os.close(r)
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
    os.write(w, b'R')
    os.close(w)
    while True: signal.pause()
os.close(w)
assert os.read(r, 1) == b'R'
os.close(r)
print(pid, flush=True)
if sys.argv[1] == 'exit': sys.exit(0)
while True: signal.pause()
'''
                    vm = subprocess.Popen([sys.executable, '-c', code, 'exit' if exits_first else 'wait'],
                                          stdout=subprocess.PIPE, text=True, start_new_session=True)
                    child = int(vm.stdout.readline())
                    try:
                        if exits_first:
                            vm.wait(timeout=3)
                        self.assertTrue(long64.group_running(vm.pid))
                        long64.stop_group(vm, grace=1)
                        self.assertFalse(long64.group_running(vm.pid))
                        pid, status = os.waitpid(child, 0)
                        self.assertEqual(pid, child)
                        self.assertTrue(os.WIFSIGNALED(status))
                        self.assertEqual(os.WTERMSIG(status), signal.SIGKILL)
                        long64.stop_group(vm, grace=1)  # Already absent is harmless.
                    finally:
                        try:
                            os.killpg(vm.pid, signal.SIGKILL)
                        except ProcessLookupError:
                            pass
                        vm.wait(timeout=3)
                        vm.stdout.close()
                        try:
                            os.waitpid(child, 0)
                        except ChildProcessError:
                            pass
        finally:
            self.assertEqual(libc.prctl(36, previous.value, 0, 0, 0), 0)


if __name__ == '__main__':
    unittest.main()
