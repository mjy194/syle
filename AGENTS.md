# Syle Architecture & Agent Guidelines

This document separates **long-term architectural invariants** (Sections 1–3) from **version-scoped verification gates and evidence boundaries** (Section 4). Never state planned migration targets as facts already satisfied by the current tree.

## 1. Long-Term Ownership Model

The hierarchy is an ownership model, not a directory-move plan:

```text
boot (efi/)
└── hvos
    ├── user (ring 3 management)
    └── krnl (ring 0)
        ├── control_gate
        ├── hv_host_* (kernel host runtime & platform glue)
        ├── VMM
        │   └── Machine (hvpp/mach/)
        ├── VM (hvpp/vm/)
        ├── HV (hvpp/hv/)
        └── host_base
```

- **Kernel Host Glue (`krnl/hv_host_*.cpp`, `krnl/hv_host_runtime.hpp`)**: Owns kernel-side platform injection (`host_ops`), PMM/guest page span pools, host SMP AP workers, physical VT-d/PCI lifecycle, and the sole `vmx::backend` wiring points (`hv_host_mach.cpp`, `hv_host_nested.cpp`).
- **VMM (`hvpp/vmm.hpp`, `hvpp/vmm.cpp`, `hvpp/vmm_memory.cpp`, `hvpp/vmm/`)**: Sole owner of VM power and externally observable lifecycle state. Serializes `CREATE/START/STEP/STOP/DESTROY/REAP`, selects profiles, and arbitrates host resources (`memmgr`, `devmgr`).
- **Machine (`hvpp/mach/`)**: Pure UEFI machine assembly/teardown facade under VMM (`mach.{hpp,cpp}`, `umach.{hpp,cpp}` only). Delegates host operations through narrow bridge callbacks; internal phase/receipts are not a second guest power or management state machine.
- **VM (`hvpp/vm/`)**: Pure guest execution domain (vCPUs, guest memory view, clock, IRQ fabric, bus, virtual devices, nested policy orchestration). Schedules rounds within VMM admission and owns exit routing; does not own public VM lifecycle transitions or host physical resources.
- **HV (`hvpp/hv/`)**: Hardware root executor (`hv`, `hvmem`, `hvcpu`, `hvdev`, `hv_types.hpp`). Owns native CPU sessions, VMCS/VMCB, second-stage translation, architectural entry/exit, and cache/TLB maintenance; does not select device or guest policies.

### Ownership & Contract Boundaries for Hardware-Backed PCI Passthrough

- **Kernel & HV physical ownership (`krnl/hv_host_pci_vtd.cpp`, `hvpp/hv/hvdev.{hpp,cpp}`, `hvpp/hv/native/pci_pt_hw.{h,cpp}`)**: Owns physical device probe (where BARs are saved/restored locally only during sizing probe), VT-d domain bind/unbind, DMA pinning/IOTLB invalidation, physical MSI-X table management in `krnl`, and device-lifecycle config snapshot/restore covering **PCI Command register, managed MSI fields (`msi_addr_lo`/`msi_addr_hi`/`msi_data`/`msi_mask`/`msi_ctl`), MSI-X control (`msix_ctl`), and `PMCSR`**. On error rollback or device revoke, the physical owner restores those saved fields in reverse order.
- **VMM admission (`hvpp/vmm/devmgr.{hpp,cpp}`)**: Pure policy classifying inventoried devices, reserving host-owned functions, and assigning guest slots.
- **VM mapping policy (`hvpp/vm/devices/pci_pt_mapping.{h,cpp}`)**: Pure host-to-guest BAR range allocation, overlap validation, and MSI-X table-hole split calculation.
- **VM device model (`hvpp/vm/devices/pt_device.{hpp,cpp}`)**: Pure guest-visible BAR decode, config virtualization, and MSI-X table-hole shadow state (`guest_msix[]`). Pure VM device models **MUST NEVER** hold or dereference host MMIO virtual addresses or physical I/O ports directly; normal BAR MMIO accesses must cross explicit injected host callbacks (`pt_host_cfg_ops::bar_mmio_rw`) with width/bounds checks, while MSI-X table-hole traps are handled in guest shadow state with optional `sync_irqs` notification.

