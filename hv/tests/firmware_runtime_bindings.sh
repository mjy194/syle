#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

CXX_FLAGS="-std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only -Wall -Wextra -Werror -I$root/krnl -I$root/include -DFOS_MAX_FRAMES=8u -DSYLE_FIRMWARE_CODE_ROM -DSYLE_FIRMWARE_PAUSE -DSYLE_FIRMWARE_HALT -DSYLE_FIRMWARE_CONSOLE -DSYLE_FIRMWARE_DISK -DSYLE_FIRMWARE_PERSISTENT -DSYLE_FIRMWARE_MANAGED -DSYLE_FIRMWARE_GRAPHICS -DSYLE_FIRMWARE_PROBE -DLRTC_FIRMWARE_COLD_BOOT -DSYLE_CACHE_KVM_FIXTURE -DSYLE_FIRMWARE_IRQ_FIXTURE"

check_obj() {
  name="$1"
  obj="$tmp/${name}.o"
  shift
  ${CXX:-g++} $CXX_FLAGS "$@" -c "$root/hv/runtime/firmware_runtime.cpp" -o "$obj"
  if readelf -S "$obj" | grep -qE "init_array|fini_array"; then
    echo "FAIL: $name emitted .init_array/.fini_array" >&2
    exit 1
  fi
  if nm -u "$obj" | grep -qE "udivti3|divti3"; then
    echo "FAIL: $name imported 128-bit division helper" >&2
    exit 1
  fi
  if nm -g --defined-only "$obj" | grep -q " _Z"; then
    echo "FAIL: $name exported C++-mangled symbol" >&2
    exit 1
  fi
  if nm -u "$obj" | awk '{print $2}' | grep -E "^_Z" | grep -qvE "^_ZNK?4syle(3vmx13mtrr_snapshot|4mach20firmware_mem_binding|13close_vmm_cpu)"; then
    echo "FAIL: $name imported unexpected C++-mangled symbol" >&2
    nm -u "$obj" | awk '{print $2}' | grep -E "^_Z" >&2
    exit 1
  fi
  if nm -u "$obj" | awk '{print $2}' | grep -qE "^vmx_memory_"; then
    echo "FAIL: $name still imports legacy C vmx_memory_* symbol" >&2
    exit 1
  fi
  if nm -u "$obj" | awk '{print $2}' | grep -qE "^(fwm_cpp_(synchronize|can_enter)|syle_vm_close_cpu)$"; then
    echo "FAIL: $name still imports legacy C fwm_cpp_* shim" >&2
    exit 1
  fi
  if ! nm -u "$obj" | awk '{print $2}' | grep -qx "fpid_read"; then
    echo "FAIL: $name missing fpid_read import (AP platform_id MSR binding unreachable)" >&2
    exit 1
  fi
}

check_obj linux_smp_nested -DSYLE_GUEST_SMP -DSYLE_GUEST_VCPU_COUNT=4 -DSYLE_NESTED_VMX -DSYLE_HOST_PARALLEL -DSYLE_FAST_REFERENCE
check_obj win_smp_traces -DSYLE_WINDOWS_GUEST -DSYLE_WINDOWS_RAM_4G -DSYLE_GUEST_SMP -DSYLE_GUEST_VCPU_COUNT=4 -DSYLE_NESTED_VMX -DSYLE_HOST_PARALLEL -DSYLE_FAST_REFERENCE -DSYLE_TRACE_DISPLAY -DSYLE_TRACE_E1_CR8 -DSYLE_TRACE_WINDOWS_IPI -DSYLE_TRACE_L1_LATENCY -DSYLE_TRACE_L2_CLOCK -DSYLE_NESTED_VMX_TIMER

python3 - "$root" << 'EOF'
import re, sys

root = sys.argv[1]
checks = [
    ("hv/runtime/host_bridge.hpp", "static bool bind_vcpu_architecture(", [
        "backend.vmcs=", "backend.identity=", "backend.fixed=", "backend.controls="
    ]),
    ("hv/runtime/platform_irq.hpp", "static struct syle_bus_bsp_piix firmware_piix(", [
        "_ret.commit=", "_ret.trace=", "_ret.number=", "_ret.diagnose="
    ]),
    ("hv/runtime/smp_runtime.hpp", "static bool ap_start_reset(", [
        "reset.program_reset=", "reset.mode_commit=", "reset.restore_failed="
    ]),
    ("hv/runtime/smp_runtime.hpp", "extern \"C\" bool firmware_ap_msr_exit(", [
        "binding.extended_access=", "binding.microcode=", "binding.platform_id=", "binding.write_efer="
    ]),
]

for rel, fn, required in checks:
    text = open(f"{root}/{rel}", encoding="utf-8").read()
    pos = text.find(fn)
    assert pos != -1, f"missing {fn} in {rel}"
    end = text.find("\n}", pos)
    assert end != -1, f"unterminated {fn} in {rel}"
    body = text[pos:end]
    for tok in required:
        assert tok in body, f"missing required binding '{tok}' in {rel}:{fn}"
EOF

echo "Firmware runtime bindings: freestanding C++20, bidirectional C ABI, production bindings PASS"
