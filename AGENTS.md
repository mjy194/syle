# Syle Architecture & Agent Guidelines

This document defines the mandatory architectural boundaries, dependency rules, and engineering invariants for Syle's bare-metal x86-64 hypervisor (`hvpp/` and legacy `hv/`).

## 1. Core Three-Tier Object Model

The virtualization subsystem is organized around three strictly separated roles:

| Role | Directory | Ownership & Responsibilities |
| :--- | :--- | :--- |
| **`VMM`** | `hvpp/vmm.{hpp,cpp}`, `hvpp/vmm_*.cpp`, `hvpp/boot/` | Management root & machine assembly. Owns `hv` and `vm` lifetimes, serializes external control operations (`CREATE/START/STEP/STOP/DESTROY/REAP`), selects machine profiles, and arbitrates shared physical peripherals. |
| **`VM`** | `hvpp/vm/` (`vm.*`, `vclock.*`, `vcpu/`, `vmem/`, `devices/`) | Logical virtual machine. Composes `vcpu`, `vmem`, `vclock`, and `vm_devices::vdev`. Handles `vm_exit` routing, two-phase instruction retirement (`pio_retire.hpp`), and deterministic teardown. |
| **`HV`** | `hvpp/hv/` (`hv.*`, `hvcpu.*`, `hvmem.*`, `ept.*`, `vmx_*`, `arch_state.h`, `tpr_shadow.h`) | Hardware virtualization capability provider. Owns physical CPU VMXON/VMCS sessions, EPT tables, physical page resources, native assembly entry, and cross-CPU cache/TLB maintenance. |
| **`Compat`** | `hvpp/compat/` | Isolated C ABI bridge (`legacy_bridge.*`, `cpu_bridge.cpp`, `memory_bridge.cpp`) for `hv_instance`, `guest_control`, and `syle::management()`. Temporary migration cage to be shrunk and removed. |

## 2. Strict Unidirectional Dependency Rules

All new and refactored code in `hvpp/` MUST obey the following directed acyclic dependency graph:

```text
hvpp/compat/  ──▶  hvpp/vmm  ──▶  hvpp/vm/  ──▶  hvpp/hv/  ──▶  include/syle/host_*.h
                      │                              ▲
                      └──────────────────────────────┘
```

### Hard Prohibitions (CI / Review Red Lines)
1. **No `hvpp/hv/` → `hvpp/vm/` reverse dependencies**:
   - `hvpp/hv/` MUST NEVER `#include` any header from `hvpp/vm/`.
   - Shared x86 architectural ABI types (`lvs_state`, `cpu_register`, `cpu_control_state`, `guest_pmu`) belong in `hvpp/hv/arch_state.h`, not in `hvpp/vm/`.
2. **No `compat/` leakage**:
   - No file outside `hvpp/compat/` (excluding legacy host tests) may `#include "compat/..."` or call `syle::management()`.
3. **No `VM` → `VMM` back-references**:
   - `vm`, `vcpu`, `vmem`, `vclock`, and `vdev` MUST NEVER hold references to `vmm` or global singletons. Devices communicate upward strictly through narrow callbacks (`irq_sink`).
4. **No Guest OS macros in core classes**:
   - Do not add new `#ifdef SYLE_M2_WINDOWS` or OS-specific branches inside `hvpp/hv/` or `hvpp/vm/`. Express platform differences via explicit configuration structs / `vm_profile` assembled in `vmm` / `boot/`.
5. **No legacy `hv/vcpu/` or `hv/devices/` resurrection**:
   - `hv/vcpu/` and `hv/devices/` have been emptied and retired. All logical vCPU code belongs in `hvpp/vm/vcpu/`, hardware VMCS/TPR resources in `hvpp/hv/`, and pure virtual devices in `hvpp/vm/devices/`.
6. **Single UEFI Boot Boundary (No OS-Specific Direct Kernel Bootloaders in `hvpp/boot/`)**:
   - `hvpp/boot/` owns standard UEFI firmware boot & platform memory/RAM assembly (`firmware.cpp`, `firmware_memory.*`, `firmware_memory_layout.hpp`, `firmware_ram_adapter.*`) only.
   - All Guest OSes (Windows via `bootmgfw.efi`, Linux via `grubx64.efi`/`systemd-boot`, etc.) boot uniformly through UEFI firmware; do not reintroduce OS-specific direct kernel boot adapters (`boot/linux.cpp`) into `hvpp/` or production `M2.cmake`.

## 3. Freestanding C++20 Engineering Invariants

- **Compiler flags**: All kernel-linked C++20 targets must compile with `-std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only`.
- **Zero heap & `.bss` discipline**: Never allocate dynamically in runtime paths. Large static object pools must stay zero-initialized in `.bss` (`constinit`); never introduce non-trivial global constructors or `.init_array` entries.
- **Fail-closed & Quarantine**:
  - Hardware teardown (`VMCLEAR`, `INVEPT`, `VMXOFF`, DMA detach, block close) can fail and MUST NOT be hidden inside destructors. Use explicit `close()` / `try_close()` that retains ownership on failure; destructors must fail-stop (`__builtin_trap()`) if active resources were not properly drained or retired.
  - Use `syle::detail::tx_guard` / `retire_pio_byte` for two-phase `stage -> hardware commit -> publish` transactions so failed hardware writes latch sticky failure and forbid replay.
- **Code comments**: Keep public interface comments concise and in English, documenting preconditions, ownership, and failure-retention contracts.

## 4. Verification Before Submitting Changes

1. **Static dependency audit** (must report `0` violations for `hv -> vm` and `compat` leakage):
   ```sh
   python3 -c '
   import os, re
   for dp, _, fns in os.walk("hvpp"):
       for fn in fns:
           if not fn.endswith((".h",".hpp",".c",".cpp")): continue
           rel = os.path.relpath(os.path.join(dp, fn), "hvpp")
           if rel.startswith(("tests/","docs/")): continue
           for i, l in enumerate(open(os.path.join(dp, fn)), 1):
               m = re.match(r"\s*#include\s+\"([^\"]+)\"", l)
               if not m: continue
               inc = m.group(1)
               assert not (rel.startswith("hv/") and "vm/" in inc), f"REVERSE DEP: {rel}:{i} -> {inc}"
               assert not (not rel.startswith("compat/") and "compat/" in inc), f"COMPAT LEAK: {rel}:{i} -> {inc}"
   print("DEPENDENCY_AUDIT_PASS")
   '
   ```
2. **Core host contract tests (ASan + UBSan)**:
   ```sh
   sh hv/tests/instance.sh
   sh hv/tests/vcpu_binding.sh
   sh hv/tests/cpu_state.sh
   sh hv/tests/vclock_vdev.sh
   sh hv/tests/lapic_handoff.sh
   sh hv/tests/tpr_shadow.sh
   sh hv/tests/legacy_isa_access.sh
   sh hv/tests/pit2_owner.sh
   ```
