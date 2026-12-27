#!/usr/bin/env python3
"""Small read-only provenance record. Not a hermetic/reproducible-build claim.
Only explicitly selected tool/version and build-input paths are examined; the
process environment, credentials and unrelated host files are never dumped.
"""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'efi/tests'))
from build_efi import build_dir, diagnostic_cache, EFI_PATHS
sys.path.pop(0)

BUILD_TOOLS = {'gcc': 'CMAKE_C_COMPILER', 'g++': 'CMAKE_CXX_COMPILER',
               'asm': 'CMAKE_ASM_COMPILER', 'ld': 'CMAKE_LINKER',
               'objcopy': 'CMAKE_OBJCOPY', 'cmake': 'CMAKE_COMMAND',
               'ninja': 'CMAKE_MAKE_PROGRAM'}


def file_record(path):
    p = Path(path)
    result = {'path': str(p)}
    try:
        if not p.is_file():
            result['status'] = 'missing-or-not-regular-file'
        else:
            result.update(status='recorded', bytes=p.stat().st_size,
                          sha256=hashlib.sha256(p.read_bytes()).hexdigest())
    except OSError as error:
        result.update(status='unavailable', error=str(error))
    return result


def collect(directory=None):
    result = {'scope': 'Selected executable versions and firmware/build inputs only; dynamic libraries, host kernel and every build dependency are not captured.',
              'tools': {}, 'inputs': {}}
    tools = {'qemu': os.environ.get('QEMU', 'qemu-system-x86_64'),
             'gdb': os.environ.get('GDB', 'gdb')}
    if directory is None:
        directory = build_dir()
    if (directory / 'build.ninja').is_file():
        values = diagnostic_cache(directory)
        # Only project the fields we use. Never publish the entire cache.
        keys = ('SYLE_SOURCE_DIR', *EFI_PATHS, *BUILD_TOOLS.values())
        for key in keys:
            if not values.get(key):
                raise SystemExit(f'Missing {key} in {directory}/CMakeCache.txt')
        result['cmakeCache'] = {key: values[key] for key in keys}
        tools.update({name: values[key] for name, key in BUILD_TOOLS.items()})
        for key, names in [('EFI_INC', ('efi.h',)),
                           ('EFI_LIB', ('crt0-efi-x86_64.o', 'elf_x86_64_efi.lds', 'libefi.a', 'libgnuefi.a'))]:
            for name in names:
                result['inputs'][key + '/' + name] = file_record(Path(values[key]) / name)
    else:
        result['cmakeCache'] = None
        tools.update({name: name for name in ('gcc', 'g++', 'ld', 'cmake', 'ninja')})
    for name, executable in tools.items():
        entry = {'command': [executable, '--version']}
        resolved = shutil.which(executable)
        if resolved:
            entry['executable'] = file_record(resolved)
        try:
            run = subprocess.run(entry['command'], text=True,
                                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                 timeout=10, check=False)
            entry.update(status='recorded' if run.returncode == 0 else 'version-command-failed',
                         exitCode=run.returncode, versionLines=run.stdout.splitlines()[:4])
        except (OSError, subprocess.TimeoutExpired) as error:
            entry.update(status='unavailable', error=str(error))
        result['tools'][name] = entry
    for name in ('OVMF_CODE', 'OVMF_VARS', 'VGA_ROM'):
        value = os.environ.get(name)
        result['inputs'][name] = file_record(value) if value else {'status': 'not-explicitly-set'}
    return result


if __name__ == '__main__':
    print(json.dumps(collect(build_dir()), indent=2))
