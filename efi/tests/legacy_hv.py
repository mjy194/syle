"""Report retired C guest diagnostics without starting a build or VM."""
import sys


def retired(target):
    print(f'SKIP {target} requires the retired HV guest implementation '
          '(see docs/TESTING.md)', file=sys.stderr)
    raise SystemExit(77)
