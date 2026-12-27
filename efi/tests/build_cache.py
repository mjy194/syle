"""Exercise real failed CMake configuration and reuse of the same Ninja tree."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from build_efi import ROOT, EFI_PATHS, build_dir, diagnostic_cache


class BuildCacheTests(unittest.TestCase):
    def test_recovery_and_identity(self):
        configured = diagnostic_cache(build_dir())
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp) / 'out'
            prefix = Path(tmp) / 'gnu-efi'
            (prefix / 'include').mkdir(parents=True)
            (prefix / 'include/efi').symlink_to(configured['EFI_INC'])
            (prefix / 'lib').symlink_to(configured['EFI_LIB'])
            env = {k: v for k, v in os.environ.items() if k not in EFI_PATHS}
            env['SYLE_BUILD_DIR'] = str(tree)

            def invoke(**paths):
                return subprocess.run([sys.executable, '-B', ROOT / 'efi/tests/build_efi.py', 'efi_smoke'],
                                      env={**env, **paths}, text=True, stdout=subprocess.PIPE,
                                      stderr=subprocess.STDOUT, timeout=120)

            failed = invoke(EFI_PREFIX=str(prefix / 'missing'))
            self.assertNotEqual(failed.returncode, 0)
            self.assertIn('GNU-EFI', failed.stdout)
            self.assertTrue((tree / 'CMakeCache.txt').is_file())
            self.assertFalse((tree / 'build.ninja').exists())
            recovered = invoke(EFI_PREFIX=str(prefix))
            self.assertEqual(recovered.returncode, 0, recovered.stdout)
            self.assertTrue((tree / 'smoke-esp/EFI/BOOT/BOOTX64.EFI').is_file())
            with patch.dict(os.environ, env, clear=True):
                values = diagnostic_cache(tree)
            self.assertEqual(values['EFI_PREFIX'], str(prefix))
            self.assertEqual(values['EFI_INC'], str(prefix / 'include/efi'))
            self.assertEqual(values['EFI_LIB'], str(prefix / 'lib'))
            for key in EFI_PATHS:
                mismatch = invoke(**{key: str(prefix / 'other')})
                self.assertNotEqual(mismatch.returncode, 0)
                self.assertIn('Incompatible ' + key, mismatch.stdout)
            # Explicitly configure another source root while keeping the same project.
            snapshot = Path(tmp) / 'snapshot'
            snapshot.mkdir()
            for part in ('efi', 'boot', 'krnl', 'include', 'user', 'hv', 'hvpp', 'guest'):
                (snapshot / part).symlink_to(ROOT / part)
            subprocess.run(['cmake', '-S', ROOT, '-B', tree, f'-DSYLE_SOURCE_DIR={snapshot}'],
                           env=env, check=True)
            wrong = invoke()
            self.assertNotEqual(wrong.returncode, 0)
            self.assertIn('Incompatible SYLE_SOURCE_DIR', wrong.stdout)
            subprocess.run(['cmake', '-S', ROOT, '-B', tree, '-DSYLE_BUILD_EFI=OFF'], env=env, check=True)
            disabled = invoke()
            self.assertNotEqual(disabled.returncode, 0)
            self.assertIn('Incompatible SYLE_BUILD_EFI', disabled.stdout)


if __name__ == '__main__':
    unittest.main()
