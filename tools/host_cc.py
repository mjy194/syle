#!/usr/bin/env python3
"""Build host contracts with explicit C and freestanding C++ source lists.

C keeps its existing compiler and flags. C++ is compiled separately with the
same profile/sanitizer/ABI flags, the public include root, C++20, no exceptions
and no RTTI. The C linker
driver is deliberately retained: an accidental libstdc++ dependency must fail.
This helper does not infer dependencies or substitute test implementations.
"""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile


def main():
    args = sys.argv[1:]
    cc = shlex.split(os.environ.get("CC", "cc"))
    cpp = [arg for arg in args if Path(arg).suffix in (".cpp", ".cc", ".cxx")]
    if not cpp:
        return subprocess.call(cc + args)
    if "-c" in args:
        raise SystemExit("host_cc: use the C++ compiler directly for compile-only checks")
    cxx = shlex.split(os.environ.get("CXX", "c++"))
    public_include = str(Path(__file__).resolve().parents[1] / "include")
    flags = []
    skip = False
    paired = ("-I", "-D", "-U", "-include", "-isystem", "-iquote", "-imacros")
    keep_next = False
    for arg in args:
        if skip:
            skip = False
            continue
        if keep_next:
            flags.append(arg)
            keep_next = False
            continue
        if arg == "-o":
            skip = True
        elif arg in paired:
            flags.append(arg)
            keep_next = True
        elif arg.startswith("-std=") or arg.startswith(("-Wl,", "-l", "-L")):
            continue
        elif Path(arg).suffix in (".c", ".cpp", ".cc", ".cxx", ".s", ".S", ".o", ".a"):
            continue
        else:
            flags.append(arg)
    with tempfile.TemporaryDirectory(prefix="syle-host-cxx-") as tmp:
        objects = {}
        for index, source in enumerate(dict.fromkeys(cpp)):
            obj = str(Path(tmp) / f"{index}.o")
            subprocess.run(cxx + flags + ["-I", public_include, "-std=c++20", "-ffreestanding",
                           "-fno-exceptions", "-fno-rtti", "-c", source, "-o", obj], check=True)
            objects[source] = obj
        return subprocess.call(cc + [objects.get(arg, arg) for arg in args])


if __name__ == "__main__":
    try:
        sys.exit(main())
    except subprocess.CalledProcessError as exc:
        sys.exit(exc.returncode)
