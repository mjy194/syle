# Syle Architecture & Agent Guidelines

This document defines the mandatory architectural boundaries, dependency rules, and engineering invariants for Syle's bare-metal x86-64 hypervisor (`hvpp/` and legacy `hv/`).

## 1. Bare-Metal System and Ownership

The hierarchy is an ownership model, not a directory-move plan:

```text
boot (efi/)
└── hvos
    ├── user (ring 3 management)
    └── krnl (ring 0)
        ├── control_gate
        ├── VMM
        │   └── Machine
        ├── VM
        ├── HV
        └── host_base
```

EFI boots the host system; it is not the guest UEFI boot implementation.
Public Machine clients include `hvpp/mach/umach.hpp`. The legacy boot composition
uses private platform and control ABIs under `hv/`; neither ABI belongs in the
public Machine header. The fixed VM root and AP/nested backing live in
`hvpp/mach/umach_runtime.cpp`. The remaining profile-shaped memory and device
banks are compiled alongside the C build-profile descriptor. Do not duplicate
these banks in C++, import their guest-specific layout decisions into a VM
router, or publish a second VM lifecycle owner.

The user management client crosses a narrow `control_gate` for validated
management requests. `host_base` provides the kernel's physical memory, CPU,
interrupt, device and IOMMU services without owning a guest lifecycle.

| Role | Directory | Ownership & Responsibilities |
| :--- | :--- | :--- |
| **VMM** | `hvpp/vmm.{hpp,cpp}`, `hvpp/vmm_*.cpp` | Sole owner of VM power and externally observable lifecycle state. Serializes `CREATE/START/STEP/STOP/DESTROY/REAP`, selects profiles and arbitrates host resources. |
| **Machine** | `hvpp/mach/` (`syle::mach::umach`), under VMM | Assembles and tears down a UEFI machine from its explicit profile, including fw_cfg and backing adapters. Reports operation readiness and failure to VMM; internal phase/receipts are not a second guest power or management state machine. |
| **VM** | `hvpp/vm/` | Owns guest execution state, vCPUs, guest memory, clock and devices. Schedules its own execution rounds within VMM admission; owns exit routing and two-phase instruction retirement, not public lifecycle transitions. |
| **HV** | `hvpp/hv/` | Hardware root executor. Owns native CPU sessions, VMCS/VMCB, second-stage translation, architectural entry/exit and cache/TLB maintenance; does not select device or guest policies. |
| **Compat** | `hvpp/compat/` | Temporary C ABI bridge for legacy clients. It does not own a lifecycle or host resources. |

### PCIe passthrough responsibilities

- **Kernel physical ownership (`krnl`, `host_base`)**: enumerates and owns physical device assignments and host IRQs; owns VT-d domains, DMA pinning, isolation and teardown. Expose narrowly scoped host services.
- **VMM admission (`hvpp/vmm/devmgr.{hpp,cpp}`, thin C11/C++ ABI decl in `hvpp/pci_pt_policy.h`)**: classifies inventoried devices, reserves host-owned functions and defines guest slot and discovery priority. Admission is pure policy; the adapter still checks host DMA support and probes the device before committing a slot.
- **VM guest mapping (`hvpp/vm/devices/`)**: owns the host-to-guest BAR range, overlap, guest decode and trap policy, MSI-X mapping holes and host command intent. These decisions are pure data/operations; use an explicit platform aperture validator, not a legacy global or physical I/O.
- **HV execution (`hvpp/hv/` with legacy adapters in `hv/`)**: performs the trapped runtime access and second-stage mapping operations under VM policy and kernel authority. It does not decide physical ownership or guest address policy.

## 2. Strict Unidirectional Dependency Rules

All new and refactored code in `hvpp/` MUST obey the following directed acyclic dependency graph:

```text
hvpp/compat/  ──▶  hvpp/vmm (Machine) ──▶  hvpp/vm/  ──▶  hvpp/hv/  ──▶  include/syle/host_*.h
                      │                              ▲
                      └──────────────────────────────┘
```

