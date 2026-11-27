#!/usr/bin/env bash
set -euo pipefail
if (( $# < 1 )); then
  echo '用法: debug.sh <运行目录> [GDB 参数...]' >&2
  exit 2
fi
cd -- "$1"
shift
[[ -S gdb.sock && -r esp/syle/krnl.elf ]] || {
  echo '此目录没有可连接的 Syle 调试实例。' >&2
  exit 1
}
exec gdb -q -nx esp/syle/krnl.elf \
  -ex 'symbol-file krnl.debug' \
  -ex 'set pagination off' \
  -ex 'target remote ./gdb.sock' \
  -ex 'thbreak kernel_entry' "$@"
