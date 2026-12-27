"""Check the headers actually opened by MS01's three host compiles."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from build_efi import ROOT, EFI_PATHS, build_dir, diagnostic_cache


class MS01Paths(unittest.TestCase):
    def test_split_install_and_cache_reuse(self):
        configured = diagnostic_cache(build_dir())
        suites = ('firmware-diagnostics', 'console', 'uart')
        # MS01 stores report paths relative to the repository root.
        (ROOT / 'build').mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='ms01-paths-') as tmp:
            work = Path(tmp)
            headers, archives = work / 'headers', work / 'archives'
            headers.symlink_to(configured['EFI_INC'])
            archives.symlink_to(configured['EFI_LIB'])
            env = {key: value for key, value in os.environ.items() if key not in EFI_PATHS}
            env['SYLE_BUILD_DIR'] = str(work / 'tree')
            split = dict(EFI_INC=str(headers), EFI_LIB=str(archives))

            def run(selection, output, **overrides):
                result = subprocess.run([sys.executable, '-B', ROOT / 'ms01/run.py',
                                         '--only', ','.join(selection), '--output', output],
                                        cwd=ROOT, env={**env, **overrides}, text=True,
                                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=240)
                if result.returncode:
                    logs = [p.read_text(errors='replace')[-2000:] for p in output.glob('*.log')]
                    self.fail(result.stdout + '\n'.join(logs))
                cache = json.loads((output / 'runtime-fingerprint.json').read_text())['cmakeCache']
                for key, value in split.items():
                    self.assertEqual(cache[key], value)

            run(('build', *suites), work / 'first', **split)
            # Trace host includes on reuse so a second system installation cannot
            # make a fallback to /usr look like a successful cache handoff.
            trace = work / 'trace-cc'
            trace.write_text('#!/bin/sh\nexec "$HOST_CC" -H "$@"\n')
            trace.chmod(0o700)
            run(suites, work / 'reuse', CC=str(trace), HOST_CC=env.get('CC') or 'gcc')
            for suite in suites:
                log = (work / 'reuse' / f'{suite}.log').read_text(errors='replace')
                self.assertIn(str(headers / 'efi.h'), log, suite)


if __name__ == '__main__':
    unittest.main()
