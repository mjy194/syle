#!/bin/sh
# Two managed EPT roots and scripted CPU exits, with ASan and UBSan.
set -eu
exec sh "$(dirname "$0")/hvm_scalar_io.sh" domain-stress
