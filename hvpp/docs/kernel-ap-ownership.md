# Kernel AP ownership

| Previous implementation | Replacement | Scope |
| --- | --- | --- |
| `krnl/cpu/host_ap.c`, `host_ap_native.h`, test copy `host_smp_start_impl.cpp` | `krnl/cpu/ap.cpp` | One BSP-owned AP group, trampoline publication, INIT/SIPI, online and fault state |
| `krnl/cpu/host_smp_boot.c` | `krnl/cpu/cpu.cpp` | APIC registers, TSC/PIT delay, control registers and halt |
| `krnl/cpu/host_smp_topology.c` | `krnl/cpu/topology.cpp` | Boot-map reads and ACPI topology discovery |
| `krnl/cpu/smp_cpu.cpp`, `smp_entry.S` | `krnl/cpu/bootstrap.cpp`, `krnl/cpu/entry.S` | Descriptor tables, fault and IPI entry, trampoline encoding |

The kernel registers each AP once. A failed start retains its stack and context because the AP may still run. The [CPU service](../../krnl/cpu/workers.cpp) owns each mailbox and its retirement receipts. [Host Glue](../../krnl/hv_host_smp.cpp) retains VMX readiness, the round ticket and resident arguments. Host tests substitute hardware operations at link time and exercise the kernel AP implementation.

For AP-initiated INVEPT the BSP cooperates during an AP join. Its boot-registered handler checks the local session and consumes the EPTP by value. All active CPUs must acknowledge the broadcast. A busy or unavailable BSP causes the operation to fail. The ordinary callback interface still rejects a remote BSP target.

The N18 and N19 diagnostics move mailbox assertions from `krnl/cpu/smp.c` to `krnl/tests/smp_probe.cpp` and use the production CPU service for AP startup. VMX and nested diagnostics retain the older probe and boot helpers.