## 2. Strict Unidirectional Dependency Rules

```text
krnl/hv_host_* ──▶ hvpp/mach/ ──▶ hvpp/vmm ──▶ hvpp/vm/ ──▶ hvpp/hv/ ──▶ include/syle/host_*.h
                                      │                        ▲
                                      └────────────────────────┘
```

### Hard Prohibitions
1. **No `hvpp/hv/` reverse dependencies**: `hvpp/hv/` MUST NEVER `#include` headers from `hvpp/vm/`, `hvpp/vmm/`, `hvpp/mach/`, `krnl/`, or legacy `../../../hv/`.
2. **Retired legacy paths forbidden**: `hvpp/hv/abi/`, `hvpp/hv/host/`, `hvpp/hv/hvcpu.cpp`, `hv/runtime`, `hv/experiments`, and `hv/core` are retired and MUST NOT exist or be referenced in production code (enforced by `hv/tests/arch_closure.sh`).
3. **No `hvpp/mach/` kernel or backend internals**: `hvpp/mach/` MUST contain only `mach.{hpp,cpp}` and `umach.{hpp,cpp}` with zero direct or transitive dependency on `krnl/` or `hv/(vmx|svm)/*`.
4. **No `hvpp/vm/` or `hvpp/vmm/` backend internals or `krnl/`**: `hvpp/vm/` and `hvpp/vmm/` MUST NEVER `#include` `hv/(vmx|svm|host|native)/*` or `krnl/`. Only `krnl/hv_host_mach.cpp` and `krnl/hv_host_nested.cpp` may wire `hv/vmx/vmx_backend.hpp`. Do not bypass rules by renaming files or adding forwarding headers.
5. **No `VM` → `VMM` back-references**: `vm`, `vcpu`, `vmem`, `vclock`, `virq`, `bus`, and `vdev` MUST NEVER hold references to `vmm` or global singletons; upward communication uses narrow callbacks (`irq_sink`, injected host callbacks).
6. **Zero guest OS macros in production `hvpp/`**: Production `hvpp/` source files must remain guest-OS agnostic (`SYLE_WINDOWS_GUEST`, `SYLE_LINUX_GUEST`, `SYLE_M2_WINDOWS`, `SYLE_M2_LINUX` are forbidden in source). Note that as of `8656aa87`, Windows CMake builds still inject `SYLE_WINDOWS_GUEST` via `syle_machine` (`cmake/uefi_runtime.cmake:88–96`) into `syle_hv` (`hv/CMakeLists.txt:2–4`); distinguish source-level `#include`/macro absence from build-command injection, and inspect actual per-configuration compile commands (not `-MM` alone) if eliminating build-command injection is added as a milestone target.
7. **Scoped Exemptions**: `hvpp/docs/`, `README.md`, and legacy test fixtures under `krnl/tests/`, `hvpp/tests/`, `tests/` remain outside production include-closure rules unless explicitly retired by a milestone. Two experimental Make targets (`linux-first-exit-recovery`, `managed-guest`) remain explicitly exempted.

## 3. Freestanding C++20 & Resource Lifecycle Invariants

- **Freestanding flags**: Kernel-linked C++20 targets compile with `-std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only`.
- **Zero heap & `.bss` discipline**: No dynamic allocation in runtime paths; static pools stay zero-initialized in `.bss` (`constinit`); zero `.init_array`/`.fini_array`/`.ctors`/`.dtors` entries and zero C++ runtime helpers (`__cxa_*`, `_Unwind_*`).
- **Fail-closed, `held` vs `ready`, & Quarantine**:
  - Hardware teardown (`VMCLEAR`, `INVEPT`, `VMXOFF`, DMA detach, block close) can fail and MUST NOT be hidden in destructors. Use explicit `close()` / `try_close()` retaining ownership on failure; destructors fail-stop (`__builtin_trap()`) if active resources were not drained.
  - Separate slot acquisition (`held`) from activation (`ready`). Mid-initialization failure rolls back in reverse order; if rollback fails, keep `held = true` for retry and refuse re-acquisition until released.