### Hard Prohibitions (CI / Review Red Lines)
1. **No `hvpp/hv/` → `hvpp/vm/` reverse dependencies**:
   - `hvpp/hv/` MUST NEVER `#include` any header from `hvpp/vm/`.
   - Shared x86 architectural ABI types (`lvs_state`, `cpu_register`, `cpu_control_state`, `guest_pmu`) belong in `hvpp/hv/abi/arch_state.h`, not in `hvpp/vm/`.
2. **No `compat/` leakage**:
   - No file outside `hvpp/compat/` (excluding legacy host tests) may `#include "compat/..."` or call `syle::management()`.
3. **No `VM` → `VMM` back-references**:
   - `vm`, `vcpu`, `vmem`, `vclock`, and `vdev` MUST NEVER hold references to `vmm` or global singletons. Devices communicate upward strictly through narrow callbacks (`irq_sink`).
4. **Zero guest OS macros in production `hvpp/`**:
   - All production source and headers in `hvpp/` must be guest-OS agnostic, including `mach/` and `compat/`. Do not compile against `SYLE_WINDOWS_GUEST`, `SYLE_M2_WINDOWS` or equivalent OS selectors. Pass explicit machine and device configuration from the composition boundary; host-platform and capability switches are distinct from guest identity.
5. **No legacy `hv/vcpu/` or `hv/devices/` resurrection**:
   - `hv/vcpu/` and `hv/devices/` have been emptied and retired. All logical vCPU code belongs in `hvpp/vm/vcpu/`, hardware VMCS/TPR resources in `hvpp/hv/`, and pure virtual devices in `hvpp/vm/devices/`.
6. **Single UEFI Boot Boundary (No OS-Specific Direct Kernel Bootloaders in `hvpp/mach/`)**:
   - `hvpp/mach/` owns standard UEFI firmware boot & platform memory/RAM assembly (`umach`, private `mach_mem`, and RAM backing adapters) only. VM runtime stays in `hvpp/vm/`; host execution services stay in `hvpp/hv/`.
   - All Guest OSes (Windows via `bootmgfw.efi`, Linux via `grubx64.efi`/`systemd-boot`, etc.) boot uniformly through UEFI firmware; do not reintroduce OS-specific direct kernel boot adapters into `hvpp/` or production `M2.cmake`.

## 3. Freestanding C++20 Engineering Invariants

- **Compiler flags**: All kernel-linked C++20 targets must compile with `-std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only`.
- **Zero heap & `.bss` discipline**: Never allocate dynamically in runtime paths. Large static object pools must stay zero-initialized in `.bss` (`constinit`); never introduce non-trivial global constructors or `.init_array` entries.
- **Fail-closed & Quarantine**:
  - Hardware teardown (`VMCLEAR`, `INVEPT`, `VMXOFF`, DMA detach, block close) can fail and MUST NOT be hidden inside destructors. Use explicit `close()` / `try_close()` that retains ownership on failure; destructors must fail-stop (`__builtin_trap()`) if active resources were not properly drained or retired.
  - Use `syle::detail::tx_guard` / `retire_pio_byte` for two-phase `stage -> hardware commit -> publish` transactions so failed hardware writes latch sticky failure and forbid replay.
- **Code comments**: Keep public interface comments concise and in English, documenting preconditions, ownership, and failure-retention contracts.

## 4. Verification Before Submitting Changes

1. **Static dependency audit** (must report `0` violations for `hv -> vm`, `compat` leakage and guest OS macros):
   ```sh
   python3 -c '
   import os, re
   for dp, _, fns in os.walk("hvpp"):
       for fn in fns:
           if not fn.endswith((".h",".hpp",".c",".cpp",".inc",".S")): continue
           rel = os.path.relpath(os.path.join(dp, fn), "hvpp")
           if rel.startswith(("tests/","docs/")): continue
           for i, l in enumerate(open(os.path.join(dp, fn)), 1):
               assert not re.search(r"\bSYLE_(WINDOWS_GUEST|LINUX_GUEST|M2_WINDOWS|M2_LINUX)\b", l), f"GUEST OS MACRO: {rel}:{i}"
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
