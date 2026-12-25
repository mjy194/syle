# Kernel AP ownership

| Previous implementation | Replacement | Scope |
| --- | --- | --- |
| `krnl/cpu/host_ap.c`, `host_ap_native.h`, test copy `host_smp_start_impl.cpp` | `krnl/cpu/ap.cpp` | One BSP-owned AP group, trampoline publication, INIT/SIPI, online and fault state |
| `krnl/cpu/host_smp_boot.c` | `krnl/cpu/cpu.cpp` | APIC registers, TSC/PIT delay, control registers and halt |
| `krnl/cpu/host_smp_topology.c` | `krnl/cpu/cpu_topology.cpp` | Boot-map reads and ACPI topology discovery |
| `krnl/cpu/smp_cpu.cpp`, `smp_entry.S` | Retained | Descriptor tables, fault and IPI entry, trampoline encoding |

The kernel registers each AP once. A failed start retains its stack and context because the AP may still run. The HV worker owns VMX readiness and its mailbox. Host tests substitute hardware operations at link time and exercise the kernel AP implementation.

The N18 and N19 diagnostics move mailbox assertions from `krnl/cpu/smp.c` to `krnl/tests/smp_probe.cpp` and use the production CPU service for AP startup. VMX and nested diagnostics retain the older probe and boot helpers.