- **Phased Teardown Boundaries (`krnl/hv_host_mach.cpp`)**:
  - Enforce strict phase order: (1) PCI/DMA quiesce & revoke → (2) per-core `drain_nested_l2` / `clear_vcpu_l2_vmcs` / `destroy_cpu` (stop immediately on failure) → (3) Phase 3 independent & dependent cleanup: non-owning `bus::try_close_all()`, `host_block_close()`, guest RAM `vmem` unmap/close (note `bus`/block failure marks teardown failed without blocking independent RAM/Stage-2 cleanup, while dependent Stage-2 `hvmem` close/release requires `vmem` closed/unmapped, and RAM grant `try_free` + `reap` requires `!hvmem_held && !hvmem_ready`), plus `krnl_nested_release_all_l2_vmcs()` backing release (retaining failed records for retry without implying L2 is still running).
- **Out-of-Order Retry-Safe Slot Reuse**:
  - Fixed-capacity backing pools whose free path may transiently refuse (e.g., `pmm_free_page`, quarantined `memmgr` grants) MUST NOT rely on tail-only cursor rewind. Track active/quarantined spans explicitly so out-of-order freeing and subsequent `reap()` guarantee full slot capacity is reusable on the next `CREATE` (not merely `retained == 0`).
- **Two-Phase I/O Transactions**:
  - Production I/O paths (`hvpp/vm/vcpu/vcpu.cpp`, `hvpp/vm/bus.{hpp,cpp}`, `hvpp/vm/devices/dev_ops.hpp`, `hvpp/vm/devices/fw_devs.cpp`, `krnl/hv_host_devs.cpp`) enforce three-state `io_status` (`ok`, `rejected`, `fault`) with fail-closed legacy `bool` -> `fault`: live UART (`kKernelUartOps`) uses `pio_stage`/`pio_commit` (`stage -> _hw->set_regs -> publish`); `virtio_blk`/`pci_cfg`/`fw_cfg`/`display` and `fw_devs.cpp` use `pio_tx`/`mmio_tx`; initial `_hw->set_regs` failures on string PIO (`count != 0` and `count == 0`) and zero-count MMIO (`REP STOS`/`MOVS`) latch `mark_faulted()`; `MOVS` pre-validates destination GVA via `prepare_write_gva`.
- **Refactoring Discipline**:
  - Document the verified file ownership/retirement table in `hvpp/docs/` before moving code.
  - For lifecycle/rollback changes, self-audit the entire `fail -> quarantine -> out-of-order retry -> full-capacity re-create` chain and add a focused ASan/UBSan fault-injection test before review.
  - Land changes at clean milestones rather than accumulating 30+ chained incremental patches; validate handoffs against the remote baseline's derived tree hash.

## 4. Verification Evidence Boundaries (Snapshot: `hv_refactor` post-M2)

Always report the three evidence tiers separately and never overclaim untested tiers:

1. **Structural & Freestanding Evidence** (applies to `hvpp/` and `krnl/hv_host_*.cpp`; excludes `hvpp/docs/`):
   - `git diff --check`
   - `sh hv/tests/arch_closure.sh` (retired-path ban including 25 M1-retired dead VM files, upward-include ban in `hvpp/hv/`, transitive `-MM` reverse-dep ban on `mach/{mach,umach}.cpp`, 4 non-VMX `krnl/hv_host_*.cpp` TUs, all **27 VM production TUs** from `hvpp/CMakeLists.txt`, and all **19 frozen VM headers** with `hv/{vmx,svm,native}/`, `hvpp/vmm`, `hvpp/mach/`, and `krnl/` banned; separate upper-layer forward-compile checks on `krnl/hv_host_runtime.hpp`, frozen C11/C++20 VM headers, and `krnl/host-tests/pit0.c`; plus freestanding `-O2` compile across all **27 VM production TUs** and core `hv`/`vmm`/`support`/`mach` TUs with zero static constructors/runtime helpers).
   - `-DSYLE_KERNEL` compile at `-O1` and `-O2` + `ld -r` across kernel-linked TUs.
