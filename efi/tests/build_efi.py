"""Shared Ninja build entry for standalone UEFI test drivers."""
import os
from pathlib import Path
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[2]
EFI_PATHS = ('EFI_PREFIX', 'EFI_INC', 'EFI_LIB')


def build_dir():
    return Path(os.environ.get('SYLE_BUILD_DIR', ROOT / 'build/efi-tests')).resolve()


def diagnostic_cache(directory):
    """Validate ownership even when configure failed before creating Ninja files."""
    cache = directory / 'CMakeCache.txt'
    ready = (directory / 'build.ninja').is_file()
    if not cache.is_file():
        if ready:
            raise SystemExit(f'Missing CMakeCache.txt for Ninja tree {directory}')
        return {}
    values = {line.split(':', 1)[0]: line.split('=', 1)[1]
              for line in cache.read_text().splitlines()
              if '=' in line and not line.startswith(('#', '//'))}

    def reject(key):
        raise SystemExit(f'Incompatible {key} in {directory}. Select a fresh EFI diagnostic tree with SYLE_BUILD_DIR.')

    if values.get('CMAKE_HOME_DIRECTORY') not in (str(ROOT), str(ROOT / 'efi')):
        reject('CMAKE_HOME_DIRECTORY')
    if values.get('CMAKE_GENERATOR') != 'Ninja':
        reject('CMAKE_GENERATOR')
    for key in ('SYLE_UEFI_RUNTIME', 'SYLE_M2'):
        if values.get(key, 'OFF').upper() not in ('OFF', 'FALSE', '0', 'NO'):
            reject(key)
    for key in ('SYLE_BUILD_EFI', 'SYLE_EFI_TESTS'):
        if (ready or key in values) and values.get(key, '').upper() not in ('ON', 'TRUE', '1', 'YES'):
            reject(key)
    if ready or 'SYLE_SOURCE_DIR' in values:
        source = values.get('SYLE_SOURCE_DIR')
        if not source or not Path(source).is_absolute() or Path(source).resolve() != ROOT:
            reject('SYLE_SOURCE_DIR')
    if ready:
        for key in EFI_PATHS:
            requested = os.environ.get(key)
            if not values.get(key) or (requested and Path(requested).resolve() != Path(values[key]).resolve()):
                reject(key)
    return values


def build(*targets):
    directory = build_dir()
    os.environ['SYLE_BUILD_DIR'] = str(directory)
    values = diagnostic_cache(directory)
    if not (directory / 'build.ninja').is_file():
        # A failed prefix check also cached both paths derived from that prefix.
        # Keep unrelated settings, including explicit compiler selections.
        reset = [f'-U{key}' for key in EFI_PATHS if os.environ.get('EFI_PREFIX') or os.environ.get(key)]
        subprocess.run(['cmake', '-S', values.get('CMAKE_HOME_DIRECTORY', ROOT),
                        '-B', directory, '-G', 'Ninja', *reset,
                        '-DSYLE_EFI_TESTS=ON', '-DSYLE_QEMU_TESTS=ON'], check=True)
        diagnostic_cache(directory)
    subprocess.run(['cmake', '--build', directory, '--target', *targets], check=True)
    return directory


if __name__ == '__main__':
    if sys.argv[1:] == ['--print-dir']:
        print(build_dir())
    else:
        build(*(sys.argv[1:] or ['image']))
