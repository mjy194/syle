"""Freeze the matching ESP and debug symbols before an MS-01 QEMU run."""
import fcntl
import os
import shutil

from build_efi import build, build_dir


BUILD = build_dir()
# Some runners enter efi/ for scripts/run.sh. Keep a relative override anchored
# to the caller's original working directory across those chdir calls.
os.environ['SYLE_BUILD_DIR'] = str(BUILD)


def copy_image(out):
    esp = out / 'esp'
    if esp.exists():
        shutil.rmtree(esp)
    shutil.copytree(BUILD / 'esp', esp)
    elf = out / 'krnl.elf'
    shutil.copyfile(BUILD / 'esp/syle/krnl.elf', elf)
    shutil.copyfile(BUILD / 'stage0.so', out / 'stage0.so')
    return esp, elf


def snapshot(out):
    out.mkdir(parents=True, exist_ok=True)
    with (BUILD / '.ms01-build.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        build('image')
        return copy_image(out)
