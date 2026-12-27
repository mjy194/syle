#!/usr/bin/env python3
"""Offline helpers for archived direct-Linux PIC04 runs.

The kernel and VMX entry used by the original launcher have been retired.
Keep the frozen input hashes and command layout available for comparing logs.
"""
import hashlib
import sys

FIXED = {
    "bzImage": "3d1c081c18e64ad97a44e2b038b8b3d0c733d38494b6293ba2402898c3a629e6",
    "initramfs.cpio": "7f71f66ed40ca0fa5e26e9dba8138672c148b0f720ed856a118b8955c36fa0a5",
}


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for data in iter(lambda: f.read(1024 * 1024), b""):
            h.update(data)
    return h.hexdigest()


def fixed_inputs(directory):
    result = {name: sha(directory / name) for name in FIXED}
    if result != FIXED:
        raise ValueError("fixed input hashes differ; do not silently replace the accepted baseline")
    return result


def command(run, code, qemu):
    return [qemu, "-machine", "q35,accel=kvm", "-cpu", "host", "-smp", "1", "-m", "512M",
            "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={code}",
            "-drive", f"if=pflash,format=raw,unit=1,file={run / 'vars.fd'}",
            "-drive", f"format=raw,readonly=on,file=fat:ro:{run / 'esp'}",
            "-net", "none", "-display", "none", "-monitor", "none", "-no-reboot",
            "-chardev", f"socket,id=terminal,path={run / 'console.sock'},server=on,wait=on,logfile={run / 'serial.log'},logappend=off",
            "-serial", "chardev:terminal"]


def main(argv=None):
    print("SKIP managed-terminal retired with the direct-Linux kernel. "
          "See hvpp/docs/cmake-guest.md for standalone ELF targets and m2/README.md for UEFI runs.",
          file=sys.stderr)
    return 77


if __name__ == "__main__":
    sys.exit(main())