2. **Software Test Evidence** (Host + remote CMake/GNU-EFI/QEMU):
   - Local host suites: `sh hv/tests/hv_core_design.sh`, `sh hv/tests/vm_io_contracts.sh` (`dev_bus`, `pio_retire`, `vcpu_io_normal`, `vm_pio_devices`), and `sh krnl/tests/pci_pt.sh`. Dedicated M2 boundary and fault cases are separate from this ordinary suite, are not shipped in this candidate, and remain unverified.
   - Remote CI / Dot full gates:
     - **CMake/GNU-EFI**: all 4 public presets in `CMakePresets.json` (`linux-default`, `linux-nested`, `windows-4vcpu-nested`, `runtime-smp-nested`) plus explicit `-D` non-preset builds covering true Runtime OFF + M2 OFF (`-DSYLE_UEFI_RUNTIME=OFF -DSYLE_M2=OFF`), `-DSYLE_UEFI_RUNTIME=ON -DKERNEL_DEBUG=ON -DNESTED=ON`, and `-DSYLE_UEFI_RUNTIME=ON -DWINDOWS=OFF -DHOST_PARALLEL=ON` (GNU-EFI `EFI_PREFIX`/`EFI_INC`/`EFI_LIB` required; `SYLE_UEFI_RUNTIME=ON` profiles also require matching OVMF inputs).
     - **Make**: the frozen build matrix consists of `all`, `smoke`, `faults` and `ring3`. The ordinary build covers `all`, `smoke` and Ring3-0; it is not evidence for the dedicated fault images or the other Ring3 variant kernels. Experimental targets `linux-first-exit-recovery` and `managed-guest` remain explicitly exempted.
     - **Host contracts & ASan/UBSan**: `sh krnl/tests/linux_host_contracts.sh` (aggregates `hv/tests/arch_closure.sh`, `hv/tests/hv_core_design.sh`, `hv/tests/vm_io_contracts.sh`, 19 `krnl/tests/*.sh` including `pci_pt.sh` and `pit0.sh` / `krnl/host-tests/pit0.c`, 2 C-ABI model tests, 4 `user/mgmt/tests/*.sh`, and `guest/linux-baseline/test.sh`), plus ordinary `hvpp/tests/` unit suites and active standalone scripts under `tests/virtio_ro/` (e.g., `bounded_span.sh`; obsolete `tests/virtio_ro/run.sh` was retired in M1, and legacy `krnl/tests/firmware_boot_debug.c` and `krnl/tests/firmware_windows_ps2.c` remain outside active hard gates).
     - **QEMU**: TCG/OVMF hard gates are `smoke` (via `efi/tests/smoke.sh`, expects QEMU exit 33 + boot markers) and `Ring3-0` (first case of `efi/tests/ring3.sh`, `ring3-0` expecting QEMU exit 33; `ring3-1..4` in full `efi/tests/ring3.sh` are optional on-demand checks, not frozen hard gates).
   - **Untested Host Software Checks**: **LSan** is not yet verified (default host scripts run with `ASAN_OPTIONS=detect_leaks=0`).
3. **Real Hardware Evidence (Currently Unverified)**:
   - Physical Intel VT-x, Nested L2 VMX, real VT-d DMA/IOTLB, physical PCI passthrough MSI/MSI-X, and AMD SVM (currently `hv_status::unsupported`) remain unverified until executed on physical hardware.
