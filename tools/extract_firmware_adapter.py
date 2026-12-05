#!/usr/bin/env python3
"""Extract an explicitly bounded C runtime adapter for host fixtures."""
from pathlib import Path
import sys

root = Path(__file__).resolve().parents[1]
source = (root / "hv/runtime/firmware.c").read_text()
name, output = sys.argv[1:]
begin, end = (f"/* firmware_{name}_{edge} */\n" for edge in ("begin", "end"))
if source.count(begin) != 1 or source.count(end) != 1:
    raise ValueError(f"expected one marker pair for {name}")
first = source.index(begin) + len(begin)
Path(output).write_text(source[first:source.index(end, first)])
