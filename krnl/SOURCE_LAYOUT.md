# Kernel source ownership and directory migration map

This table records the current ownership target before moving sources. It is a
layout/ownership map, not a claim that every listed migration is complete.

| Current source family | Target directory | Responsibility | Exclusions / notes |
| --- | --- | --- | --- |
| `memory.cpp`, `memory.h`, `include/krnl/mem.hpp` implementation | `mem/` | PMM and physical-page atomics | No VMX, EPT, guest, or page-role policy |
| `paging.cpp`, `paging.h`, `page.cpp` | `paging/` | Direct map, page tables, MMIO and page protection | CPU/AP lifecycle remains in `cpu/` |
| APIC, topology, AP bootstrap, SMP dispatch, CPU-local records | `cpu/` | Physical CPU and SMP mechanisms | [AP bootstrap ABI](../include/krnl/smp_cpu.h) and `entry.S` trampoline. Historical shootdown and VMX probes live in [experiments/smp](../experiments/smp/). |
| console, logging, debug, host context and input primitives | `io/` | Kernel I/O and execution-context services | Device implementation belongs in `devices/` |
| PCI, VT-d, block, ATA, xHCI, pointer and i8042 implementations | `devices/` | Kernel physical device drivers and policy | No guest device model |
| kernel entry, runtime/boot validation, boot handoff and user ELF boot staging | `boot/` | Kernel startup and handoff | Guest runtime policy belongs to HV/VM layers |
| Ring3 address space, user entry and syscall dispatch | `user/` | User management boundary owned by the kernel | `ring3_entry.S` remains the syscall/iret assembly ABI |
| `tests/`, `host-tests/` | same names | Targeted kernel and host-model tests | Test fixtures may retain legacy contracts only when explicitly marked |
| current `hv_host_*.cpp` adapter cluster | pending kmod integration mapping | Binds kernel services to the HV kmod implementation | Retain in place until the kmod entry/service ABI migration is defined; do not misclassify as a kernel primitive |

Move order: establish directory ownership, relocate leaf kernel primitives,
update internal includes/build source lists, then migrate the HV kmod adapter
as a separate boundary change. Preserve dependency direction: `hvpp` must not
include kernel-private implementation headers; kernel services are exposed by
public `include/krnl/*.hpp` contracts.

## Current C++ implementation migration note

`paging/paging.cpp` now contains the kernel paging implementation, including
the SMP trampoline/LAPIC page preparation primitive used through
`krnl::page::svc`. `cpu/ap.cpp` manages the AP group and startup sequence.
`cpu/cpu.cpp` owns APIC and timing primitives. `cpu/topology.cpp` reads
firmware tables and `cpu/bootstrap.cpp` installs per-CPU state.
The low-mode/long-mode AP trampoline and interrupt entry remain assembly ABI.
Some `extern "C"` declarations remain for assembly and compatibility tests;
they do not imply that the implementation translation unit is C. Host tests
exercise the production AP sequence with substituted hardware operations.
