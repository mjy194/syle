#!/usr/bin/env bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
build=efi/build/win11-queue-recheck/winput-release
disk_dir="$HOME/vms/w11-syle-1w352O"
saved="$HOME/vms/syle-persistent/w11-saved.qcow2"
persist=false
nested=false
debug_options=()
native_debug=false
perf=false
rebuild=false
for option in "$@"; do
  case "$option" in
    --persist) persist=true ;;
    --rebuild) rebuild=true ;;
    --perf) perf=true; rebuild=true ;;
    --debug) native_debug=true ;;
    --gdb) debug_options=(--debug) ;;
    --nested) nested=true ;;
    *) echo '用法: ./dev.sh [--persist] [--nested] [--rebuild] [--perf] [--debug | --gdb]' >&2; exit 2 ;;
  esac
done
if "$native_debug" && (( ${#debug_options[@]} )); then
  echo '请选择 --debug 或 --gdb。' >&2
  exit 2
fi
create_key=c
if "$nested"; then
  build=efi/build/win11-queue-recheck/wlapic-cache
  create_key=n
fi
if "$persist"; then
  disk="${SYLE_WIN11_DISK:-$saved}"
  disk_options=()
else
  disk="${SYLE_WIN11_DISK:-$disk_dir/w11.qcow2}"
  if [[ ! -e "$disk" && -z ${SYLE_WIN11_DISK:-} ]]; then disk="$saved"; fi
  disk_options=(--disk-snapshot)
fi
[[ -f "$disk" ]] || { printf '磁盘不存在：%s\n' "$disk" >&2; exit 1; }
# Keep the private ESP and any one-off build off the source volume. The disk
# and cached profiles above are external to this directory, even with --persist.
tmp_root=$(realpath -e -- "${TMPDIR:-/tmp}")
scratch=$(mktemp -d -- "$tmp_root/syle-dev.XXXXXXXXXX")
readonly scratch tmp_root
cleanup() {
  [[ "$scratch" == "$tmp_root"/syle-dev.?????????? && "$(realpath -e -- "$scratch")" == "$scratch" ]] || return 1
  rm -rf -- "$scratch"
}
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
run_dir="$scratch/run"
# Allow for the 64 MiB seed, firmware, debug symbols and compiler outputs.
required=96
if "$native_debug" || "$rebuild"; then required=192; fi
available=$(df -BM --output=avail -- "$scratch" | awk 'NR==2 {print $1+0}')
if (( available < required )); then
  printf '临时目录 %s 仅剩 %s MiB，预计需要 %s MiB。请将 TMPDIR 指向空间充足的目录。\n' "$tmp_root" "$available" "$required" >&2
  exit 1
fi

if "$native_debug" || "$rebuild"; then
  # Build at its final path; CMake embeds absolute paths. Leave cached builds intact.
  build="$scratch/build"
  inputs="$PWD/efi/build/win11-queue-recheck"
  profile=()
  if "$nested"; then profile+=(--nested); fi
  if "$native_debug"; then profile+=(--kernel-debug); fi
  if "$perf"; then profile+=(--perf); fi
  python3 m2/build.py "$build" "$inputs/deps/usr" "$inputs/code.fd" "$inputs/vars.fd" \
    --windows --memory-mib 4096 --vcpus 4 --host-parallel "${profile[@]}"
  if "$native_debug"; then
    printf 'Syle 调试器在内核入口停住后，可在此终端输入 help 或 continue。\n'
  fi
fi

if "$persist"; then
  printf '持久模式，磁盘改动会保存在 %s\n' "$disk"
else
  printf '临时快照模式，本次磁盘改动会在退出时丢弃。\n'
fi
printf '看到 M2 菜单后按 %s，看到 M2 ready 后按 s。图形窗口用 Ctrl+Alt+G 释放键鼠。\n' "$create_key"
taskset -c 2,4,5,8 python3 m2/run.py "$build" "$run_dir" \
  --seed efi/build/m2-run-v1/esp/syle/disk.img \
  --disk "$disk" --disk-format qcow2 "${disk_options[@]}" \
  "${debug_options[@]}" --vars /usr/share/edk2/x64/OVMF_VARS.4m.fd --display gtk
