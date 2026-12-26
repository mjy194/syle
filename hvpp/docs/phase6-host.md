# Phase 6 host ownership

Call sites checked against `bb7b3e8a` before the split. The table describes the
intended migration. It does not establish hardware validation.

| State | Baseline owner | Target owner and users |
| --- | --- | --- |
| TSC frequency and origin | Primary `g_rt` | `host_runtime g_host` in `krnl/hv_host_smp.cpp` supplies host time and the machine clock configuration. |
| Discovered and online CPU counts, APIC IDs, BSP APIC, topology flags | Primary `g_rt` | `g_host` is populated by `start_host_smp`. CPU lookup, kicks and physical PCI interrupt routing use this host topology. |
| AP handles, resident arguments, VMX readiness and round calls | Primary `g_rt` | `g_host.aps` and `g_host.host_ap_count` refer to the physical workers across guest switches. Worker allocation and retirement stay in `krnl/cpu/`. |
| Coordination lock, stop flag, poll time | Fields on each runtime, accessed via the primary in SMP | The selected `umach_kernel_runtime` coordinates its own round and device polling. |
| Manager, UART, firmware, pending PIO and counters | Primary in the SMP round | `runtime()` selects the guest on the executing CPU. UART output stays available to that guest's console receive callback. |
| PCI passthrough and physical I/O bindings | Primary `g_rt` | Remain on the primary. Only the physical APIC references in `krnl/hv_host_pci_vtd.cpp` move to `g_host`. |

`krnl/hv_host_runtime.hpp` declares both lifetimes. Host CPU lookup must work
before guest selection and use the physical CPU capacity including the BSP.
The single-machine build keeps `runtime()` bound to `g_rt`. `SYLE_MULTI_VM`
selects two slots. `SYLE_VM_POOL` enables `SYLE_MULTI_VM` via the guest control
header and selects three slots.
