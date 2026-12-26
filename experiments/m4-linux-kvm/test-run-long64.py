"""Linux host-only process-group cleanup regression; no QEMU or KVM required."""
import ctypes
import importlib.util
from pathlib import Path
import os
import signal
import subprocess
import sys
import unittest

sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location('long64', Path(__file__).with_name('run-long64.py'))
long64 = importlib.util.module_from_spec(spec)
spec.loader.exec_module(long64)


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
