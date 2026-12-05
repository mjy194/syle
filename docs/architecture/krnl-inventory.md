# krnl 全目录静态清单

覆盖 Git 已跟踪及未忽略文件，包含当前未提交改动。每个文件一行。构建引用只统计显式文件名，宏展开、变量拼接和传递 include 需要结合构建产物核实；零引用不能作为删除依据。职责按路径分组，标记只提供复核线索。

| 文件 | 行数 | 职责线索 | 构建显式引用 | 直接 include 引用数 | M2 同路径覆盖 | 复核线索 |
|---|---:|---|---|---:|---|---|
| [krnl/AD_ENTRY_MERGE.md](../../krnl/AD_ENTRY_MERGE.md) | 71 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/CACHE.md](../../krnl/CACHE.md) | 129 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/DOMAIN_TYPED_MEMORY.md](../../krnl/DOMAIN_TYPED_MEMORY.md) | 248 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/EPT.md](../../krnl/EPT.md) | 72 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/LAPIC.md](../../krnl/LAPIC.md) | 455 | 文档/契约 | 未见显式文件名 | 0 | — | 明确能力缺口 |
| [krnl/MEMORY.md](../../krnl/MEMORY.md) | 123 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/NESTED.md](../../krnl/NESTED.md) | 1515 | 文档/契约 | 未见显式文件名 | 0 | — | 明确能力缺口 |
| [krnl/NESTED_ATOMIC_AD.md](../../krnl/NESTED_ATOMIC_AD.md) | 242 | 文档/契约 | 未见显式文件名 | 0 | — | 明确能力缺口 |
| [krnl/NESTED_ATOMIC_CATALOG.md](../../krnl/NESTED_ATOMIC_CATALOG.md) | 188 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/NESTED_ATOMIC_MAINTENANCE.md](../../krnl/NESTED_ATOMIC_MAINTENANCE.md) | 205 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/NESTED_ATOMIC_RETRACK.md](../../krnl/NESTED_ATOMIC_RETRACK.md) | 109 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/NESTED_ATOMIC_RUNTIME.md](../../krnl/NESTED_ATOMIC_RUNTIME.md) | 186 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/NESTED_DOMAIN.md](../../krnl/NESTED_DOMAIN.md) | 457 | 文档/契约 | 未见显式文件名 | 0 | — | 明确能力缺口 |
| [krnl/NESTED_ROOT_CATALOG.md](../../krnl/NESTED_ROOT_CATALOG.md) | 112 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/README.md](../../krnl/README.md) | 47 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/RING3.md](../../krnl/RING3.md) | 75 | 文档/契约 | 未见显式文件名 | 0 | — | 明确能力缺口 |
| [krnl/SMP.md](../../krnl/SMP.md) | 372 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/TYPED_DIRECTORY.md](../../krnl/TYPED_DIRECTORY.md) | 324 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/TYPED_ROOT_ATOMIC.md](../../krnl/TYPED_ROOT_ATOMIC.md) | 207 | 文档/契约 | 未见显式文件名 | 0 | — | 明确能力缺口 |
| [krnl/TYPED_ROOT_LEASE.md](../../krnl/TYPED_ROOT_LEASE.md) | 509 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/USER_ELF.md](../../krnl/USER_ELF.md) | 46 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/VCPU.md](../../krnl/VCPU.md) | 413 | 文档/契约 | 未见显式文件名 | 0 | — | 明确能力缺口 |
| [krnl/VMEXIT.md](../../krnl/VMEXIT.md) | 59 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/VMX.md](../../krnl/VMX.md) | 110 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/ad_entry_merge.c](../../hv/ad_entry_merge.c) | 33 | ad | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/ad_entry_merge.h](../../hv/ad_entry_merge.h) | 42 | ad | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/ad_updater_gate.c](../../hv/ad_updater_gate.c) | 112 | ad | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/ad_updater_gate.h](../../hv/ad_updater_gate.h) | 61 | ad | 未见显式文件名 | 5 | — | 待语义审查 |
| [krnl/arch/x86_64/exceptions.S](../../krnl/arch/x86_64/exceptions.S) | 2407 | 架构入口 | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk)、[experiments/efi-make/firmware-probe.mk](../../experiments/efi-make/firmware-probe.mk)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile)、[experiments/efi-make/managed-apic-profile.mk](../../experiments/efi-make/managed-apic-profile.mk)、[experiments/efi-make/managed-baseline.mk](../../experiments/efi-make/managed-baseline.mk)、[experiments/efi-make/managed-diagnostic-pf.mk](../../experiments/efi-make/managed-diagnostic-pf.mk)、[experiments/efi-make/managed-ept-probe.mk](../../experiments/efi-make/managed-ept-probe.mk)、[experiments/efi-make/managed-guest.mk](../../experiments/efi-make/managed-guest.mk)、[experiments/efi-make/managed-legacy-pic.mk](../../experiments/efi-make/managed-legacy-pic.mk)、[experiments/efi-make/managed-legacy-progress.mk](../../experiments/efi-make/managed-legacy-progress.mk)、[experiments/efi-make/managed-native-pf.mk](../../experiments/efi-make/managed-native-pf.mk)、[experiments/efi-make/managed-pic04-progress.mk](../../experiments/efi-make/managed-pic04-progress.mk)、[experiments/efi-make/managed-pic04.mk](../../experiments/efi-make/managed-pic04.mk) | 0 | — | 待语义审查 |
| [krnl/arch/x86_64/exceptions.c](../../krnl/arch/x86_64/exceptions.c) | 118 | 架构入口 | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/arch/x86_64/exceptions.h](../../krnl/arch/x86_64/exceptions.h) | 16 | 架构入口 | 未见显式文件名 | 46 | — | 待语义审查 |
| [krnl/arch/x86_64/image.S](../../krnl/arch/x86_64/image.S) | 6 | 架构入口 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-managed.mk](../../experiments/efi-make/firmware-managed.mk)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/arch/x86_64/linux_exceptions.S](../../hv/arch/x86_64/linux_exceptions.S) | 2472 | 架构入口 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk)、[experiments/efi-make/firmware-probe.mk](../../experiments/efi-make/firmware-probe.mk)、[experiments/efi-make/managed-apic-profile.mk](../../experiments/efi-make/managed-apic-profile.mk)、[experiments/efi-make/managed-baseline.mk](../../experiments/efi-make/managed-baseline.mk)、[experiments/efi-make/managed-diagnostic-pf.mk](../../experiments/efi-make/managed-diagnostic-pf.mk)、[experiments/efi-make/managed-ept-probe.mk](../../experiments/efi-make/managed-ept-probe.mk)、[experiments/efi-make/managed-guest.mk](../../experiments/efi-make/managed-guest.mk)、[experiments/efi-make/managed-legacy-pic.mk](../../experiments/efi-make/managed-legacy-pic.mk)、[experiments/efi-make/managed-legacy-progress.mk](../../experiments/efi-make/managed-legacy-progress.mk)、[experiments/efi-make/managed-native-pf.mk](../../experiments/efi-make/managed-native-pf.mk)、[experiments/efi-make/managed-pic04-progress.mk](../../experiments/efi-make/managed-pic04-progress.mk)、[experiments/efi-make/managed-pic04.mk](../../experiments/efi-make/managed-pic04.mk) | 0 | — | 待语义审查 |
| [krnl/arch/x86_64/user.S](../../krnl/arch/x86_64/user.S) | 80 | 架构入口 | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/cache_ept_alias.c](../../hv/cache_ept_alias.c) | 63 | cache | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/cache_ept_alias.h](../../hv/cache_ept_alias.h) | 35 | cache | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/cache_lease_refs.c](../../hv/cache_lease_refs.c) | 68 | cache | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/cache_lease_refs.h](../../hv/cache_lease_refs.h) | 40 | cache | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/cache_maintenance.c](../../hv/cache_maintenance.c) | 64 | cache | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/cache_maintenance.h](../../hv/cache_maintenance.h) | 29 | cache | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 7 | — | 待语义审查 |
| [hv/cache_mp_transition.c](../../hv/cache_mp_transition.c) | 58 | cache | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/cache_mp_transition.h](../../hv/cache_mp_transition.h) | 34 | cache | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/cache_page.c](../../hv/cache_page.c) | 159 | cache | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/cache_page.h](../../hv/cache_page.h) | 97 | cache | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 8 | — | 待语义审查 |
| [hv/experiments/cache/cache_registered.c](../../hv/experiments/cache/cache_registered.c) | 167 | cache | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/experiments/cache/cache_registered.h](../../hv/experiments/cache/cache_registered.h) | 19 | cache | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/cache_rendezvous.c](../../hv/cache_rendezvous.c) | 51 | cache | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/cache_rendezvous.h](../../hv/cache_rendezvous.h) | 33 | cache | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/experiments/cache/cache_uc_probe.c](../../hv/experiments/cache/cache_uc_probe.c) | 137 | cache | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/device_bus.c](../../hv/device_bus.c) | 27 | device | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/device_bus.h](../../hv/device_bus.h) | 19 | device | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/device_guest.c](../../hv/device_guest.c) | 162 | device | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/device_guest.h](../../hv/device_guest.h) | 17 | device | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/device_payload.inc](../../hv/device_payload.inc) | 81 | device | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/domain_typed_alias_plan.c](../../hv/domain_typed_alias_plan.c) | 109 | domain | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/domain_typed_alias_plan.h](../../hv/domain_typed_alias_plan.h) | 49 | domain | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/domain_typed_inventory.c](../../hv/domain_typed_inventory.c) | 88 | domain | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/domain_typed_inventory.h](../../hv/domain_typed_inventory.h) | 68 | domain | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/domain_typed_lease.c](../../hv/domain_typed_lease.c) | 113 | domain | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/domain_typed_lease.h](../../hv/domain_typed_lease.h) | 65 | domain | 未见显式文件名 | 4 | — | 待语义审查 |
| [krnl/entry.S](../../krnl/entry.S) | 23 | entry.S | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-managed.mk](../../experiments/efi-make/firmware-managed.mk)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile)、[experiments/efi-make/managed-baseline.mk](../../experiments/efi-make/managed-baseline.mk)、[experiments/efi-make/managed-clock-pause.mk](../../experiments/efi-make/managed-clock-pause.mk)、[experiments/efi-make/managed-continuous.mk](../../experiments/efi-make/managed-continuous.mk)、[experiments/efi-make/managed-ept-probe.mk](../../experiments/efi-make/managed-ept-probe.mk)、[experiments/efi-make/managed-resume-probe.mk](../../experiments/efi-make/managed-resume-probe.mk)、[experiments/efi-make/managed-shell-probe.mk](../../experiments/efi-make/managed-shell-probe.mk)、[experiments/efi-make/managed-terminal.mk](../../experiments/efi-make/managed-terminal.mk) | 0 | — | 待语义审查 |
| [hv/ept.c](../../hv/ept.c) | 270 | ept.c | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/ept.h](../../hv/ept.h) | 77 | ept.h | 未见显式文件名 | 17 | — | 待语义审查 |
| [hv/ept_payload.S](../../hv/ept_payload.S) | 473 | ept | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 文本组合 |
| [hv/firmware_accessed_cas.c](../../hv/firmware_accessed_cas.c) | 5 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [hv/firmware_accessed_cas.h](../../hv/firmware_accessed_cas.h) | 8 | firmware | 未见显式文件名 | 6 | — | 待语义审查 |
| [hv/firmware_active_cpu.c](../../hv/firmware_active_cpu.c) | 8 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_active_cpu.h](../../hv/firmware_active_cpu.h) | 6 | firmware | 未见显式文件名 | 8 | — | 待语义审查 |
| [hv/firmware_active_cpu_de.c](../../hv/firmware_active_cpu_de.c) | 8 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_active_cpu_de.h](../../hv/firmware_active_cpu_de.h) | 8 | firmware | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/firmware_active_cpu_tsc.c](../../hv/firmware_active_cpu_tsc.c) | 8 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [hv/firmware_active_cpu_tsc.h](../../hv/firmware_active_cpu_tsc.h) | 10 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_apic_accessed.c](../../hv/firmware_apic_accessed.c) | 114 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [hv/firmware_apic_accessed.h](../../hv/firmware_apic_accessed.h) | 24 | firmware | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/firmware_apic_accessed_transaction.c](../../hv/firmware_apic_accessed_transaction.c) | 19 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [hv/firmware_apic_accessed_transaction.h](../../hv/firmware_apic_accessed_transaction.h) | 17 | firmware | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/firmware_apic_guard.c](../../hv/firmware_apic_guard.c) | 75 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/firmware_apic_guard.h](../../hv/firmware_apic_guard.h) | 28 | firmware | 未见显式文件名 | 4 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/firmware_apic_svr_dirty.c](../../hv/firmware_apic_svr_dirty.c) | 129 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [hv/firmware_apic_svr_dirty.h](../../hv/firmware_apic_svr_dirty.h) | 26 | firmware | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/firmware_apic_svr_dirty_transaction.c](../../hv/firmware_apic_svr_dirty_transaction.c) | 19 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [hv/firmware_apic_svr_dirty_transaction.h](../../hv/firmware_apic_svr_dirty_transaction.h) | 17 | firmware | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/firmware_apic_transaction.c](../../hv/firmware_apic_transaction.c) | 37 | firmware | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/firmware_apic_transaction.h](../../hv/firmware_apic_transaction.h) | 22 | firmware | 未见显式文件名 | 16 | — | 待语义审查 |
| [hv/firmware_boot_cpu.c](../../hv/firmware_boot_cpu.c) | 50 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | OS 配置分支 |
| [hv/firmware_boot_cpu.h](../../hv/firmware_boot_cpu.h) | 38 | firmware | 未见显式文件名 | 4 | — | OS 配置分支 |
| [hv/firmware_boot_debug.c](../../hv/firmware_boot_debug.c) | 41 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | OS 配置分支 |
| [hv/firmware_boot_debug.h](../../hv/firmware_boot_debug.h) | 21 | firmware | 未见显式文件名 | 3 | — | OS 配置分支 |
| [hv/runtime/firmware_gp_policy.c](../../hv/runtime/firmware_gp_policy.c) | 38 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [hv/runtime/firmware_gp_policy.h](../../hv/runtime/firmware_gp_policy.h) | 15 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_boot_invlpg.c](../../hv/firmware_boot_invlpg.c) | 10 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [hv/firmware_boot_invlpg.h](../../hv/firmware_boot_invlpg.h) | 7 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_boot_perf.inc](../../hv/experiments/quiet/firmware_boot_perf.inc) | 396 | firmware | [experiments/efi-make/firmware-managed.mk](../../experiments/efi-make/firmware-managed.mk) | 1 | — | 文本组合 |
| [hv/firmware_cache_kvm_native.c](../../hv/firmware_cache_kvm_native.c) | 40 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [hv/firmware_clock_apic_transaction.c](../../hv/firmware_clock_apic_transaction.c) | 60 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [hv/firmware_clock_apic_transaction.h](../../hv/firmware_clock_apic_transaction.h) | 10 | firmware | 未见显式文件名 | 9 | — | 待语义审查 |
| [hv/firmware_clock_reference_native.c](../../hv/firmware_clock_reference_native.c) | 24 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_cmos.c](../../hv/firmware_cmos.c) | 19 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_cmos.h](../../hv/firmware_cmos.h) | 14 | firmware | 未见显式文件名 | 10 | — | 待语义审查 |
| [hv/firmware_cmos_alarm_read.c](../../hv/firmware_cmos_access.c) | 22 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_cmos_access.h](../../hv/firmware_cmos_access.h) | 19 | firmware | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/firmware_cmos_index_read.c](../../hv/firmware_cmos_access.c) | 22 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_cmos_access.h](../../hv/firmware_cmos_access.h) | 18 | firmware | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/firmware_cmos_memory.c](../../hv/firmware_cmos_memory.c) | 24 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_cmos_memory.h](../../hv/firmware_cmos_memory.h) | 21 | firmware | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/firmware_cmos_rate_same.c](../../hv/firmware_cmos_access.c) | 21 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_cmos_access.h](../../hv/firmware_cmos_access.h) | 20 | firmware | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/firmware_cmos_valid_write.c](../../hv/firmware_cmos_access.c) | 21 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_cmos_access.h](../../hv/firmware_cmos_access.h) | 20 | firmware | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/firmware_code_rom.c](../../hv/firmware_code_rom.c) | 29 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-code-rom.mk](../../experiments/efi-make/firmware-code-rom.mk) | 0 | — | 待语义审查 |
| [hv/firmware_code_rom.h](../../hv/firmware_code_rom.h) | 18 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/devices/pci_serial.c](../../hv/devices/pci_serial.c) | 46 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-console.mk](../../experiments/efi-make/firmware-console.mk) | 0 | — | 待语义审查 |
| [hv/devices/pci_serial.h](../../hv/devices/pci_serial.h) | 16 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_console_observe.inc](../../hv/firmware_console_observe.inc) | 38 | firmware | [experiments/efi-make/firmware-console.mk](../../experiments/efi-make/firmware-console.mk)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 1 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/firmware_cpu_mode.c](../../hv/firmware_cpu_mode.c) | 53 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | OS 配置分支 |
| [hv/firmware_cpu_mode.h](../../hv/firmware_cpu_mode.h) | 25 | firmware | 未见显式文件名 | 12 | — | OS 配置分支 |
| [hv/firmware_cpu_mode_de.c](../../hv/firmware_cpu_mode_de.c) | 16 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_cpu_mode_de.h](../../hv/firmware_cpu_mode_de.h) | 18 | firmware | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/firmware_cpu_profile.c](../../hv/firmware_cpu_profile.c) | 22 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_cpu_profile.h](../../hv/firmware_cpu_profile.h) | 14 | firmware | 未见显式文件名 | 9 | — | OS 配置分支 |
| [hv/firmware_cpuhp_absent.c](../../hv/firmware_cpuhp_absent.c) | 9 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_cpuhp_absent.h](../../hv/firmware_cpuhp_absent.h) | 13 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [krnl/firmware_crash_log.inc](../../krnl/firmware_crash_log.inc) | 53 | firmware | 未见显式文件名 | 1 | — | 待语义审查 |
| [hv/firmware_debug_read.c](../../hv/firmware_debug_read.c) | 28 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_debug_read.h](../../hv/firmware_debug_read.h) | 24 | firmware | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/firmware_dirty_cas.c](../../hv/firmware_dirty_cas.c) | 6 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [hv/firmware_dirty_cas.h](../../hv/firmware_dirty_cas.h) | 9 | firmware | 未见显式文件名 | 16 | — | 待语义审查 |
| [hv/firmware_dirty_transaction.c](../../hv/firmware_dirty_transaction.c) | 24 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [hv/firmware_dirty_transaction.h](../../hv/firmware_dirty_transaction.h) | 30 | firmware | 未见显式文件名 | 7 | — | 待语义审查 |
| [hv/firmware_disk.h](../../hv/firmware_disk.h) | 8 | firmware | 未见显式文件名 | 1 | — | 待语义审查 |
| [hv/firmware_disk_observe.inc](../../hv/firmware_disk_observe.inc) | 253 | firmware | [experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk)、[experiments/efi-make/firmware-managed.mk](../../experiments/efi-make/firmware-managed.mk) | 2 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/firmware_display.c](../../hv/firmware_display.c) | 110 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | OS 配置分支 |
| [hv/firmware_display.h](../../hv/firmware_display.h) | 11 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_fwcfg.c](../../hv/firmware_fwcfg.c) | 200 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 文本组合、OS 配置分支 |
| [hv/firmware_fwcfg.h](../../hv/firmware_fwcfg.h) | 42 | firmware | 未见显式文件名 | 5 | — | OS 配置分支 |
| [hv/firmware_fwcfg_target.c](../../hv/firmware_fwcfg_target.c) | 48 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_fwcfg_target.h](../../hv/firmware_fwcfg_target.h) | 16 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_fwcfg_transaction.c](../../hv/firmware_fwcfg_transaction.c) | 57 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 1 | — | 待语义审查 |
| [hv/firmware_fwcfg_transaction.h](../../hv/firmware_fwcfg_transaction.h) | 11 | firmware | 未见显式文件名 | 7 | — | 待语义审查 |
| [hv/firmware_halt.c](../../hv/firmware_halt.c) | 80 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-halt.mk](../../experiments/efi-make/firmware-halt.mk) | 0 | — | OS 配置分支 |
| [hv/firmware_halt.h](../../hv/firmware_halt.h) | 31 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_halt_observe.inc](../../hv/firmware_halt_observe.inc) | 37 | firmware | [experiments/efi-make/firmware-console.mk](../../experiments/efi-make/firmware-console.mk)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk)、[experiments/efi-make/firmware-halt.mk](../../experiments/efi-make/firmware-halt.mk) | 1 | — | 待语义审查 |
| [hv/firmware_hpet_irq.h](../../hv/firmware_hpet_irq.h) | 41 | firmware | 未见显式文件名 | 1 | — | 待语义审查 |
| [hv/firmware_irq_apic.c](../../hv/firmware_irq_apic.c) | 48 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_irq_apic.h](../../hv/firmware_irq_apic.h) | 11 | firmware | 未见显式文件名 | 9 | — | 待语义审查 |
| [hv/firmware_irq_cr8.c](../../hv/firmware_irq_cr8.c) | 22 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_irq_cr8.h](../../hv/firmware_irq_cr8.h) | 17 | firmware | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/firmware_irq_cr8_write.c](../../hv/firmware_irq_cr8_write.c) | 23 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_irq_cr8_write.h](../../hv/firmware_irq_cr8_write.h) | 16 | firmware | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/firmware_irq_lvt_mask.c](../../hv/firmware_irq_lvt.c) | 24 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [hv/firmware_irq_lvt.h](../../hv/firmware_irq_lvt.h) | 5 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_irq_lvt_same.c](../../hv/firmware_irq_lvt.c) | 22 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-quiet.mk](../../experiments/efi-make/firmware-ovmf-quiet.mk) | 0 | — | 待语义审查 |
| [hv/firmware_irq_lvt.h](../../hv/firmware_irq_lvt.h) | 15 | firmware | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/firmware_irq_native_evidence.c](../../hv/firmware_irq_native_evidence.c) | 15 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_irq_native_evidence.h](../../hv/firmware_irq_native_evidence.h) | 16 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_irq_receipt.c](../../hv/firmware_irq_receipt.c) | 23 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_irq_receipt.h](../../hv/firmware_irq_receipt.h) | 22 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_irq_window.c](../../hv/firmware_irq_window.c) | 28 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_irq_window.h](../../hv/firmware_irq_window.h) | 17 | firmware | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/firmware_layout.c](../../hv/firmware_layout.c) | 25 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_layout.h](../../hv/firmware_layout.h) | 28 | firmware | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/firmware_lint0_quiet.c](../../hv/firmware_lint0_quiet.c) | 5 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_lint0_quiet.h](../../hv/firmware_lint0_quiet.h) | 11 | firmware | 未见显式文件名 | 6 | — | 待语义审查 |
| [hv/firmware_managed.h](../../hv/firmware_managed.h) | 7 | firmware | 未见显式文件名 | 1 | — | 待语义审查 |
| [hv/firmware_managed.inc](../../hv/firmware_managed.inc) | 809 | firmware | [experiments/efi-make/firmware-managed.mk](../../experiments/efi-make/firmware-managed.mk) | 0 | — | 文本组合、OS 配置分支 |
| [hv/firmware_memory.c](../../hv/firmware_memory.c) | 293 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | OS 配置分支 |
| [hv/firmware_memory.h](../../hv/firmware_memory.h) | 110 | firmware | 未见显式文件名 | 12 | — | OS 配置分支 |
| [hv/firmware_mmio_memory.c](../../hv/firmware_mmio_memory.c) | 255 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk)、[experiments/efi-make/firmware-ovmf-irq.mk](../../experiments/efi-make/firmware-ovmf-irq.mk) | 0 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/firmware_mmio_memory.h](../../hv/firmware_mmio_memory.h) | 73 | firmware | 未见显式文件名 | 10 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/firmware_observer_stack.c](../../hv/firmware_observer_stack.c) | 40 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_observer_stack.h](../../hv/firmware_observer_stack.h) | 17 | firmware | 未见显式文件名 | 2 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/firmware_observer_trace.c](../../hv/firmware_observer_trace.c) | 57 | firmware | [experiments/efi-make/firmware-ovmf-quiet.mk](../../experiments/efi-make/firmware-ovmf-quiet.mk) | 0 | — | 待语义审查 |
| [hv/firmware_observer_trace.h](../../hv/firmware_observer_trace.h) | 36 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/experiments/ovmf/firmware_ovmf_apic_observe.c](../../hv/experiments/ovmf/firmware_ovmf_apic_observe.c) | 178 | firmware | 未见显式文件名 | 0 | — | 明确能力缺口 |
| [hv/experiments/cache/firmware_ovmf_cache_kvm_observe.c](../../hv/experiments/cache/firmware_ovmf_cache_kvm_observe.c) | 534 | firmware | [experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 明确能力缺口 |
| [hv/experiments/ovmf/firmware_ovmf_clock_observe.c](../../hv/experiments/ovmf/firmware_ovmf_clock_observe.c) | 322 | firmware | 未见显式文件名 | 0 | — | 明确能力缺口 |
| [hv/experiments/ovmf/firmware_ovmf_irq_observe.c](../../hv/experiments/ovmf/firmware_ovmf_irq_observe.c) | 767 | firmware | [experiments/efi-make/firmware-ovmf-irq.mk](../../experiments/efi-make/firmware-ovmf-irq.mk) | 0 | — | 明确能力缺口 |
| [hv/experiments/ovmf/firmware_ovmf_observe.c](../../hv/experiments/ovmf/firmware_ovmf_observe.c) | 141 | firmware | [experiments/efi-make/firmware-ovmf-observe.mk](../../experiments/efi-make/firmware-ovmf-observe.mk) | 0 | — | 明确能力缺口 |
| [hv/experiments/quiet/firmware_ovmf_quiet_observe.c](../../hv/experiments/quiet/firmware_ovmf_quiet_observe.c) | 1096 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-quiet.mk](../../experiments/efi-make/firmware-ovmf-quiet.mk) | 0 | [hv/runtime/firmware.c](../../hv/runtime/firmware.c) | 明确能力缺口、文本组合 |
| [hv/firmware_pause.c](../../hv/firmware_pause.c) | 51 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-pause.mk](../../experiments/efi-make/firmware-pause.mk) | 0 | — | OS 配置分支 |
| [hv/firmware_pause.h](../../hv/firmware_pause.h) | 23 | firmware | 未见显式文件名 | 3 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/firmware_pci_probe.c](../../hv/firmware_pci_probe.c) | 30 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/firmware_pci_probe.h](../../hv/firmware_pci_probe.h) | 10 | firmware | 未见显式文件名 | 9 | — | 待语义审查 |
| [hv/firmware_persistent_observe.inc](../../hv/firmware_persistent_observe.inc) | 133 | firmware | [experiments/efi-make/firmware-managed.mk](../../experiments/efi-make/firmware-managed.mk)、[experiments/efi-make/firmware-persistent.mk](../../experiments/efi-make/firmware-persistent.mk) | 0 | — | 文本组合、OS 配置分支 |
| [hv/firmware_piix_pm.c](../../hv/firmware_piix_pm.c) | 45 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/firmware_piix_pm.h](../../hv/firmware_piix_pm.h) | 15 | firmware | 未见显式文件名 | 8 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/firmware_platform_id.c](../../hv/firmware_platform_id.c) | 20 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_platform_id.h](../../hv/firmware_platform_id.h) | 24 | firmware | 未见显式文件名 | 6 | — | 待语义审查 |
| [hv/firmware_pmtimer.c](../../hv/firmware_pmtimer.c) | 33 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/firmware_pmtimer.h](../../hv/firmware_pmtimer.h) | 20 | firmware | 未见显式文件名 | 3 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/firmware_port92.c](../../hv/firmware_port92.c) | 6 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_port92.h](../../hv/firmware_port92.h) | 13 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_preemption_resume.c](../../hv/firmware_preemption_resume.c) | 4 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_preemption_resume.h](../../hv/firmware_preemption_resume.h) | 8 | firmware | 未见显式文件名 | 6 | — | 待语义审查 |
| [hv/firmware_probe.c](../../hv/firmware_probe.c) | 101 | firmware | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/firmware_probe_mem.c](../../krnl/firmware_probe_mem.c) | 16 | firmware | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/firmware_ramfb.c](../../hv/firmware_ramfb.c) | 44 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | OS 配置分支 |
| [hv/firmware_ramfb.h](../../hv/firmware_ramfb.h) | 15 | firmware | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/firmware_timer_100m.c](../../hv/firmware_timer_100m.c) | 45 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_timer_100m.h](../../hv/firmware_timer_100m.h) | 25 | firmware | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/firmware_timer_100m_mmio.c](../../hv/firmware_timer_100m_mmio.c) | 33 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_timer_100m_mmio.h](../../hv/firmware_timer_100m_mmio.h) | 26 | firmware | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/firmware_timer_div2to1.c](../../hv/firmware_timer_div2to1.c) | 20 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [hv/firmware_timer_div2to1.h](../../hv/firmware_timer_div2to1.h) | 17 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_timer_irq_delivery.c](../../hv/firmware_timer_irq_delivery.c) | 38 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_timer_irq_delivery.h](../../hv/firmware_timer_irq_delivery.h) | 11 | firmware | 未见显式文件名 | 6 | — | 待语义审查 |
| [hv/firmware_timer_irq_import.c](../../hv/firmware_timer_irq_import.c) | 25 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_timer_irq_import.h](../../hv/firmware_timer_irq_import.h) | 16 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_timer_irq_owner.c](../../hv/firmware_timer_irq_owner.c) | 54 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_timer_irq_owner.h](../../hv/firmware_timer_irq_owner.h) | 37 | firmware | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/firmware_timer_irq_route.c](../../hv/firmware_timer_irq_route.c) | 40 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_timer_irq_route.h](../../hv/firmware_timer_irq_route.h) | 24 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_timer_irq_session.c](../../hv/firmware_timer_irq_session.c) | 71 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_timer_irq_session.h](../../hv/firmware_timer_irq_session.h) | 30 | firmware | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/firmware_timer_irq_session_import.c](../../hv/firmware_timer_irq_session_import.c) | 29 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_timer_irq_session_import.h](../../hv/firmware_timer_irq_session_import.h) | 13 | firmware | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/firmware_timer_session.c](../../hv/firmware_timer_session.c) | 38 | firmware | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/firmware_timer_session.h](../../hv/firmware_timer_session.h) | 20 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_timer_stage.c](../../hv/firmware_timer_stage.c) | 43 | firmware | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/firmware_timer_stage.h](../../hv/firmware_timer_stage.h) | 20 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_tpm_absent.c](../../hv/firmware_tpm_absent.c) | 5 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [hv/firmware_tpm_absent.h](../../hv/firmware_tpm_absent.h) | 15 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_tpm_transaction.c](../../hv/firmware_tpm_transaction.c) | 20 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [hv/firmware_tpm_transaction.h](../../hv/firmware_tpm_transaction.h) | 18 | firmware | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/firmware_tsc_read.c](../../hv/firmware_tsc_read.c) | 50 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | OS 配置分支 |
| [hv/firmware_tsc_read.h](../../hv/firmware_tsc_read.h) | 25 | firmware | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/firmware_vars_dirty.c](../../hv/firmware_vars_dirty.c) | 96 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [hv/firmware_vars_dirty.h](../../hv/firmware_vars_dirty.h) | 34 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_vars_dirty_transaction.c](../../hv/firmware_vars_dirty_transaction.c) | 22 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [hv/firmware_vars_dirty_transaction.h](../../hv/firmware_vars_dirty_transaction.h) | 25 | firmware | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/firmware_vars_rom.c](../../hv/firmware_vars_rom.c) | 49 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [hv/firmware_vars_rom.h](../../hv/firmware_vars_rom.h) | 23 | firmware | 未见显式文件名 | 7 | — | 待语义审查 |
| [hv/firmware_vcpu_host.c](../../hv/firmware_vcpu_host.c) | 81 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/firmware_vcpu_host.h](../../hv/firmware_vcpu_host.h) | 12 | firmware | 未见显式文件名 | 9 | — | 待语义审查 |
| [hv/firmware_vcpu_plan.c](../../hv/firmware_vcpu_plan.c) | 68 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | OS 配置分支 |
| [hv/firmware_vcpu_plan.h](../../hv/firmware_vcpu_plan.h) | 14 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_wbinvd.c](../../hv/firmware_wbinvd.c) | 13 | firmware | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [hv/firmware_wbinvd.h](../../hv/firmware_wbinvd.h) | 25 | firmware | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/firmware_windows_cs.h](../../hv/firmware_windows_cs.h) | 12 | firmware | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/firmware_windows_msr.h](../../hv/firmware_windows_msr.h) | 107 | firmware | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/guest_apic.c](../../hv/guest_apic.c) | 176 | guest | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/guest_apic.h](../../hv/guest_apic.h) | 64 | guest | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/guest_control.c](../../hv/guest_control.c) | 125 | guest | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/guest_control.h](../../hv/guest_control.h) | 45 | guest | [experiments/efi-make/managed-continuous.mk](../../experiments/efi-make/managed-continuous.mk)、[experiments/efi-make/managed-resume-probe.mk](../../experiments/efi-make/managed-resume-probe.mk)、[experiments/efi-make/managed-shell-probe.mk](../../experiments/efi-make/managed-shell-probe.mk)、[experiments/efi-make/managed-terminal.mk](../../experiments/efi-make/managed-terminal.mk) | 6 | — | 待语义审查 |
| [hv/guest_memory_role.h](../../hv/guest_memory_role.h) | 9 | guest | 未见显式文件名 | 1 | — | 待语义审查 |
| [hv/guest_mmio_mov.c](../../hv/guest_mmio_mov.c) | 91 | guest | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/guest_mmio_mov.h](../../hv/guest_mmio_mov.h) | 30 | guest | 未见显式文件名 | 43 | — | 待语义审查 |
| [hv/guest_mmio_string.h](../../hv/guest_mmio_string.h) | 28 | guest | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/guest_pmu.h](../../hv/guest_pmu.h) | 85 | guest | 未见显式文件名 | 1 | — | 待语义审查 |
| [hv/guest_uart.c](../../hv/guest_uart.c) | 69 | guest | [experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 0 | — | 待语义审查 |
| [hv/guest_uart.h](../../hv/guest_uart.h) | 37 | guest | [experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 6 | — | 待语义审查 |
| [hv/guest_wait.c](../../hv/guest_wait.c) | 30 | guest | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/guest_wait.h](../../hv/guest_wait.h) | 11 | guest | 未见显式文件名 | 4 | — | 待语义审查 |
| [krnl/host-tests/firmware_low_vector_deadline.c](../../krnl/host-tests/firmware_low_vector_deadline.c) | 35 | firmware | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/firmware_timer_irq_composition.c](../../krnl/host-tests/firmware_timer_irq_composition.c) | 61 | firmware | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/guest_wait.c](../../krnl/host-tests/guest_wait.c) | 15 | guest | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/host-tests/legacy_irq_runtime.c](../../krnl/host-tests/legacy_irq_runtime.c) | 6 | legacy | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_apic_dispatch.c](../../krnl/host-tests/linux_apic_dispatch.c) | 31 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_apic_mmio.c](../../krnl/host-tests/linux_apic_mmio.c) | 51 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_apic_msr.c](../../krnl/host-tests/linux_apic_msr.c) | 44 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_clock_dispatch.c](../../krnl/host-tests/linux_clock_dispatch.c) | 37 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_cpl3_pf_diagnostic.c](../../krnl/host-tests/linux_cpl3_pf_diagnostic.c) | 40 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_cpu_profile.c](../../krnl/host-tests/linux_cpu_profile.c) | 13 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_debug_disabled_dispatch.c](../../krnl/host-tests/linux_debug_disabled_dispatch.c) | 27 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_disabled_apic.c](../../krnl/host-tests/linux_disabled_apic.c) | 15 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_disabled_apic_dispatch.c](../../krnl/host-tests/linux_disabled_apic_dispatch.c) | 12 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_feature_control_dispatch.c](../../krnl/host-tests/linux_feature_control_dispatch.c) | 24 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_guest_dispatch.c](../../krnl/host-tests/linux_guest_dispatch.c) | 155 | linux | 未见显式文件名 | 17 | — | 待语义审查 |
| [krnl/host-tests/linux_guest_irq_glue.c](../../krnl/host-tests/linux_guest_irq_glue.c) | 17 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_host_clock_dispatch.c](../../krnl/host-tests/linux_host_clock_dispatch.c) | 53 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_i8042_dispatch.c](../../krnl/host-tests/linux_i8042_dispatch.c) | 29 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_i8042_fixture.c](../../krnl/host-tests/linux_i8042_fixture.c) | 109 | linux | 未见显式文件名 | 1 | — | 待语义审查 |
| [krnl/host-tests/linux_idle_dispatch.c](../../krnl/host-tests/linux_idle_dispatch.c) | 29 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_idle_fixture.c](../../krnl/host-tests/linux_idle_fixture.c) | 109 | linux | 未见显式文件名 | 1 | — | 待语义审查 |
| [krnl/host-tests/linux_int3_dispatch.c](../../krnl/host-tests/linux_int3_dispatch.c) | 13 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_invlpg_dispatch.c](../../krnl/host-tests/linux_invlpg_dispatch.c) | 28 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_irq_glue.c](../../krnl/host-tests/linux_irq_glue.c) | 29 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_irq_glue_devices.c](../../krnl/host-tests/linux_irq_glue_devices.c) | 26 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_legacy_dispatch.c](../../krnl/host-tests/linux_legacy_dispatch.c) | 33 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_microcode_model.c](../../krnl/host-tests/linux_microcode_model.c) | 35 | linux | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_misc_features_dispatch.c](../../krnl/host-tests/linux_misc_features_dispatch.c) | 11 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_mmio_memory.c](../../krnl/host-tests/linux_mmio_memory.c) | 38 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_msr_bank.c](../../krnl/host-tests/linux_msr_bank.c) | 60 | linux | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_msr_gp_dispatch.c](../../krnl/host-tests/linux_msr_gp_dispatch.c) | 17 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_native_pf_dispatch.c](../../krnl/host-tests/linux_native_pf_dispatch.c) | 17 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_nonpresent_dispatch.c](../../krnl/host-tests/linux_nonpresent_dispatch.c) | 32 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_nonpresent_pf.c](../../krnl/host-tests/linux_nonpresent_pf.c) | 49 | linux | 未见显式文件名 | 1 | — | 待语义审查 |
| [krnl/host-tests/linux_pause_dispatch.c](../../krnl/host-tests/linux_pause_dispatch.c) | 15 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_pic04_fixture.c](../../krnl/host-tests/linux_pic04_fixture.c) | 109 | linux | 未见显式文件名 | 2 | — | 待语义审查 |
| [krnl/host-tests/linux_pic04_integration.c](../../krnl/host-tests/linux_pic04_integration.c) | 133 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_pic04_uart_clock.c](../../krnl/host-tests/linux_pic04_uart_clock.c) | 38 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_pic_init_dispatch.c](../../krnl/host-tests/linux_pic_init_dispatch.c) | 23 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_pic_mask_dispatch.c](../../krnl/host-tests/linux_pic_mask_dispatch.c) | 20 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_pit2.c](../../krnl/host-tests/linux_pit2.c) | 32 | linux | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_port80.c](../../krnl/host-tests/linux_port80.c) | 11 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_port80_dispatch.c](../../krnl/host-tests/linux_port80_dispatch.c) | 13 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_profile_activation.c](../../krnl/host-tests/linux_profile_activation.c) | 34 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_profile_gate.c](../../krnl/host-tests/linux_profile_gate.c) | 81 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [krnl/host-tests/linux_profile_lifecycle.c](../../krnl/host-tests/linux_profile_lifecycle.c) | 56 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_profile_prepare.c](../../krnl/host-tests/linux_profile_prepare.c) | 17 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_progress_diag.c](../../krnl/host-tests/linux_progress_diag.c) | 9 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_rtc_dispatch.c](../../krnl/host-tests/linux_rtc_dispatch.c) | 28 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_sysenter_dispatch.c](../../krnl/host-tests/linux_sysenter_dispatch.c) | 37 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_uart_lcr_audit.c](../../krnl/host-tests/linux_uart_lcr_audit.c) | 9 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_uart_lcr_semantics.c](../../krnl/host-tests/linux_uart_lcr_semantics.c) | 28 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_vcpu_backend.c](../../krnl/host-tests/linux_vcpu_backend.c) | 24 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_vcpu_native.c](../../krnl/host-tests/linux_vcpu_native.c) | 33 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_vcpu_native_fx.S](../../krnl/host-tests/linux_vcpu_native_fx.S) | 27 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/linux_vcpu_state.c](../../krnl/host-tests/linux_vcpu_state.c) | 46 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/host-tests/pic0.c](../../krnl/host-tests/pic0.c) | 18 | pic0.c | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/pic0_glue.c](../../krnl/host-tests/pic0_glue.c) | 21 | pic0 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/pic0_ports.c](../../krnl/host-tests/pic0_ports.c) | 19 | pic0 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/pic_master_04.c](../../krnl/host-tests/pic_master_04.c) | 29 | pic | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/host-tests/pic_master_04_glue.c](../../krnl/host-tests/pic_master_04_glue.c) | 17 | pic | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/host-tests/pit0.c](../../krnl/host-tests/pit0.c) | 75 | pit0.c | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/host-tests/pit0_transaction.c](../../krnl/host-tests/pit0_transaction.c) | 6 | pit0 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/user-pf/dispatch_test.c](../../krnl/host-tests/user-pf/dispatch_test.c) | 82 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/user-pf/fixture.c](../../krnl/host-tests/user-pf/fixture.c) | 109 | fixture.c | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [krnl/host-tests/user-pf/test.c](../../krnl/host-tests/user-pf/test.c) | 53 | test.c | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/host-tests/user-pf/user_fixture.c](../../krnl/host-tests/user-pf/user_fixture.c) | 77 | user | 未见显式文件名 | 1 | — | 待语义审查 |
| [krnl/host_clock_cpuid_diag.h](../../krnl/host_clock_cpuid_diag.h) | 19 | host | 未见显式文件名 | 6 | — | 待语义审查 |
| [krnl/host_uart_input.h](../../krnl/host_uart_input.h) | 17 | host | [experiments/efi-make/managed-terminal.mk](../../experiments/efi-make/managed-terminal.mk) | 2 | — | 待语义审查 |
| [hv/ioapic.c](../../hv/ioapic.c) | 99 | ioapic.c | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/ioapic.h](../../hv/ioapic.h) | 32 | ioapic.h | 未见显式文件名 | 5 | — | 待语义审查 |
| [krnl/kernel_debugger.c](../../krnl/kernel_debugger.c) | 283 | kernel | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | OS 配置分支 |
| [krnl/kernel_debugger.h](../../krnl/kernel_debugger.h) | 24 | kernel | 未见显式文件名 | 4 | — | OS 配置分支 |
| [hv/lapic.c](../../hv/lapic.c) | 147 | lapic.c | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/lapic.h](../../hv/lapic.h) | 49 | lapic.h | 未见显式文件名 | 6 | — | 待语义审查 |
| [hv/lapic_timer.c](../../hv/lapic_timer.c) | 145 | lapic | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/lapic_timer.h](../../hv/lapic_timer.h) | 65 | lapic | 未见显式文件名 | 6 | — | 待语义审查 |
| [hv/legacy_irq_runtime.c](../../hv/legacy_irq_runtime.c) | 20 | legacy | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/legacy_irq_runtime.h](../../hv/legacy_irq_runtime.h) | 12 | legacy | 未见显式文件名 | 3 | — | 待语义审查 |
| [krnl/link.ld](../../krnl/link.ld) | 26 | link.ld | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk)、[experiments/efi-make/firmware-managed.mk](../../experiments/efi-make/firmware-managed.mk)、[experiments/efi-make/firmware-ovmf-apic.mk](../../experiments/efi-make/firmware-ovmf-apic.mk)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk)、[experiments/efi-make/firmware-ovmf-clock.mk](../../experiments/efi-make/firmware-ovmf-clock.mk)、[experiments/efi-make/firmware-ovmf-irq.mk](../../experiments/efi-make/firmware-ovmf-irq.mk)、[experiments/efi-make/firmware-ovmf-observe.mk](../../experiments/efi-make/firmware-ovmf-observe.mk)、[experiments/efi-make/firmware-ovmf-quiet.mk](../../experiments/efi-make/firmware-ovmf-quiet.mk)、[experiments/efi-make/firmware-probe.mk](../../experiments/efi-make/firmware-probe.mk)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile)、[experiments/efi-make/managed-apic-profile.mk](../../experiments/efi-make/managed-apic-profile.mk)、[experiments/efi-make/managed-baseline.mk](../../experiments/efi-make/managed-baseline.mk)、[experiments/efi-make/managed-clock-pause.mk](../../experiments/efi-make/managed-clock-pause.mk)、[experiments/efi-make/managed-clock.mk](../../experiments/efi-make/managed-clock.mk)、[experiments/efi-make/managed-continuous.mk](../../experiments/efi-make/managed-continuous.mk)、[experiments/efi-make/managed-diagnostic-pf.mk](../../experiments/efi-make/managed-diagnostic-pf.mk)、[experiments/efi-make/managed-ept-probe.mk](../../experiments/efi-make/managed-ept-probe.mk)、[experiments/efi-make/managed-guest.mk](../../experiments/efi-make/managed-guest.mk)、[experiments/efi-make/managed-host-clock.mk](../../experiments/efi-make/managed-host-clock.mk)、[experiments/efi-make/managed-legacy-pic.mk](../../experiments/efi-make/managed-legacy-pic.mk)、[experiments/efi-make/managed-legacy-progress.mk](../../experiments/efi-make/managed-legacy-progress.mk)、[experiments/efi-make/managed-native-pf.mk](../../experiments/efi-make/managed-native-pf.mk)、[experiments/efi-make/managed-pic04-progress.mk](../../experiments/efi-make/managed-pic04-progress.mk)、[experiments/efi-make/managed-pic04.mk](../../experiments/efi-make/managed-pic04.mk)、[experiments/efi-make/managed-resume-probe.mk](../../experiments/efi-make/managed-resume-probe.mk)、[experiments/efi-make/managed-shell-probe.mk](../../experiments/efi-make/managed-shell-probe.mk)、[experiments/efi-make/managed-terminal.mk](../../experiments/efi-make/managed-terminal.mk)、[experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 0 | — | 待语义审查 |
| [hv/linux_acpi_install.c](../../hv/linux_acpi_install.c) | 29 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_acpi_install.h](../../hv/linux_acpi_install.h) | 13 | linux | 未见显式文件名 | 3 | — | 明确能力缺口 |
| [krnl/linux_acpi_reduced.asl](../../krnl/linux_acpi_reduced.asl) | 23 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_acpi_reduced.c](../../hv/linux_acpi_reduced.c) | 21 | linux | 未见显式文件名 | 0 | — | 文本组合 |
| [hv/linux_acpi_reduced.h](../../hv/linux_acpi_reduced.h) | 9 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [krnl/linux_acpi_reduced_contract.txt](../../krnl/linux_acpi_reduced_contract.txt) | 24 | 文档/契约 | 未见显式文件名 | 0 | — | 明确能力缺口 |
| [hv/linux_acpi_reduced_dsdt.inc](../../hv/linux_acpi_reduced_dsdt.inc) | 2 | linux | 未见显式文件名 | 1 | — | 待语义审查 |
| [hv/linux_acpi_reduced_install.c](../../hv/linux_acpi_reduced_install.c) | 27 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_acpi_reduced_install.h](../../hv/linux_acpi_reduced_install.h) | 13 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/linux_acpi_topology.c](../../hv/linux_acpi_topology.c) | 62 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_acpi_topology.h](../../hv/linux_acpi_topology.h) | 20 | linux | 未见显式文件名 | 4 | — | 明确能力缺口 |
| [krnl/linux_acpi_topology_contract.txt](../../krnl/linux_acpi_topology_contract.txt) | 22 | 文档/契约 | 未见显式文件名 | 0 | — | 明确能力缺口 |
| [hv/linux_apic_dispatch.c](../../hv/linux_apic_dispatch.c) | 47 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_apic_dispatch.h](../../hv/linux_apic_dispatch.h) | 19 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [krnl/linux_apic_dispatch_contract.txt](../../krnl/linux_apic_dispatch_contract.txt) | 54 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_apic_mmio.c](../../hv/linux_apic_mmio.c) | 31 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_apic_mmio.h](../../hv/linux_apic_mmio.h) | 22 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [krnl/linux_apic_mmio_contract.txt](../../krnl/linux_apic_mmio_contract.txt) | 26 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_apic_msr.c](../../hv/linux_apic_msr.c) | 38 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_apic_msr.h](../../hv/linux_apic_msr.h) | 33 | linux | 未见显式文件名 | 5 | — | 待语义审查 |
| [krnl/linux_apic_msr_contract.txt](../../krnl/linux_apic_msr_contract.txt) | 44 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_boot.c](../../hv/linux_boot.c) | 68 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_boot.h](../../hv/linux_boot.h) | 18 | linux | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/linux_clock_diag.h](../../hv/linux_clock_diag.h) | 17 | linux | [experiments/efi-make/managed-clock.mk](../../experiments/efi-make/managed-clock.mk) | 2 | — | 待语义审查 |
| [krnl/linux_clock_dispatch_contract.txt](../../krnl/linux_clock_dispatch_contract.txt) | 33 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_clock_slice.h](../../hv/linux_clock_slice.h) | 11 | linux | [experiments/efi-make/managed-clock.mk](../../experiments/efi-make/managed-clock.mk) | 3 | — | 待语义审查 |
| [hv/linux_cpu_commit.c](../../hv/linux_cpu_commit.c) | 13 | linux | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [hv/linux_cpu_commit.h](../../hv/linux_cpu_commit.h) | 7 | linux | 未见显式文件名 | 12 | — | 待语义审查 |
| [hv/linux_cpu_profile.c](../../hv/linux_cpu_profile.c) | 18 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_cpu_profile.h](../../hv/linux_cpu_profile.h) | 14 | linux | 未见显式文件名 | 6 | — | 待语义审查 |
| [krnl/linux_cpu_profile_contract.txt](../../krnl/linux_cpu_profile_contract.txt) | 28 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_cpu_v7.c](../../hv/linux_cpu_v7.c) | 209 | linux | [experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk) | 0 | — | 固定输入诊断 |
| [hv/linux_cpu_v8.c](../../hv/linux_cpu_v8.c) | 209 | linux | [experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk) | 0 | — | 固定输入诊断 |
| [hv/linux_cr_recovery.c](../../hv/linux_cr_recovery.c) | 135 | linux | [experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk) | 0 | — | 固定输入诊断 |
| [hv/linux_debug_disabled.c](../../hv/linux_debug_disabled.c) | 32 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_debug_disabled.h](../../hv/linux_debug_disabled.h) | 7 | linux | 未见显式文件名 | 2 | — | 待语义审查 |
| [krnl/linux_debug_disabled_contract.txt](../../krnl/linux_debug_disabled_contract.txt) | 9 | 文档/契约 | 未见显式文件名 | 0 | — | 明确能力缺口 |
| [hv/linux_disabled_apic.c](../../hv/linux_disabled_apic.c) | 8 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_disabled_apic.h](../../hv/linux_disabled_apic.h) | 8 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [krnl/linux_disabled_apic_contract.txt](../../krnl/linux_disabled_apic_contract.txt) | 24 | 文档/契约 | 未见显式文件名 | 0 | — | 明确能力缺口 |
| [hv/linux_efer_commit.c](../../hv/linux_efer_commit.c) | 19 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_efer_commit.h](../../hv/linux_efer_commit.h) | 12 | linux | 未见显式文件名 | 9 | — | 待语义审查 |
| [hv/linux_efer_v9.c](../../hv/linux_efer_v9.c) | 223 | linux | [experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk) | 0 | — | 固定输入诊断 |
| [hv/linux_ept_probe.c](../../hv/linux_ept_probe.c) | 141 | linux | 未见显式文件名 | 0 | — | 地址常量条件 |
| [hv/linux_ept_probe.h](../../hv/linux_ept_probe.h) | 24 | linux | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/linux_ept_probe_guest.S](../../hv/linux_ept_probe_guest.S) | 31 | linux | [experiments/efi-make/managed-ept-probe.mk](../../experiments/efi-make/managed-ept-probe.mk) | 0 | — | 待语义审查 |
| [hv/linux_ept_probe_startup.c](../../hv/linux_ept_probe_startup.c) | 27 | linux | [experiments/efi-make/managed-ept-probe.mk](../../experiments/efi-make/managed-ept-probe.mk) | 0 | — | 待语义审查 |
| [hv/linux_external_irq.c](../../hv/linux_external_irq.c) | 43 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/linux_external_irq.h](../../hv/linux_external_irq.h) | 29 | linux | 未见显式文件名 | 12 | — | 待语义审查 |
| [krnl/linux_external_irq_contract.txt](../../krnl/linux_external_irq_contract.txt) | 22 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_feature_control.c](../../hv/linux_feature_control.c) | 9 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_feature_control.h](../../hv/linux_feature_control.h) | 6 | linux | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/linux_first_exit_recovery.c](../../hv/linux_first_exit_recovery.c) | 81 | linux | 未见显式文件名 | 0 | — | 固定输入诊断 |
| [hv/linux_gs_commit.c](../../hv/linux_gs_commit.c) | 12 | linux | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [hv/linux_gs_commit.h](../../hv/linux_gs_commit.h) | 8 | linux | 未见显式文件名 | 13 | — | 待语义审查 |
| [hv/linux_gs_v6.c](../../hv/linux_gs_v6.c) | 184 | linux | [experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk) | 0 | — | 固定输入诊断 |
| [hv/linux_guest_dispatch.c](../../hv/linux_guest_dispatch.c) | 464 | linux | 未见显式文件名 | 17 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/linux_guest_dispatch.h](../../hv/linux_guest_dispatch.h) | 100 | linux | 未见显式文件名 | 12 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/linux_guest_irq_adapter.c](../../hv/linux_guest_irq_adapter.c) | 34 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_guest_irq_adapter.h](../../hv/linux_guest_irq_adapter.h) | 30 | linux | 未见显式文件名 | 6 | — | 待语义审查 |
| [krnl/linux_guest_irq_adapter_contract.txt](../../krnl/linux_guest_irq_adapter_contract.txt) | 20 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_guest_irq_glue.c](../../hv/linux_guest_irq_glue.c) | 34 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_guest_irq_glue.h](../../hv/linux_guest_irq_glue.h) | 11 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/linux_guest_manager.c](../../hv/linux_guest_manager.c) | 180 | linux | 未见显式文件名 | 0 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/linux_guest_manager.h](../../hv/linux_guest_manager.h) | 26 | linux | 未见显式文件名 | 13 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/linux_guest_memory.c](../../hv/linux_guest_memory.c) | 83 | linux | 未见显式文件名 | 2 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/linux_guest_memory.h](../../hv/linux_guest_memory.h) | 30 | linux | 未见显式文件名 | 17 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/linux_guest_role_binding.c](../../hv/linux_guest_role_binding.c) | 66 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_guest_role_binding.h](../../hv/linux_guest_role_binding.h) | 30 | linux | 未见显式文件名 | 1 | — | 待语义审查 |
| [hv/linux_guest_session.c](../../hv/linux_guest_session.c) | 134 | linux | [experiments/efi-make/managed-clock.mk](../../experiments/efi-make/managed-clock.mk) | 0 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/linux_guest_session.h](../../hv/linux_guest_session.h) | 78 | linux | 未见显式文件名 | 24 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/linux_guest_snapshot.c](../../hv/linux_guest_snapshot.c) | 46 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_guest_snapshot.h](../../hv/linux_guest_snapshot.h) | 9 | linux | 未见显式文件名 | 7 | — | 待语义审查 |
| [hv/linux_guest_startup.c](../../hv/linux_guest_startup.c) | 102 | linux | [experiments/efi-make/managed-apic-profile.mk](../../experiments/efi-make/managed-apic-profile.mk)、[experiments/efi-make/managed-baseline.mk](../../experiments/efi-make/managed-baseline.mk)、[experiments/efi-make/managed-diagnostic-pf.mk](../../experiments/efi-make/managed-diagnostic-pf.mk)、[experiments/efi-make/managed-guest.mk](../../experiments/efi-make/managed-guest.mk)、[experiments/efi-make/managed-host-clock.mk](../../experiments/efi-make/managed-host-clock.mk)、[experiments/efi-make/managed-legacy-pic.mk](../../experiments/efi-make/managed-legacy-pic.mk)、[experiments/efi-make/managed-legacy-progress.mk](../../experiments/efi-make/managed-legacy-progress.mk)、[experiments/efi-make/managed-native-pf.mk](../../experiments/efi-make/managed-native-pf.mk)、[experiments/efi-make/managed-pic04-progress.mk](../../experiments/efi-make/managed-pic04-progress.mk)、[experiments/efi-make/managed-pic04.mk](../../experiments/efi-make/managed-pic04.mk) | 0 | 已合并到 hv 正式实现 | 待语义审查 |
| [hv/linux_high_pf.c](../../hv/linux_high_pf.c) | 18 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_high_pf.h](../../hv/linux_high_pf.h) | 10 | linux | 未见显式文件名 | 7 | — | 待语义审查 |
| [krnl/linux_high_pf_contract.txt](../../krnl/linux_high_pf_contract.txt) | 5 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_high_pf_data.c](../../hv/linux_high_pf_data.c) | 5 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_high_pf_data.h](../../hv/linux_high_pf_data.h) | 8 | linux | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/linux_high_pf_nx.c](../../hv/linux_high_pf_nx.c) | 341 | linux | [experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk) | 0 | — | 固定输入诊断 |
| [krnl/linux_high_pf_nx_contract.txt](../../krnl/linux_high_pf_nx_contract.txt) | 3 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_high_pf_v12.c](../../hv/linux_high_pf_v12.c) | 340 | linux | [experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk) | 0 | — | 固定输入诊断 |
| [hv/linux_host_clock.c](../../hv/linux_host_clock.c) | 36 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_host_clock.h](../../hv/linux_host_clock.h) | 22 | linux | 未见显式文件名 | 6 | — | 待语义审查 |
| [hv/linux_host_clock_hv.c](../../hv/linux_host_clock_hv.c) | 23 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/linux_host_clock_hv.h](../../hv/linux_host_clock_hv.h) | 9 | linux | 未见显式文件名 | 8 | — | 待语义审查 |
| [hv/linux_host_clock_native.c](../../hv/linux_host_clock_native.c) | 119 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/linux_host_clock_runtime.c](../../hv/linux_host_clock_runtime.c) | 22 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_host_clock_runtime.h](../../hv/linux_host_clock_runtime.h) | 12 | linux | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/linux_host_clock_source.c](../../hv/linux_host_clock_source.c) | 10 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_host_clock_source.h](../../hv/linux_host_clock_source.h) | 10 | linux | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/linux_host_tsc_cpuid.c](../../hv/linux_host_tsc_cpuid.c) | 19 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_host_tsc_cpuid.h](../../hv/linux_host_tsc_cpuid.h) | 8 | linux | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/linux_i8042_absent.c](../../hv/linux_i8042_absent.c) | 9 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_i8042_absent.h](../../hv/linux_i8042_absent.h) | 10 | linux | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/linux_idle_pit.c](../../hv/linux_idle_pit.c) | 15 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_idle_pit.h](../../hv/linux_idle_pit.h) | 7 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/linux_int3.c](../../hv/linux_int3.c) | 61 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_int3.h](../../hv/linux_int3.h) | 9 | linux | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/linux_invlpg.c](../../hv/linux_invlpg.c) | 21 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_invlpg.h](../../hv/linux_invlpg.h) | 6 | linux | 未见显式文件名 | 3 | — | 待语义审查 |
| [krnl/linux_invlpg_contract.txt](../../krnl/linux_invlpg_contract.txt) | 8 | 文档/契约 | 未见显式文件名 | 0 | — | 明确能力缺口 |
| [hv/linux_ioapic_mmio.c](../../hv/linux_ioapic_mmio.c) | 24 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_ioapic_mmio.h](../../hv/linux_ioapic_mmio.h) | 14 | linux | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/linux_irq_adapter.c](../../hv/linux_irq_adapter.c) | 36 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_irq_adapter.h](../../hv/linux_irq_adapter.h) | 33 | linux | 未见显式文件名 | 3 | — | 待语义审查 |
| [krnl/linux_irq_adapter_contract.txt](../../krnl/linux_irq_adapter_contract.txt) | 20 | 文档/契约 | 未见显式文件名 | 0 | — | 明确能力缺口 |
| [hv/linux_irq_glue.c](../../hv/linux_irq_glue.c) | 34 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_irq_glue.h](../../hv/linux_irq_glue.h) | 15 | linux | 未见显式文件名 | 5 | — | 待语义审查 |
| [krnl/linux_irq_glue_contract.txt](../../krnl/linux_irq_glue_contract.txt) | 49 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_microcode_model.c](../../hv/linux_microcode_model.c) | 19 | linux | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [hv/linux_microcode_model.h](../../hv/linux_microcode_model.h) | 14 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/linux_misc_features.c](../../hv/linux_misc_features.c) | 11 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_misc_features.h](../../hv/linux_misc_features.h) | 5 | linux | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/linux_mmio_memory.c](../../hv/linux_mmio_memory.c) | 56 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_mmio_memory.h](../../hv/linux_mmio_memory.h) | 30 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [krnl/linux_mmio_memory_contract.txt](../../krnl/linux_mmio_memory_contract.txt) | 33 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_msr_bank.c](../../hv/linux_msr_bank.c) | 34 | linux | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [hv/linux_msr_bank.h](../../hv/linux_msr_bank.h) | 21 | linux | 未见显式文件名 | 4 | — | 明确能力缺口 |
| [hv/linux_msr_gp.c](../../hv/linux_msr_gp.c) | 61 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_msr_gp.h](../../hv/linux_msr_gp.h) | 9 | linux | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/linux_nonpresent_pf.c](../../hv/linux_nonpresent_pf.c) | 91 | linux | 未见显式文件名 | 1 | — | 待语义审查 |
| [hv/linux_nonpresent_pf.h](../../hv/linux_nonpresent_pf.h) | 22 | linux | 未见显式文件名 | 6 | — | 待语义审查 |
| [krnl/linux_nonpresent_pf_contract.txt](../../krnl/linux_nonpresent_pf_contract.txt) | 40 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_pause.c](../../hv/linux_pause.c) | 13 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_pause.h](../../hv/linux_pause.h) | 5 | linux | 未见显式文件名 | 2 | — | 待语义审查 |
| [krnl/linux_pause_contract.txt](../../krnl/linux_pause_contract.txt) | 6 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_pf_diag_v10.c](../../hv/linux_pf_diag_v10.c) | 264 | linux | [experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk) | 0 | — | 固定输入诊断 |
| [hv/linux_pf_diag_v11.c](../../hv/linux_pf_diag_v11.c) | 288 | linux | [experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk) | 0 | — | 固定输入诊断 |
| [hv/linux_pf_diag_v4.c](../../hv/linux_pf_diag_v4.c) | 171 | linux | [experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk) | 0 | — | 固定输入诊断 |
| [hv/linux_pf_diagnostic.c](../../hv/linux_pf_diagnostic.c) | 77 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_pf_diagnostic.h](../../hv/linux_pf_diagnostic.h) | 16 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/linux_pf_guard.c](../../hv/linux_pf_guard.c) | 21 | linux | 未见显式文件名 | 0 | — | 地址常量条件 |
| [hv/linux_pf_guard.h](../../hv/linux_pf_guard.h) | 12 | linux | 未见显式文件名 | 17 | — | 待语义审查 |
| [hv/linux_pf_guard_v5.c](../../hv/linux_pf_guard_v5.c) | 22 | linux | 未见显式文件名 | 0 | — | 地址常量条件 |
| [hv/linux_pf_recovery.c](../../hv/linux_pf_recovery.c) | 161 | linux | [experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk) | 0 | — | 固定输入诊断 |
| [hv/linux_pf_v5.c](../../hv/linux_pf_v5.c) | 172 | linux | [experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk) | 0 | — | 固定输入诊断 |
| [hv/linux_pic04_domain.c](../../hv/linux_pic04_domain.c) | 113 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/linux_pic04_domain.h](../../hv/linux_pic04_domain.h) | 25 | linux | 未见显式文件名 | 7 | — | 待语义审查 |
| [hv/linux_pic04_idle.c](../../hv/linux_pic04_idle.c) | 21 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_pic04_idle.h](../../hv/linux_pic04_idle.h) | 9 | linux | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/linux_pic04_runtime.c](../../hv/linux_pic04_runtime.c) | 20 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/linux_pic04_runtime.h](../../hv/linux_pic04_runtime.h) | 13 | linux | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/linux_pic_mask.c](../../hv/linux_pic_mask.c) | 50 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/linux_pic_mask.h](../../hv/linux_pic_mask.h) | 13 | linux | 未见显式文件名 | 12 | — | 待语义审查 |
| [krnl/linux_pic_mask_contract.txt](../../krnl/linux_pic_mask_contract.txt) | 8 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_pit2.c](../../hv/linux_pit2.c) | 50 | linux | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [hv/linux_pit2.h](../../hv/linux_pit2.h) | 20 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [krnl/linux_pit2_contract.txt](../../krnl/linux_pit2_contract.txt) | 33 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_port80.c](../../hv/linux_port80.c) | 10 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/linux_port80.h](../../hv/linux_port80.h) | 8 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/linux_profile_activation.c](../../hv/linux_profile_activation.c) | 22 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_profile_activation.h](../../hv/linux_profile_activation.h) | 18 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [krnl/linux_profile_activation_contract.txt](../../krnl/linux_profile_activation_contract.txt) | 28 | 文档/契约 | 未见显式文件名 | 0 | — | 明确能力缺口 |
| [hv/linux_profile_gate.c](../../hv/linux_profile_gate.c) | 72 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/linux_profile_gate.h](../../hv/linux_profile_gate.h) | 15 | linux | 未见显式文件名 | 3 | — | 待语义审查 |
| [krnl/linux_profile_gate_contract.txt](../../krnl/linux_profile_gate_contract.txt) | 43 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_profile_prepare.c](../../hv/linux_profile_prepare.c) | 37 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_profile_prepare.h](../../hv/linux_profile_prepare.h) | 20 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [krnl/linux_profile_prepare_contract.txt](../../krnl/linux_profile_prepare_contract.txt) | 29 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_profile_service.c](../../hv/linux_profile_service.c) | 32 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_profile_service.h](../../hv/linux_profile_service.h) | 15 | linux | 未见显式文件名 | 3 | — | 待语义审查 |
| [krnl/linux_profile_service_contract.txt](../../krnl/linux_profile_service_contract.txt) | 28 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_progress_diag.c](../../hv/linux_progress_diag.c) | 32 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_progress_diag.h](../../hv/linux_progress_diag.h) | 12 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/linux_pt_diag.c](../../hv/linux_pt_diag.c) | 22 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_pt_diag.h](../../hv/linux_pt_diag.h) | 9 | linux | 未见显式文件名 | 9 | — | 待语义审查 |
| [hv/linux_pt_permissions.c](../../hv/linux_pt_permissions.c) | 13 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_pt_permissions.h](../../hv/linux_pt_permissions.h) | 9 | linux | 未见显式文件名 | 7 | — | 待语义审查 |
| [hv/linux_recovery_mem.c](../../hv/linux_recovery_mem.c) | 4 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_rtc.c](../../hv/linux_rtc.c) | 107 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/linux_rtc.h](../../hv/linux_rtc.h) | 9 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [krnl/linux_rtc_contract.txt](../../krnl/linux_rtc_contract.txt) | 8 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/linux_sysenter_contract.txt](../../krnl/linux_sysenter_contract.txt) | 6 | 文档/契约 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_sysenter_msr.c](../../hv/linux_sysenter_msr.c) | 18 | linux | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [hv/linux_sysenter_msr.h](../../hv/linux_sysenter_msr.h) | 11 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/linux_uart.c](../../hv/linux_uart.c) | 52 | linux | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-console.mk](../../experiments/efi-make/firmware-console.mk) | 0 | — | 明确能力缺口 |
| [hv/linux_uart.h](../../hv/linux_uart.h) | 31 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/linux_uart_host_only.c](../../hv/linux_uart_host_only.c) | 352 | linux | [experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk) | 0 | — | 固定输入诊断 |
| [hv/linux_uart_io.c](../../hv/linux_uart_io.c) | 12 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_uart_io.h](../../hv/linux_uart_io.h) | 10 | linux | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/linux_uart_model_io.c](../../hv/linux_uart_model_io.c) | 12 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/linux_uart_model_io.h](../../hv/linux_uart_model_io.h) | 10 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/linux_uart_runtime.c](../../hv/linux_uart_runtime.c) | 42 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/linux_uart_runtime.h](../../hv/linux_uart_runtime.h) | 25 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/linux_user_pf.c](../../hv/linux_user_pf.c) | 84 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_user_pf.h](../../hv/linux_user_pf.h) | 15 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/linux_vcpu_backend.c](../../hv/linux_vcpu_backend.c) | 154 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/linux_vcpu_backend.h](../../hv/linux_vcpu_backend.h) | 26 | linux | 未见显式文件名 | 24 | — | 待语义审查 |
| [hv/linux_vcpu_cr.c](../../hv/linux_vcpu_cr.c) | 21 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_vcpu_cr.h](../../hv/linux_vcpu_cr.h) | 20 | linux | 未见显式文件名 | 15 | — | 待语义审查 |
| [hv/linux_vcpu_event.c](../../hv/linux_vcpu_event.c) | 11 | linux | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/linux_vcpu_event.h](../../hv/linux_vcpu_event.h) | 12 | linux | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/linux_vcpu_host.c](../../hv/linux_vcpu_host.c) | 104 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 1 | [m2/platform/hv/linux_vcpu_host.c](../../m2/platform/hv/linux_vcpu_host.c) | 待语义审查 |
| [hv/linux_vcpu_host.h](../../hv/linux_vcpu_host.h) | 72 | linux | 未见显式文件名 | 4 | [m2/platform/hv/linux_vcpu_host.h](../../m2/platform/hv/linux_vcpu_host.h) | 待语义审查 |
| [hv/linux_vcpu_msr.c](../../hv/linux_vcpu_msr.c) | 17 | linux | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [hv/linux_vcpu_msr.h](../../hv/linux_vcpu_msr.h) | 25 | linux | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/linux_vcpu_native.S](../../hv/linux_vcpu_native.S) | 227 | linux | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk)、[experiments/efi-make/firmware-probe.mk](../../experiments/efi-make/firmware-probe.mk)、[experiments/efi-make/managed-apic-profile.mk](../../experiments/efi-make/managed-apic-profile.mk)、[experiments/efi-make/managed-baseline.mk](../../experiments/efi-make/managed-baseline.mk)、[experiments/efi-make/managed-diagnostic-pf.mk](../../experiments/efi-make/managed-diagnostic-pf.mk)、[experiments/efi-make/managed-ept-probe.mk](../../experiments/efi-make/managed-ept-probe.mk)、[experiments/efi-make/managed-guest.mk](../../experiments/efi-make/managed-guest.mk)、[experiments/efi-make/managed-legacy-pic.mk](../../experiments/efi-make/managed-legacy-pic.mk)、[experiments/efi-make/managed-legacy-progress.mk](../../experiments/efi-make/managed-legacy-progress.mk)、[experiments/efi-make/managed-native-pf.mk](../../experiments/efi-make/managed-native-pf.mk)、[experiments/efi-make/managed-pic04-progress.mk](../../experiments/efi-make/managed-pic04-progress.mk)、[experiments/efi-make/managed-pic04.mk](../../experiments/efi-make/managed-pic04.mk) | 0 | — | OS 配置分支 |
| [hv/linux_vcpu_native.c](../../hv/linux_vcpu_native.c) | 124 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | 已合并到 hv 正式实现 | OS 配置分支 |
| [hv/linux_vcpu_native.h](../../hv/linux_vcpu_native.h) | 44 | linux | 未见显式文件名 | 26 | — | OS 配置分支 |
| [hv/linux_vcpu_policy.c](../../hv/linux_vcpu_policy.c) | 15 | linux | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [hv/linux_vcpu_policy.h](../../hv/linux_vcpu_policy.h) | 13 | linux | 未见显式文件名 | 9 | — | 待语义审查 |
| [hv/linux_vcpu_prepare.c](../../hv/linux_vcpu_prepare.c) | 73 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 1 | — | 地址常量条件 |
| [hv/linux_vcpu_prepare.h](../../hv/linux_vcpu_prepare.h) | 44 | linux | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/linux_vcpu_state.c](../../hv/linux_vcpu_state.c) | 55 | linux | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/linux_vcpu_state.h](../../hv/linux_vcpu_state.h) | 46 | linux | 未见显式文件名 | 6 | — | OS 配置分支 |
| [krnl/main.cpp](../../krnl/main.cpp) | 198 | main.cpp | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/linux-first-exit-recovery.mk](../../experiments/efi-make/linux-first-exit-recovery.mk)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk)、[experiments/efi-make/firmware-managed.mk](../../experiments/efi-make/firmware-managed.mk)、[experiments/efi-make/firmware-probe.mk](../../experiments/efi-make/firmware-probe.mk)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile)、[experiments/efi-make/managed-apic-profile.mk](../../experiments/efi-make/managed-apic-profile.mk)、[experiments/efi-make/managed-baseline.mk](../../experiments/efi-make/managed-baseline.mk)、[experiments/efi-make/managed-diagnostic-pf.mk](../../experiments/efi-make/managed-diagnostic-pf.mk)、[experiments/efi-make/managed-ept-probe.mk](../../experiments/efi-make/managed-ept-probe.mk)、[experiments/efi-make/managed-guest.mk](../../experiments/efi-make/managed-guest.mk)、[experiments/efi-make/managed-host-clock.mk](../../experiments/efi-make/managed-host-clock.mk)、[experiments/efi-make/managed-legacy-pic.mk](../../experiments/efi-make/managed-legacy-pic.mk)、[experiments/efi-make/managed-legacy-progress.mk](../../experiments/efi-make/managed-legacy-progress.mk)、[experiments/efi-make/managed-native-pf.mk](../../experiments/efi-make/managed-native-pf.mk)、[experiments/efi-make/managed-pic04-progress.mk](../../experiments/efi-make/managed-pic04-progress.mk)、[experiments/efi-make/managed-pic04.mk](../../experiments/efi-make/managed-pic04.mk)、[experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 0 | — | 文本组合 |
| [hv/managed_host_context.h](../../hv/managed_host_context.h) | 27 | managed | 未见显式文件名 | 3 | — | 待语义审查 |
| [krnl/memory.c](../../krnl/memory.c) | 192 | memory.c | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk)、[experiments/efi-make/firmware-ovmf-irq.mk](../../experiments/efi-make/firmware-ovmf-irq.mk)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile)、[experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 0 | — | 待语义审查 |
| [krnl/memory.h](../../krnl/memory.h) | 29 | memory.h | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 48 | — | 待语义审查 |
| [hv/mmio_decode.c](../../hv/mmio_decode.c) | 94 | mmio | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/mmio_decode.h](../../hv/mmio_decode.h) | 23 | mmio | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/nested47a_successor_test.c](../../hv/nested47a_successor_test.c) | 122 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/nested_ad_maintenance.inc](../../hv/nested_ad_maintenance.inc) | 91 | nested | 未见显式文件名 | 1 | — | 待语义审查 |
| [hv/nested_atomic_catalog.c](../../hv/nested_atomic_catalog.c) | 156 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_atomic_catalog.h](../../hv/nested_atomic_catalog.h) | 73 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 5 | — | 待语义审查 |
| [hv/nested_atomic_catalog_l1.inc](../../hv/nested_atomic_catalog_l1.inc) | 31 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_atomic_catalog_l2.inc](../../hv/nested_atomic_catalog_l2.inc) | 162 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_atomic_catalog_review_test.c](../../hv/nested_atomic_catalog_review_test.c) | 314 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/nested_atomic_catalog_test.c](../../hv/nested_atomic_catalog_test.c) | 265 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/tests/nested_atomic_dispatch_review_test.c](../../hv/tests/nested_atomic_dispatch_review_test.c) | 41 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/tests/nested_atomic_fixture_review_test.c](../../hv/tests/nested_atomic_fixture_review_test.c) | 38 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/nested_atomic_gigapage_l2.inc](../../hv/nested_atomic_gigapage_l2.inc) | 303 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_atomic_gigapage_runtime.inc](../../hv/nested_atomic_gigapage_runtime.inc) | 428 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_atomic_largepage_l2.inc](../../hv/nested_atomic_largepage_l2.inc) | 294 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_atomic_largepage_runtime.inc](../../hv/nested_atomic_largepage_runtime.inc) | 422 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_atomic_memory.c](../../hv/nested_atomic_memory.c) | 228 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_atomic_memory.h](../../hv/nested_atomic_memory.h) | 51 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 10 | — | 待语义审查 |
| [hv/nested_atomic_multiround.c](../../hv/nested_atomic_multiround.c) | 166 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_atomic_multiround.h](../../hv/nested_atomic_multiround.h) | 20 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 5 | — | 待语义审查 |
| [hv/nested_atomic_multiround_l1.inc](../../hv/nested_atomic_multiround_l1.inc) | 37 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_atomic_multiround_l2.inc](../../hv/nested_atomic_multiround_l2.inc) | 271 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_atomic_multiround_runtime.inc](../../hv/nested_atomic_multiround_runtime.inc) | 392 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_atomic_retrack.c](../../hv/nested_atomic_retrack.c) | 144 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_atomic_retrack.h](../../hv/nested_atomic_retrack.h) | 37 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 5 | — | 待语义审查 |
| [hv/nested_atomic_retrack_fault_test.c](../../hv/nested_atomic_retrack_fault_test.c) | 18 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/nested_atomic_retrack_l1.inc](../../hv/nested_atomic_retrack_l1.inc) | 37 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_atomic_retrack_l2.inc](../../hv/nested_atomic_retrack_l2.inc) | 194 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_atomic_retrack_runtime.inc](../../hv/nested_atomic_retrack_runtime.inc) | 291 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_atomic_runtime.inc](../../hv/nested_atomic_runtime.inc) | 178 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_atomic_uc_bootstrap.inc](../../hv/nested_atomic_uc_bootstrap.inc) | 230 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_atomic_uc_provision.c](../../hv/nested_atomic_uc_provision.c) | 68 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_atomic_uc_provision.h](../../hv/nested_atomic_uc_provision.h) | 65 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 2 | — | 待语义审查 |
| [hv/nested_atomic_uc_runtime.inc](../../hv/nested_atomic_uc_runtime.inc) | 398 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 文本组合 |
| [hv/nested_atomic_wb_review_test.c](../../hv/nested_atomic_wb_review_test.c) | 185 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/nested_context_runtime.inc](../../hv/nested_context_runtime.inc) | 70 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_context_transactions_test.c](../../hv/nested_context_transactions_test.c) | 224 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/nested_domain.c](../../hv/nested_domain.c) | 192 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_domain.h](../../hv/nested_domain.h) | 93 | nested | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/nested_domain_dispatch.c](../../hv/nested_domain_dispatch.c) | 378 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_domain_dispatch.h](../../hv/nested_domain_dispatch.h) | 105 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 5 | — | 待语义审查 |
| [hv/nested_domain_memory.c](../../hv/nested_domain_memory.c) | 391 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_domain_memory.h](../../hv/nested_domain_memory.h) | 53 | nested | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/nested_ept.c](../../hv/nested_ept.c) | 177 | nested | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_ept.h](../../hv/nested_ept.h) | 90 | nested | 未见显式文件名 | 13 | — | 待语义审查 |
| [hv/nested_ept_ad.c](../../hv/nested_ept_ad.c) | 56 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_ept_ad.h](../../hv/nested_ept_ad.h) | 46 | nested | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/nested_ept_ad_adapter.inc](../../hv/nested_ept_ad_adapter.inc) | 27 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_ad_context_adapter.inc](../../hv/nested_ept_ad_context_adapter.inc) | 24 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_ad_context_hw.c](../../hv/nested_ept_ad_context_hw.c) | 40 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_ept_ad_context_hw.h](../../hv/nested_ept_ad_context_hw.h) | 7 | nested | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/nested_ept_ad_context_init.inc](../../hv/nested_ept_ad_context_init.inc) | 33 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_ad_context_l1.inc](../../hv/nested_ept_ad_context_l1.inc) | 94 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_ad_context_l2.inc](../../hv/nested_ept_ad_context_l2.inc) | 12 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_ad_fail_adapter.inc](../../hv/nested_ept_ad_fail_adapter.inc) | 32 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_ad_fail_init.inc](../../hv/nested_ept_ad_fail_init.inc) | 26 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_ad_fail_l1.inc](../../hv/nested_ept_ad_fail_l1.inc) | 102 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_ad_fail_l2.inc](../../hv/nested_ept_ad_fail_l2.inc) | 17 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_ad_hw.c](../../hv/nested_ept_ad_hw.c) | 88 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_ept_ad_hw.h](../../hv/nested_ept_ad_hw.h) | 15 | nested | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/nested_ept_ad_init.inc](../../hv/nested_ept_ad_init.inc) | 26 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_ad_l1.inc](../../hv/nested_ept_ad_l1.inc) | 89 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_ad_l2.inc](../../hv/nested_ept_ad_l2.inc) | 25 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_ad_mode_adapter.inc](../../hv/nested_ept_ad_mode_adapter.inc) | 26 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_ad_mode_init.inc](../../hv/nested_ept_ad_mode_init.inc) | 26 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_ad_mode_l1.inc](../../hv/nested_ept_ad_mode_l1.inc) | 103 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_ad_mode_l2.inc](../../hv/nested_ept_ad_mode_l2.inc) | 12 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_atomic.c](../../hv/nested_ept_atomic.c) | 153 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_ept_atomic.h](../../hv/nested_ept_atomic.h) | 86 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 6 | — | 待语义审查 |
| [hv/nested_ept_atomic_format.h](../../hv/nested_ept_atomic_format.h) | 32 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 3 | — | 待语义审查 |
| [hv/nested_ept_atomic_lease.c](../../hv/nested_ept_atomic_lease.c) | 42 | nested | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/nested_ept_atomic_lease.h](../../hv/nested_ept_atomic_lease.h) | 22 | nested | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/nested_ept_context_adapter.inc](../../hv/nested_ept_context_adapter.inc) | 23 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_context_init.inc](../../hv/nested_ept_context_init.inc) | 33 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_context_invept.inc](../../hv/nested_ept_context_invept.inc) | 17 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 2 | — | 待语义审查 |
| [hv/nested_ept_context_l1.inc](../../hv/nested_ept_context_l1.inc) | 66 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_context_l2.inc](../../hv/nested_ept_context_l2.inc) | 9 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_contexts.c](../../hv/nested_ept_contexts.c) | 276 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_ept_contexts.h](../../hv/nested_ept_contexts.h) | 140 | nested | 未见显式文件名 | 12 | — | 待语义审查 |
| [hv/nested_ept_dynamic_adapter.inc](../../hv/nested_ept_dynamic_adapter.inc) | 23 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_dynamic_init.inc](../../hv/nested_ept_dynamic_init.inc) | 41 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_dynamic_l1.inc](../../hv/nested_ept_dynamic_l1.inc) | 66 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_dynamic_l2.inc](../../hv/nested_ept_dynamic_l2.inc) | 8 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_hw.c](../../hv/nested_ept_hw.c) | 54 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_ept_hw.h](../../hv/nested_ept_hw.h) | 14 | nested | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/nested_ept_large_adapter.inc](../../hv/nested_ept_large_adapter.inc) | 47 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_large_init.inc](../../hv/nested_ept_large_init.inc) | 28 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_large_l1.inc](../../hv/nested_ept_large_l1.inc) | 110 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_large_l2.inc](../../hv/nested_ept_large_l2.inc) | 23 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_map.c](../../hv/nested_ept_map.c) | 42 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_ept_map.h](../../hv/nested_ept_map.h) | 24 | nested | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/nested_ept_map_adapter.inc](../../hv/nested_ept_map_adapter.inc) | 30 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_map_hw.c](../../hv/nested_ept_map_hw.c) | 55 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_ept_map_hw.h](../../hv/nested_ept_map_hw.h) | 14 | nested | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/nested_ept_map_init.inc](../../hv/nested_ept_map_init.inc) | 31 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_map_l1.inc](../../hv/nested_ept_map_l1.inc) | 112 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_map_l2.inc](../../hv/nested_ept_map_l2.inc) | 23 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_misconfig_adapter.inc](../../hv/nested_ept_misconfig_adapter.inc) | 32 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_misconfig_init.inc](../../hv/nested_ept_misconfig_init.inc) | 30 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_misconfig_l1.inc](../../hv/nested_ept_misconfig_l1.inc) | 69 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_misconfig_l2.inc](../../hv/nested_ept_misconfig_l2.inc) | 22 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_sparse.c](../../hv/nested_ept_sparse.c) | 285 | nested | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_sparse.h](../../hv/nested_ept_sparse.h) | 100 | nested | 未见显式文件名 | 8 | — | 待语义审查 |
| [hv/nested_ept_sparse_adapter.inc](../../hv/nested_ept_sparse_adapter.inc) | 50 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_sparse_hw.c](../../hv/nested_ept_sparse_hw.c) | 102 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_ept_sparse_hw.h](../../hv/nested_ept_sparse_hw.h) | 21 | nested | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/nested_ept_sparse_init.inc](../../hv/nested_ept_sparse_init.inc) | 35 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_sparse_l1.inc](../../hv/nested_ept_sparse_l1.inc) | 112 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_ept_sparse_l2.inc](../../hv/nested_ept_sparse_l2.inc) | 36 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_event_l1.inc](../../hv/nested_event_l1.inc) | 129 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_event_l2.inc](../../hv/nested_event_l2.inc) | 65 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_events.c](../../hv/nested_events.c) | 59 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_events.h](../../hv/nested_events.h) | 51 | nested | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/nested_failure_attempt.inc](../../hv/nested_failure_attempt.inc) | 32 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_failure_handler.inc](../../hv/nested_failure_handler.inc) | 35 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_guest.c](../../hv/nested_guest.c) | 1549 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 明确能力缺口、文本组合 |
| [hv/nested_guest.h](../../hv/nested_guest.h) | 7 | nested | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/nested_host_state.c](../../hv/nested_host_state.c) | 51 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_host_state.h](../../hv/nested_host_state.h) | 22 | nested | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/nested_kick.c](../../hv/nested_kick.c) | 50 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_kick.h](../../hv/nested_kick.h) | 16 | nested | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/nested_local_invept.c](../../hv/nested_local_invept.c) | 34 | nested | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_local_invept.h](../../hv/nested_local_invept.h) | 27 | nested | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/nested_local_runtime.inc](../../hv/nested_local_runtime.inc) | 46 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_memory_adapter.inc](../../hv/nested_memory_adapter.inc) | 31 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_memory_init.inc](../../hv/nested_memory_init.inc) | 26 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_memory_l1.inc](../../hv/nested_memory_l1.inc) | 15 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_memory_l2.inc](../../hv/nested_memory_l2.inc) | 14 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_memory_type.c](../../hv/nested_memory_type.c) | 52 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_memory_type.h](../../hv/nested_memory_type.h) | 44 | nested | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/nested_operand.c](../../hv/nested_operand.c) | 146 | nested | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | OS 配置分支 |
| [hv/nested_operand.h](../../hv/nested_operand.h) | 35 | nested | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/nested_owner_ad.c](../../hv/nested_owner_ad.c) | 192 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_owner_ad.h](../../hv/nested_owner_ad.h) | 45 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 4 | — | 待语义审查 |
| [hv/nested_owner_atomic.c](../../hv/nested_owner_atomic.c) | 140 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_owner_atomic.h](../../hv/nested_owner_atomic.h) | 64 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 14 | — | 待语义审查 |
| [hv/nested_owner_atomic_maintenance.c](../../hv/nested_owner_atomic_maintenance.c) | 181 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_owner_atomic_maintenance.h](../../hv/nested_owner_atomic_maintenance.h) | 44 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 2 | — | 待语义审查 |
| [hv/nested_owner_atomic_maintenance_test.c](../../hv/nested_owner_atomic_maintenance_test.c) | 295 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/tests/nested_owner_atomic_review_test.c](../../hv/tests/nested_owner_atomic_review_test.c) | 310 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/nested_owner_catalog.inc](../../hv/nested_owner_catalog.inc) | 126 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_owner_context_l1.inc](../../hv/nested_owner_context_l1.inc) | 71 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_owner_dynamic_typed.c](../../hv/nested_owner_dynamic_typed.c) | 72 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 文本组合 |
| [hv/nested_owner_dynamic_typed.h](../../hv/nested_owner_dynamic_typed.h) | 45 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 7 | — | 待语义审查 |
| [hv/nested_owner_pool.c](../../hv/nested_owner_pool.c) | 61 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_owner_pool.h](../../hv/nested_owner_pool.h) | 39 | nested | 未见显式文件名 | 10 | — | 待语义审查 |
| [hv/nested_owner_source_replace.c](../../hv/nested_owner_source_replace.c) | 251 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_owner_source_replace.h](../../hv/nested_owner_source_replace.h) | 76 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 3 | — | 待语义审查 |
| [hv/nested_owner_sparse.c](../../hv/nested_owner_sparse.c) | 242 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_owner_sparse.h](../../hv/nested_owner_sparse.h) | 73 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 13 | — | 待语义审查 |
| [hv/nested_owner_typed.c](../../hv/nested_owner_typed.c) | 111 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_owner_typed.h](../../hv/nested_owner_typed.h) | 38 | nested | 未见显式文件名 | 8 | — | 待语义审查 |
| [hv/nested_parallel.c](../../hv/nested_parallel.c) | 63 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_parallel.h](../../hv/nested_parallel.h) | 107 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 8 | — | 待语义审查 |
| [hv/nested_parallel_l2.inc](../../hv/nested_parallel_l2.inc) | 97 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_payload.inc](../../hv/nested_payload.inc) | 563 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 文本组合 |
| [hv/nested_pf_route_adapter.inc](../../hv/nested_pf_route_adapter.inc) | 63 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_pf_route_l1.inc](../../hv/nested_pf_route_l1.inc) | 105 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_pf_route_l2.inc](../../hv/nested_pf_route_l2.inc) | 80 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_profile.c](../../hv/nested_profile.c) | 126 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_profile.h](../../hv/nested_profile.h) | 57 | nested | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/nested_reclaim_runtime.inc](../../hv/nested_reclaim_runtime.inc) | 71 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_root_catalog.c](../../hv/nested_root_catalog.c) | 269 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_root_catalog.h](../../hv/nested_root_catalog.h) | 161 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 9 | — | 待语义审查 |
| [hv/nested_root_catalog_concurrent_review_test.c](../../hv/nested_root_catalog_concurrent_review_test.c) | 77 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/nested_root_catalog_registry_review_test.c](../../hv/nested_root_catalog_registry_review_test.c) | 65 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/nested_root_catalog_registry_test.c](../../hv/nested_root_catalog_registry_test.c) | 80 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/nested_root_catalog_review_test.c](../../hv/nested_root_catalog_review_test.c) | 201 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/nested_root_catalog_test.c](../../hv/nested_root_catalog_test.c) | 137 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/nested_source_repeat_fixture.c](../../hv/nested_source_repeat_fixture.c) | 218 | nested | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/nested_source_repeat_fixture.h](../../hv/nested_source_repeat_fixture.h) | 46 | nested | 未见显式文件名 | 1 | — | 待语义审查 |
| [hv/nested_source_replace_chain.c](../../hv/nested_source_replace_chain.c) | 158 | nested | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/nested_source_replace_chain.h](../../hv/nested_source_replace_chain.h) | 33 | nested | 未见显式文件名 | 1 | — | 待语义审查 |
| [hv/nested_source_replace_fixture.c](../../hv/nested_source_replace_fixture.c) | 173 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_source_replace_fixture.h](../../hv/nested_source_replace_fixture.h) | 59 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 2 | — | 待语义审查 |
| [hv/nested_source_replace_l1.inc](../../hv/nested_source_replace_l1.inc) | 38 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_source_replace_l2.inc](../../hv/nested_source_replace_l2.inc) | 239 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_source_replace_memory.c](../../hv/nested_source_replace_memory.c) | 116 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_source_replace_memory.h](../../hv/nested_source_replace_memory.h) | 50 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 3 | — | 待语义审查 |
| [hv/nested_source_replace_round.c](../../hv/nested_source_replace_round.c) | 162 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_source_replace_round.h](../../hv/nested_source_replace_round.h) | 33 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 4 | — | 待语义审查 |
| [hv/nested_source_replace_runtime.inc](../../hv/nested_source_replace_runtime.inc) | 336 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_state_l1.inc](../../hv/nested_state_l1.inc) | 82 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_state_l2.inc](../../hv/nested_state_l2.inc) | 42 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_typed_context_maintenance.inc](../../hv/nested_typed_context_maintenance.inc) | 541 | nested | 未见显式文件名 | 1 | — | 待语义审查 |
| [hv/nested_typed_dynamic_l1.inc](../../hv/nested_typed_dynamic_l1.inc) | 32 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_typed_dynamic_l2.inc](../../hv/nested_typed_dynamic_l2.inc) | 163 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_typed_dynamic_maintenance.inc](../../hv/nested_typed_dynamic_maintenance.inc) | 816 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_typed_maintenance.inc](../../hv/nested_typed_maintenance.inc) | 315 | nested | 未见显式文件名 | 1 | — | 文本组合 |
| [hv/nested_uc_adapter.inc](../../hv/nested_uc_adapter.inc) | 34 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_uc_context_adapter.inc](../../hv/nested_uc_context_adapter.inc) | 27 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_uc_context_init.inc](../../hv/nested_uc_context_init.inc) | 40 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_uc_context_l1.inc](../../hv/nested_uc_context_l1.inc) | 87 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_uc_context_l2.inc](../../hv/nested_uc_context_l2.inc) | 20 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_uc_init.inc](../../hv/nested_uc_init.inc) | 33 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_uc_l1.inc](../../hv/nested_uc_l1.inc) | 57 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_uc_l2.inc](../../hv/nested_uc_l2.inc) | 20 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_uc_pat_adapter.inc](../../hv/nested_uc_pat_adapter.inc) | 26 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_uc_pat_init.inc](../../hv/nested_uc_pat_init.inc) | 26 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_uc_pat_l1.inc](../../hv/nested_uc_pat_l1.inc) | 58 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_uc_pat_l2.inc](../../hv/nested_uc_pat_l2.inc) | 35 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/nested_vcpu.h](../../hv/nested_vcpu.h) | 56 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 7 | — | 待语义审查 |
| [hv/nested_vcpu_entry.S](../../hv/nested_vcpu_entry.S) | 107 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_vcpu_policy.c](../../hv/nested_vcpu_policy.c) | 51 | nested | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/nested_vmx.c](../../hv/nested_vmx.c) | 213 | nested | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | OS 配置分支 |
| [hv/nested_vmx.h](../../hv/nested_vmx.h) | 45 | nested | 未见显式文件名 | 6 | — | 待语义审查 |
| [krnl/paging.c](../../krnl/paging.c) | 324 | paging.c | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 2 | — | 待语义审查 |
| [krnl/paging.h](../../krnl/paging.h) | 33 | paging.h | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 62 | — | 待语义审查 |
| [hv/pci_discovery.h](../../hv/pci_discovery.h) | 80 | pci | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/pci_dma_scope.h](../../hv/pci_dma_scope.h) | 24 | pci | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/pci_mmio_window.h](../../hv/pci_mmio_window.h) | 13 | pci | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/pci_passthrough.c](../../hv/pci_passthrough.c) | 940 | pci | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-persistent.mk](../../experiments/efi-make/firmware-persistent.mk) | 1 | — | 待语义审查 |
| [hv/pci_passthrough.h](../../hv/pci_passthrough.h) | 21 | pci | 未见显式文件名 | 1 | — | 待语义审查 |
| [hv/pci_pt_model.h](../../hv/pci_pt_model.h) | 57 | pci | 未见显式文件名 | 1 | — | 待语义审查 |
| [hv/pic0.c](../../hv/pic0.c) | 56 | pic0.c | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/pic0.h](../../hv/pic0.h) | 17 | pic0.h | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/pic0_glue.c](../../hv/pic0_glue.c) | 31 | pic0 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/pic0_glue.h](../../hv/pic0_glue.h) | 12 | pic0 | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/pic0_ports.c](../../hv/pic0_ports.c) | 43 | pic0 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/pic0_ports.h](../../hv/pic0_ports.h) | 9 | pic0 | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/pic_master_04.c](../../hv/pic_master_04.c) | 113 | pic | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | OS 配置分支 |
| [hv/pic_master_04.h](../../hv/pic_master_04.h) | 31 | pic | 未见显式文件名 | 5 | — | OS 配置分支 |
| [hv/pic_master_04_glue.c](../../hv/pic_master_04_glue.c) | 43 | pic | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/pic_master_04_glue.h](../../hv/pic_master_04_glue.h) | 14 | pic | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/pit0.c](../../hv/pit0.c) | 90 | pit0.c | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/pit0.h](../../hv/pit0.h) | 14 | pit0.h | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/pit0_transaction.c](../../hv/pit0_transaction.c) | 14 | pit0 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/pit0_transaction.h](../../hv/pit0_transaction.h) | 9 | pit0 | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/ramfb_config.c](../../hv/ramfb_config.c) | 13 | ramfb | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [hv/ramfb_config.h](../../hv/ramfb_config.h) | 15 | ramfb | 未见显式文件名 | 2 | — | 待语义审查 |
| [krnl/ring3.c](../../krnl/ring3.c) | 260 | ring3.c | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-managed.mk](../../experiments/efi-make/firmware-managed.mk)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile)、[experiments/efi-make/managed-terminal.mk](../../experiments/efi-make/managed-terminal.mk) | 1 | — | OS 配置分支 |
| [krnl/ring3.h](../../krnl/ring3.h) | 9 | ring3.h | 未见显式文件名 | 4 | — | 待语义审查 |
| [krnl/runtime.c](../../krnl/runtime.c) | 124 | runtime.c | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-console.mk](../../experiments/efi-make/firmware-console.mk)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile)、[experiments/efi-make/managed-terminal.mk](../../experiments/efi-make/managed-terminal.mk) | 1 | — | 待语义审查 |
| [krnl/shootdown.c](../../krnl/shootdown.c) | 57 | shootdown.c | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/shootdown.h](../../krnl/shootdown.h) | 31 | shootdown.h | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/simple_guest.c](../../hv/simple_guest.c) | 218 | simple | [experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 0 | — | 待语义审查 |
| [hv/simple_guest.h](../../hv/simple_guest.h) | 85 | simple | [experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 12 | — | 待语义审查 |
| [hv/simple_guest_dispatch.c](../../hv/simple_guest_dispatch.c) | 22 | simple | [experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 0 | — | 待语义审查 |
| [hv/simple_guest_image.c](../../hv/simple_guest_image.c) | 64 | simple | [experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 1 | — | 待语义审查 |
| [hv/simple_guest_io.c](../../hv/simple_guest_io.c) | 31 | simple | [experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 0 | — | 待语义审查 |
| [hv/simple_guest_memory.c](../../hv/simple_guest_memory.c) | 85 | simple | [experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 0 | — | 待语义审查 |
| [krnl/smp.c](../../krnl/smp.c) | 670 | smp.c | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 文本组合 |
| [krnl/smp.h](../../krnl/smp.h) | 5 | smp.h | 未见显式文件名 | 2 | — | 待语义审查 |
| [krnl/smp_acpi.c](../../krnl/smp_acpi.c) | 160 | smp | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/smp_acpi.h](../../krnl/smp_acpi.h) | 42 | smp | 未见显式文件名 | 6 | — | 待语义审查 |
| [krnl/smp_boot_platform.inc](../../krnl/smp_boot_platform.inc) | 93 | smp | 未见显式文件名 | 1 | — | 待语义审查 |
| [krnl/smp_cache_transition.inc](../../krnl/smp_cache_transition.inc) | 51 | smp | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [krnl/smp_cpu.c](../../krnl/smp_cpu.c) | 151 | smp | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/smp_cpu.h](../../krnl/smp_cpu.h) | 39 | smp | 未见显式文件名 | 3 | — | 待语义审查 |
| [krnl/smp_entry.S](../../krnl/smp_entry.S) | 277 | smp | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/smp_ept.c](../../krnl/smp_ept.c) | 120 | smp | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/smp_ept.h](../../krnl/smp_ept.h) | 21 | smp | 未见显式文件名 | 3 | — | 待语义审查 |
| [krnl/smp_guest.c](../../krnl/smp_guest.c) | 220 | smp | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/smp_guest.h](../../krnl/smp_guest.h) | 66 | smp | 未见显式文件名 | 4 | — | 待语义审查 |
| [krnl/smp_guest_entry.S](../../krnl/smp_guest_entry.S) | 180 | smp | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/smp_nested.inc](../../krnl/smp_nested.inc) | 659 | smp | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 文本组合 |
| [krnl/smp_vmx.c](../../krnl/smp_vmx.c) | 114 | smp | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/smp_vmx.h](../../krnl/smp_vmx.h) | 37 | smp | 未见显式文件名 | 4 | — | 待语义审查 |
| [krnl/tests/ad_entry_merge.c](../../krnl/tests/ad_entry_merge.c) | 69 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/ad_updater_gate.c](../../krnl/tests/ad_updater_gate.c) | 69 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/ata_piix_dma.c](../../krnl/tests/ata_piix_dma.c) | 61 | 测试 | 未见显式文件名 | 0 | — | 文本组合 |
| [krnl/tests/boot_info.c](../../krnl/tests/boot_info.c) | 97 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/boot_info.sh](../../krnl/tests/boot_info.sh) | 6 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/cache_ept_alias.c](../../krnl/tests/cache_ept_alias.c) | 70 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/cache_lease_contexts.c](../../krnl/tests/cache_lease_contexts.c) | 143 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/cache_lease_refs.c](../../krnl/tests/cache_lease_refs.c) | 58 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/cache_mp_transition.c](../../krnl/tests/cache_mp_transition.c) | 83 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/cache_page.c](../../krnl/tests/cache_page.c) | 194 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/cache_rendezvous.c](../../krnl/tests/cache_rendezvous.c) | 80 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/domain_typed_alias_plan.c](../../krnl/tests/domain_typed_alias_plan.c) | 81 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/domain_typed_integration.c](../../krnl/tests/domain_typed_integration.c) | 82 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/domain_typed_inventory.c](../../krnl/tests/domain_typed_inventory.c) | 74 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/domain_typed_lease.c](../../krnl/tests/domain_typed_lease.c) | 100 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/ept.c](../../krnl/tests/ept.c) | 118 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_accessed_cas.c](../../krnl/tests/firmware_accessed_cas.c) | 19 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_accessed_cas.sh](../../krnl/tests/firmware_accessed_cas.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_active_cpu.c](../../krnl/tests/firmware_active_cpu.c) | 13 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_active_cpu.sh](../../krnl/tests/firmware_active_cpu.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_active_cpu_de.c](../../krnl/tests/firmware_active_cpu_de.c) | 15 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_active_cpu_de.sh](../../krnl/tests/firmware_active_cpu_de.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_active_cpu_tsc.c](../../krnl/tests/firmware_active_cpu_tsc.c) | 15 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_active_cpu_tsc.sh](../../krnl/tests/firmware_active_cpu_tsc.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_apic_accessed.c](../../krnl/tests/firmware_apic_accessed.c) | 103 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_apic_accessed.sh](../../krnl/tests/firmware_apic_accessed.sh) | 14 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_apic_guard.c](../../krnl/tests/firmware_apic_guard.c) | 41 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_apic_guard.sh](../../krnl/tests/firmware_apic_guard.sh) | 9 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_apic_svr_dirty.c](../../krnl/tests/firmware_apic_svr_dirty.c) | 123 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_apic_svr_dirty.sh](../../krnl/tests/firmware_apic_svr_dirty.sh) | 14 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_apic_transaction.c](../../krnl/tests/firmware_apic_transaction.c) | 133 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_apic_transaction.sh](../../krnl/tests/firmware_apic_transaction.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_boot_cpu.c](../../krnl/tests/firmware_boot_cpu.c) | 67 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_boot_cpu.sh](../../krnl/tests/firmware_boot_cpu.sh) | 23 | 测试 | 未见显式文件名 | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_boot_debug.c](../../krnl/tests/firmware_boot_debug.c) | 26 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_boot_debug.sh](../../krnl/tests/firmware_boot_debug.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_boot_extint.c](../../krnl/tests/firmware_boot_extint.c) | 4 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_boot_extint.sh](../../krnl/tests/firmware_boot_extint.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_boot_gp.c](../../krnl/tests/firmware_boot_gp.c) | 21 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_boot_gp.sh](../../krnl/tests/firmware_boot_gp.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_boot_invlpg.c](../../krnl/tests/firmware_boot_invlpg.c) | 4 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_boot_memory.c](../../krnl/tests/firmware_boot_memory.c) | 111 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_boot_memory.sh](../../krnl/tests/firmware_boot_memory.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_clock_apic_transaction.c](../../krnl/tests/firmware_clock_apic_transaction.c) | 199 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_clock_apic_transaction.sh](../../krnl/tests/firmware_clock_apic_transaction.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cmos.c](../../krnl/tests/firmware_cmos.c) | 106 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cmos.sh](../../krnl/tests/firmware_cmos.sh) | 16 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cmos_alarm_read.c](../../krnl/tests/firmware_cmos_alarm_read.c) | 42 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cmos_alarm_read.sh](../../krnl/tests/firmware_cmos_alarm_read.sh) | 11 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cmos_index_read.c](../../krnl/tests/firmware_cmos_index_read.c) | 45 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cmos_index_read.sh](../../krnl/tests/firmware_cmos_index_read.sh) | 11 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cmos_memory.c](../../krnl/tests/firmware_cmos_memory.c) | 38 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cmos_memory.sh](../../krnl/tests/firmware_cmos_memory.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cmos_rate_same.c](../../krnl/tests/firmware_cmos_rate_same.c) | 36 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cmos_rate_same.sh](../../krnl/tests/firmware_cmos_rate_same.sh) | 11 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cmos_valid_write.c](../../krnl/tests/firmware_cmos_valid_write.c) | 40 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cmos_valid_write.sh](../../krnl/tests/firmware_cmos_valid_write.sh) | 11 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_code_rom.c](../../krnl/tests/firmware_code_rom.c) | 125 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-code-rom.mk](../../experiments/efi-make/firmware-code-rom.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_code_rom.sh](../../krnl/tests/firmware_code_rom.sh) | 11 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_console.c](../../krnl/tests/firmware_console.c) | 22 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-console.mk](../../experiments/efi-make/firmware-console.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_console.sh](../../krnl/tests/firmware_console.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cpu_mode.c](../../krnl/tests/firmware_cpu_mode.c) | 33 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cpu_mode.sh](../../krnl/tests/firmware_cpu_mode.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cpu_mode_de.c](../../krnl/tests/firmware_cpu_mode_de.c) | 43 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cpu_mode_de.sh](../../krnl/tests/firmware_cpu_mode_de.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cpu_profile.c](../../krnl/tests/firmware_cpu_profile.c) | 24 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cpu_profile.sh](../../krnl/tests/firmware_cpu_profile.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cpuhp_absent.c](../../krnl/tests/firmware_cpuhp_absent.c) | 20 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_cpuhp_absent.sh](../../krnl/tests/firmware_cpuhp_absent.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_debug_read.c](../../krnl/tests/firmware_debug_read.c) | 78 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_debug_read.sh](../../krnl/tests/firmware_debug_read.sh) | 9 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_dirty_cas.c](../../krnl/tests/firmware_dirty_cas.c) | 15 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_dirty_cas.sh](../../krnl/tests/firmware_dirty_cas.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_dirty_transaction.c](../../krnl/tests/firmware_dirty_transaction.c) | 21 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_dirty_transaction.sh](../../krnl/tests/firmware_dirty_transaction.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_disk.c](../../krnl/tests/firmware_disk.c) | 42 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_disk.sh](../../krnl/tests/firmware_disk.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_display.c](../../krnl/tests/firmware_display.c) | 78 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_display.sh](../../krnl/tests/firmware_display.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_div2to1_transaction.c](../../krnl/tests/firmware_div2to1_transaction.c) | 238 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_div2to1_transaction.sh](../../krnl/tests/firmware_div2to1_transaction.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_fwcfg.c](../../krnl/tests/firmware_fwcfg.c) | 45 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_fwcfg.sh](../../krnl/tests/firmware_fwcfg.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_fwcfg_no_blobs.c](../../krnl/tests/firmware_fwcfg_no_blobs.c) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_fwcfg_no_blobs.sh](../../krnl/tests/firmware_fwcfg_no_blobs.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_fwcfg_no_blobs_transaction.c](../../krnl/tests/firmware_fwcfg_no_blobs_transaction.c) | 98 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_fwcfg_no_blobs_transaction.sh](../../krnl/tests/firmware_fwcfg_no_blobs_transaction.sh) | 12 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_fwcfg_target.c](../../krnl/tests/firmware_fwcfg_target.c) | 76 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_fwcfg_target.sh](../../krnl/tests/firmware_fwcfg_target.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_fwcfg_transaction.c](../../krnl/tests/firmware_fwcfg_transaction.c) | 74 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 1 | — | 待语义审查 |
| [krnl/tests/firmware_fwcfg_transaction.sh](../../krnl/tests/firmware_fwcfg_transaction.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_halt.c](../../krnl/tests/firmware_halt.c) | 187 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-halt.mk](../../experiments/efi-make/firmware-halt.mk) | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_halt.sh](../../krnl/tests/firmware_halt.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_irq_apic.c](../../krnl/tests/firmware_irq_apic.c) | 87 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_irq_apic.sh](../../krnl/tests/firmware_irq_apic.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_irq_cr8.c](../../krnl/tests/firmware_irq_cr8.c) | 80 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_irq_cr8.sh](../../krnl/tests/firmware_irq_cr8.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_irq_cr8_write.c](../../krnl/tests/firmware_irq_cr8_write.c) | 93 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_irq_cr8_write.sh](../../krnl/tests/firmware_irq_cr8_write.sh) | 12 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_irq_lvt_mask.c](../../krnl/tests/firmware_irq_lvt_mask.c) | 88 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_irq_lvt_mask.sh](../../krnl/tests/firmware_irq_lvt_mask.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_irq_lvt_same.c](../../krnl/tests/firmware_irq_lvt_same.c) | 78 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-quiet.mk](../../experiments/efi-make/firmware-ovmf-quiet.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_irq_lvt_same.sh](../../krnl/tests/firmware_irq_lvt_same.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_irq_native_evidence.c](../../krnl/tests/firmware_irq_native_evidence.c) | 26 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_irq_native_evidence.sh](../../krnl/tests/firmware_irq_native_evidence.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_irq_pipeline.c](../../krnl/tests/firmware_irq_pipeline.c) | 105 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_irq_pipeline.sh](../../krnl/tests/firmware_irq_pipeline.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_irq_receipt.c](../../krnl/tests/firmware_irq_receipt.c) | 30 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_irq_receipt.sh](../../krnl/tests/firmware_irq_receipt.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_irq_window.c](../../krnl/tests/firmware_irq_window.c) | 26 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_irq_window.sh](../../krnl/tests/firmware_irq_window.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_layout.c](../../krnl/tests/firmware_layout.c) | 43 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_layout.sh](../../krnl/tests/firmware_layout.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_lint0_quiet.c](../../krnl/tests/firmware_lint0_quiet.c) | 25 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_lint0_quiet.sh](../../krnl/tests/firmware_lint0_quiet.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_low_vector_deadline.sh](../../krnl/tests/firmware_low_vector_deadline.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_memory.c](../../krnl/tests/firmware_memory.c) | 157 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_memory.sh](../../krnl/tests/firmware_memory.sh) | 13 | 测试 | 未见显式文件名 | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_mmio_memory.c](../../krnl/tests/firmware_mmio_memory.c) | 264 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk)、[experiments/efi-make/firmware-ovmf-irq.mk](../../experiments/efi-make/firmware-ovmf-irq.mk) | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_mmio_memory.sh](../../krnl/tests/firmware_mmio_memory.sh) | 16 | 测试 | 未见显式文件名 | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_mmio_memory_de.c](../../krnl/tests/firmware_mmio_memory_de.c) | 45 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_mmio_memory_de.sh](../../krnl/tests/firmware_mmio_memory_de.sh) | 11 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_observer_stack.c](../../krnl/tests/firmware_observer_stack.c) | 61 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_observer_stack.sh](../../krnl/tests/firmware_observer_stack.sh) | 9 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_observer_trace.c](../../krnl/tests/firmware_observer_trace.c) | 45 | 测试 | [experiments/efi-make/firmware-ovmf-quiet.mk](../../experiments/efi-make/firmware-ovmf-quiet.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_observer_trace.sh](../../krnl/tests/firmware_observer_trace.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_pause.c](../../krnl/tests/firmware_pause.c) | 166 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-pause.mk](../../experiments/efi-make/firmware-pause.mk) | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_pause.sh](../../krnl/tests/firmware_pause.sh) | 20 | 测试 | 未见显式文件名 | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_pci_probe.c](../../krnl/tests/firmware_pci_probe.c) | 26 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_pci_probe.sh](../../krnl/tests/firmware_pci_probe.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_pic_mask.c](../../krnl/tests/firmware_pic_mask.c) | 18 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_pic_mask.sh](../../krnl/tests/firmware_pic_mask.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_piix_pm.c](../../krnl/tests/firmware_piix_pm.c) | 73 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_piix_pm.sh](../../krnl/tests/firmware_piix_pm.sh) | 11 | 测试 | 未见显式文件名 | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_platform_id.c](../../krnl/tests/firmware_platform_id.c) | 50 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_platform_id.sh](../../krnl/tests/firmware_platform_id.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_pmtimer.c](../../krnl/tests/firmware_pmtimer.c) | 43 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_pmtimer.sh](../../krnl/tests/firmware_pmtimer.sh) | 11 | 测试 | 未见显式文件名 | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_port92.c](../../krnl/tests/firmware_port92.c) | 23 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_port92.sh](../../krnl/tests/firmware_port92.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_preemption_resume.c](../../krnl/tests/firmware_preemption_resume.c) | 20 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_preemption_resume.sh](../../krnl/tests/firmware_preemption_resume.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_ramfb.c](../../krnl/tests/firmware_ramfb.c) | 68 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_ramfb.sh](../../krnl/tests/firmware_ramfb.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_ramfb_transaction.c](../../krnl/tests/firmware_ramfb_transaction.c) | 28 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_ramfb_transaction.sh](../../krnl/tests/firmware_ramfb_transaction.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_100m.c](../../krnl/tests/firmware_timer_100m.c) | 62 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_100m.sh](../../krnl/tests/firmware_timer_100m.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_100m_mmio.c](../../krnl/tests/firmware_timer_100m_mmio.c) | 60 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_100m_mmio.sh](../../krnl/tests/firmware_timer_100m_mmio.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_div2to1.c](../../krnl/tests/firmware_timer_div2to1.c) | 54 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_div2to1.sh](../../krnl/tests/firmware_timer_div2to1.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_irq_composition.sh](../../krnl/tests/firmware_timer_irq_composition.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_irq_delivery.c](../../krnl/tests/firmware_timer_irq_delivery.c) | 48 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_irq_delivery.sh](../../krnl/tests/firmware_timer_irq_delivery.sh) | 13 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_irq_import.c](../../krnl/tests/firmware_timer_irq_import.c) | 37 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_irq_import.sh](../../krnl/tests/firmware_timer_irq_import.sh) | 11 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_irq_owner.c](../../krnl/tests/firmware_timer_irq_owner.c) | 57 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_irq_owner.sh](../../krnl/tests/firmware_timer_irq_owner.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_irq_route.c](../../krnl/tests/firmware_timer_irq_route.c) | 44 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_irq_route.sh](../../krnl/tests/firmware_timer_irq_route.sh) | 11 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_irq_session.c](../../krnl/tests/firmware_timer_irq_session.c) | 61 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_irq_session.sh](../../krnl/tests/firmware_timer_irq_session.sh) | 11 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_irq_session_import.c](../../krnl/tests/firmware_timer_irq_session_import.c) | 39 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_irq_session_import.sh](../../krnl/tests/firmware_timer_irq_session_import.sh) | 13 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_session.c](../../krnl/tests/firmware_timer_session.c) | 35 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_session.sh](../../krnl/tests/firmware_timer_session.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_stage.c](../../krnl/tests/firmware_timer_stage.c) | 46 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_timer_stage.sh](../../krnl/tests/firmware_timer_stage.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_tpm_absent.c](../../krnl/tests/firmware_tpm_absent.c) | 16 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_tpm_absent.sh](../../krnl/tests/firmware_tpm_absent.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_tpm_transaction.c](../../krnl/tests/firmware_tpm_transaction.c) | 63 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_tpm_transaction.sh](../../krnl/tests/firmware_tpm_transaction.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_tsc_read.c](../../krnl/tests/firmware_tsc_read.c) | 96 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_tsc_read.sh](../../krnl/tests/firmware_tsc_read.sh) | 9 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_vars_diagnostic.c](../../krnl/tests/firmware_vars_diagnostic.c) | 58 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_vars_diagnostic.sh](../../krnl/tests/firmware_vars_diagnostic.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_vars_dirty.c](../../krnl/tests/firmware_vars_dirty.c) | 82 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_vars_dirty.sh](../../krnl/tests/firmware_vars_dirty.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_vars_dirty_transaction.c](../../krnl/tests/firmware_vars_dirty_transaction.c) | 80 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_vars_dirty_transaction.sh](../../krnl/tests/firmware_vars_dirty_transaction.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_vars_rom.c](../../krnl/tests/firmware_vars_rom.c) | 82 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_vars_rom.sh](../../krnl/tests/firmware_vars_rom.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_vcpu_host.c](../../krnl/tests/firmware_vcpu_host.c) | 36 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_vcpu_host.sh](../../krnl/tests/firmware_vcpu_host.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_vcpu_plan.c](../../krnl/tests/firmware_vcpu_plan.c) | 46 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_vcpu_plan.sh](../../krnl/tests/firmware_vcpu_plan.sh) | 14 | 测试 | 未见显式文件名 | 0 | — | OS 配置分支 |
| [krnl/tests/firmware_wbinvd.c](../../krnl/tests/firmware_wbinvd.c) | 40 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-ovmf-cache-kvm.mk](../../experiments/efi-make/firmware-ovmf-cache-kvm.mk) | 0 | — | 待语义审查 |
| [krnl/tests/firmware_wbinvd.sh](../../krnl/tests/firmware_wbinvd.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_windows_msr.c](../../krnl/tests/firmware_windows_msr.c) | 49 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/firmware_windows_msr_switch.c](../../krnl/tests/firmware_windows_msr_switch.c) | 53 | 测试 | 未见显式文件名 | 0 | — | 文本组合 |
| [krnl/tests/firmware_windows_ps2.c](../../krnl/tests/firmware_windows_ps2.c) | 65 | 测试 | 未见显式文件名 | 0 | — | 文本组合 |
| [krnl/tests/guest_apic.c](../../krnl/tests/guest_apic.c) | 129 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/guest_apic.sh](../../krnl/tests/guest_apic.sh) | 12 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/guest_control.c](../../krnl/tests/guest_control.c) | 88 | 测试 | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/guest_control.sh](../../krnl/tests/guest_control.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/guest_devices.sh](../../krnl/tests/guest_devices.sh) | 26 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/guest_ioapic.c](../../krnl/tests/guest_ioapic.c) | 62 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/guest_mmio_mov.c](../../krnl/tests/guest_mmio_mov.c) | 92 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/guest_mmio_mov.sh](../../krnl/tests/guest_mmio_mov.sh) | 11 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/guest_pmu.c](../../krnl/tests/guest_pmu.c) | 70 | 测试 | 未见显式文件名 | 0 | — | 文本组合 |
| [krnl/tests/guest_timer.c](../../krnl/tests/guest_timer.c) | 77 | 测试 | 未见显式文件名 | 0 | — | 明确能力缺口 |
| [krnl/tests/guest_uart.c](../../krnl/tests/guest_uart.c) | 82 | 测试 | [experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 0 | — | 待语义审查 |
| [krnl/tests/guest_uart.sh](../../krnl/tests/guest_uart.sh) | 13 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/guest_wait.sh](../../krnl/tests/guest_wait.sh) | 9 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/host_console.sh](../../krnl/tests/host_console.sh) | 14 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/host_console_syscall.c](../../krnl/tests/host_console_syscall.c) | 24 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/host_uart_input.c](../../krnl/tests/host_uart_input.c) | 15 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/host_uart_input.sh](../../krnl/tests/host_uart_input.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/host_uart_runtime.c](../../krnl/tests/host_uart_runtime.c) | 16 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/ioapic.c](../../krnl/tests/ioapic.c) | 114 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/lapic.c](../../krnl/tests/lapic.c) | 163 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 明确能力缺口 |
| [krnl/tests/lapic_external.c](../../krnl/tests/lapic_external.c) | 56 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/lapic_timer.c](../../krnl/tests/lapic_timer.c) | 202 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/legacy_irq_runtime.sh](../../krnl/tests/legacy_irq_runtime.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_acpi_install.c](../../krnl/tests/linux_acpi_install.c) | 14 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_acpi_reduced.c](../../krnl/tests/linux_acpi_reduced.c) | 22 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_acpi_reduced_install.c](../../krnl/tests/linux_acpi_reduced_install.c) | 18 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_acpi_topology.c](../../krnl/tests/linux_acpi_topology.c) | 50 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_apic_dispatch.sh](../../krnl/tests/linux_apic_dispatch.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_apic_irq_combo.c](../../krnl/tests/linux_apic_irq_combo.c) | 30 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_apic_mmio.sh](../../krnl/tests/linux_apic_mmio.sh) | 11 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_apic_msr.sh](../../krnl/tests/linux_apic_msr.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_boot.c](../../krnl/tests/linux_boot.c) | 31 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_boot.sh](../../krnl/tests/linux_boot.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_boot_reservations.c](../../krnl/tests/linux_boot_reservations.c) | 29 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_boot_reservations.sh](../../krnl/tests/linux_boot_reservations.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_boot_tss.c](../../krnl/tests/linux_boot_tss.c) | 16 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_boot_tss.sh](../../krnl/tests/linux_boot_tss.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_clock_diag.c](../../krnl/tests/linux_clock_diag.c) | 14 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_clock_dispatch.sh](../../krnl/tests/linux_clock_dispatch.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_clock_slice.sh](../../krnl/tests/linux_clock_slice.sh) | 17 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_cpl3_pf_diagnostic.sh](../../krnl/tests/linux_cpl3_pf_diagnostic.sh) | 9 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_cpu_commit.c](../../krnl/tests/linux_cpu_commit.c) | 22 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [krnl/tests/linux_cpu_profile.sh](../../krnl/tests/linux_cpu_profile.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_cpu_v8_budget.py](../../krnl/tests/linux_cpu_v8_budget.py) | 9 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_debug_disabled_dispatch.sh](../../krnl/tests/linux_debug_disabled_dispatch.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_disabled_apic.sh](../../krnl/tests/linux_disabled_apic.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_disabled_apic_dispatch.sh](../../krnl/tests/linux_disabled_apic_dispatch.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_efer_commit.c](../../krnl/tests/linux_efer_commit.c) | 21 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_ept_probe.c](../../krnl/tests/linux_ept_probe.c) | 79 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_ept_probe.sh](../../krnl/tests/linux_ept_probe.sh) | 11 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_external_irq.c](../../krnl/tests/linux_external_irq.c) | 21 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/linux_feature_control_dispatch.sh](../../krnl/tests/linux_feature_control_dispatch.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_gs_commit.c](../../krnl/tests/linux_gs_commit.c) | 20 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk) | 0 | — | 待语义审查 |
| [krnl/tests/linux_guest_dispatch.sh](../../krnl/tests/linux_guest_dispatch.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_guest_irq_adapter.c](../../krnl/tests/linux_guest_irq_adapter.c) | 13 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_guest_irq_glue.sh](../../krnl/tests/linux_guest_irq_glue.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_guest_memory.c](../../krnl/tests/linux_guest_memory.c) | 50 | 测试 | 未见显式文件名 | 2 | — | 待语义审查 |
| [krnl/tests/linux_guest_memory.sh](../../krnl/tests/linux_guest_memory.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_guest_memory_walk.c](../../krnl/tests/linux_guest_memory_walk.c) | 54 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_guest_memory_walk.sh](../../krnl/tests/linux_guest_memory_walk.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_guest_session.c](../../krnl/tests/linux_guest_session.c) | 92 | 测试 | [experiments/efi-make/managed-clock.mk](../../experiments/efi-make/managed-clock.mk) | 0 | — | 待语义审查 |
| [krnl/tests/linux_guest_session.sh](../../krnl/tests/linux_guest_session.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_high_pf.c](../../krnl/tests/linux_high_pf.c) | 24 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_high_pf_data.c](../../krnl/tests/linux_high_pf_data.c) | 11 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_host_clock.c](../../krnl/tests/linux_host_clock.c) | 31 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_host_clock.sh](../../krnl/tests/linux_host_clock.sh) | 15 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_host_clock_dispatch.sh](../../krnl/tests/linux_host_clock_dispatch.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_host_clock_domain.c](../../krnl/tests/linux_host_clock_domain.c) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_host_clock_hv.c](../../krnl/tests/linux_host_clock_hv.c) | 19 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/linux_host_clock_source.c](../../krnl/tests/linux_host_clock_source.c) | 13 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_host_contracts.sh](../../krnl/tests/linux_host_contracts.sh) | 127 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_host_tsc_cpuid.c](../../krnl/tests/linux_host_tsc_cpuid.c) | 16 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_host_tsc_cpuid.sh](../../krnl/tests/linux_host_tsc_cpuid.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_i8042_dispatch.sh](../../krnl/tests/linux_i8042_dispatch.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_idle_dispatch.sh](../../krnl/tests/linux_idle_dispatch.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_int3_dispatch.sh](../../krnl/tests/linux_int3_dispatch.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_invlpg_dispatch.sh](../../krnl/tests/linux_invlpg_dispatch.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_ioapic_mmio.c](../../krnl/tests/linux_ioapic_mmio.c) | 18 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_irq_adapter.c](../../krnl/tests/linux_irq_adapter.c) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| `krnl/tests/linux_irq_glue.sh`（已退役） | 0 | 测试 | 已随 `hv/linux_irq_glue.c` 退役 | 0 | — | 已退役 |
| [krnl/tests/linux_legacy_dispatch.sh](../../krnl/tests/linux_legacy_dispatch.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_microcode_model.sh](../../krnl/tests/linux_microcode_model.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_misc_features_dispatch.sh](../../krnl/tests/linux_misc_features_dispatch.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_mmio_memory.sh](../../krnl/tests/linux_mmio_memory.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_msr_gp_dispatch.sh](../../krnl/tests/linux_msr_gp_dispatch.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_native_pf.c](../../krnl/tests/linux_native_pf.c) | 30 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_native_pf.sh](../../krnl/tests/linux_native_pf.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_native_pf_dispatch.sh](../../krnl/tests/linux_native_pf_dispatch.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_nonpresent_dispatch.sh](../../krnl/tests/linux_nonpresent_dispatch.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_nonpresent_pf.sh](../../krnl/tests/linux_nonpresent_pf.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_pause_dispatch.sh](../../krnl/tests/linux_pause_dispatch.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_pf_diagnostic.c](../../krnl/tests/linux_pf_diagnostic.c) | 14 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_pf_diagnostic.sh](../../krnl/tests/linux_pf_diagnostic.sh) | 6 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_pf_guard.c](../../krnl/tests/linux_pf_guard.c) | 44 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_pf_guard_v5.c](../../krnl/tests/linux_pf_guard_v5.c) | 59 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_pic04_integration.sh](../../krnl/tests/linux_pic04_integration.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_pic04_uart_clock.sh](../../krnl/tests/linux_pic04_uart_clock.sh) | 9 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_pic_init_dispatch.sh](../../krnl/tests/linux_pic_init_dispatch.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_pic_mask_dispatch.sh](../../krnl/tests/linux_pic_mask_dispatch.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_pit2.sh](../../krnl/tests/linux_pit2.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_port80.sh](../../krnl/tests/linux_port80.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_port80_dispatch.sh](../../krnl/tests/linux_port80_dispatch.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_profile_activation.sh](../../krnl/tests/linux_profile_activation.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_profile_gate.sh](../../krnl/tests/linux_profile_gate.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_profile_lifecycle.sh](../../krnl/tests/linux_profile_lifecycle.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_profile_prepare.sh](../../krnl/tests/linux_profile_prepare.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_profile_service.c](../../krnl/tests/linux_profile_service.c) | 27 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_profile_service.sh](../../krnl/tests/linux_profile_service.sh) | 28 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_progress_diag.sh](../../krnl/tests/linux_progress_diag.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_pt_diag.c](../../krnl/tests/linux_pt_diag.c) | 15 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_pt_permissions.c](../../krnl/tests/linux_pt_permissions.c) | 17 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_rtc_dispatch.sh](../../krnl/tests/linux_rtc_dispatch.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_sysenter_dispatch.sh](../../krnl/tests/linux_sysenter_dispatch.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_uart.c](../../krnl/tests/linux_uart.c) | 36 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-console.mk](../../experiments/efi-make/firmware-console.mk) | 0 | — | 待语义审查 |
| [krnl/tests/linux_uart_io.c](../../krnl/tests/linux_uart_io.c) | 20 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_uart_lcr_audit.sh](../../krnl/tests/linux_uart_lcr_audit.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_uart_lcr_semantics.sh](../../krnl/tests/linux_uart_lcr_semantics.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_uart_model_io.c](../../krnl/tests/linux_uart_model_io.c) | 24 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/linux_uart_runtime.c](../../krnl/tests/linux_uart_runtime.c) | 26 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/tests/linux_user_pf.sh](../../krnl/tests/linux_user_pf.sh) | 9 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_vcpu_host.c](../../krnl/tests/linux_vcpu_host.c) | 39 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 1 | — | 待语义审查 |
| [krnl/tests/linux_vcpu_host.sh](../../krnl/tests/linux_vcpu_host.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_vcpu_host_alias.c](../../krnl/tests/linux_vcpu_host_alias.c) | 37 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_vcpu_host_alias.sh](../../krnl/tests/linux_vcpu_host_alias.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/linux_vcpu_prepare.c](../../krnl/tests/linux_vcpu_prepare.c) | 63 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake) | 1 | — | 待语义审查 |
| [krnl/tests/linux_vcpu_prepare.sh](../../krnl/tests/linux_vcpu_prepare.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/managed_host_context.c](../../krnl/tests/managed_host_context.c) | 22 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/managed_host_context.sh](../../krnl/tests/managed_host_context.sh) | 6 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/memory.c](../../krnl/tests/memory.c) | 147 | 测试 | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-disk.mk](../../experiments/efi-make/firmware-disk.mk)、[experiments/efi-make/firmware-ovmf-irq.mk](../../experiments/efi-make/firmware-ovmf-irq.mk)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile)、[experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 0 | — | 待语义审查 |
| [krnl/tests/memory.sh](../../krnl/tests/memory.sh) | 15 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/memory_model.c](../../krnl/tests/memory_model.c) | 211 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/memory_model.sh](../../krnl/tests/memory_model.sh) | 13 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/mmio_decode.c](../../krnl/tests/mmio_decode.c) | 99 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_atomic_profile.c](../../krnl/tests/nested_atomic_profile.c) | 34 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_catalog_profile.c](../../krnl/tests/nested_catalog_profile.c) | 26 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_context_transactions.sh](../../krnl/tests/nested_context_transactions.sh) | 11 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_domain.c](../../krnl/tests/nested_domain.c) | 108 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_domain_dispatch.c](../../krnl/tests/nested_domain_dispatch.c) | 294 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [krnl/tests/nested_domain_maintenance.c](../../krnl/tests/nested_domain_maintenance.c) | 61 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_domain_memory.c](../../krnl/tests/nested_domain_memory.c) | 518 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_domain_profile.c](../../krnl/tests/nested_domain_profile.c) | 155 | 测试 | 未见显式文件名 | 2 | — | 待语义审查 |
| [krnl/tests/nested_entry.c](../../krnl/tests/nested_entry.c) | 103 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_ept.c](../../krnl/tests/nested_ept.c) | 147 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_ept_ad.c](../../krnl/tests/nested_ept_ad.c) | 119 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_ept_ad0.c](../../krnl/tests/nested_ept_ad0.c) | 66 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_ept_ad_prefix.c](../../krnl/tests/nested_ept_ad_prefix.c) | 115 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_ept_atomic.c](../../krnl/tests/nested_ept_atomic.c) | 97 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_ept_atomic_lease.c](../../krnl/tests/nested_ept_atomic_lease.c) | 84 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_ept_classified.c](../../krnl/tests/nested_ept_classified.c) | 83 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_ept_contexts.c](../../krnl/tests/nested_ept_contexts.c) | 341 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_ept_large.c](../../krnl/tests/nested_ept_large.c) | 130 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_ept_map.c](../../krnl/tests/nested_ept_map.c) | 91 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_ept_map_hw.c](../../krnl/tests/nested_ept_map_hw.c) | 130 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_ept_sparse.c](../../krnl/tests/nested_ept_sparse.c) | 227 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [krnl/tests/nested_ept_sparse_ad.c](../../krnl/tests/nested_ept_sparse_ad.c) | 80 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_ept_sparse_typed.c](../../krnl/tests/nested_ept_sparse_typed.c) | 167 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_events.c](../../krnl/tests/nested_events.c) | 62 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_failure.c](../../krnl/tests/nested_failure.c) | 46 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_local_invept.c](../../krnl/tests/nested_local_invept.c) | 57 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_memory_type.c](../../krnl/tests/nested_memory_type.c) | 116 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_operand.c](../../krnl/tests/nested_operand.c) | 121 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | OS 配置分支 |
| [krnl/tests/nested_owner_ad.c](../../krnl/tests/nested_owner_ad.c) | 136 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_owner_catalog.c](../../krnl/tests/nested_owner_catalog.c) | 204 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_owner_completion.c](../../krnl/tests/nested_owner_completion.c) | 115 | 测试 | 未见显式文件名 | 0 | — | 文本组合 |
| [krnl/tests/nested_owner_contexts.c](../../krnl/tests/nested_owner_contexts.c) | 95 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_owner_dynamic_typed.c](../../krnl/tests/nested_owner_dynamic_typed.c) | 173 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_owner_pool.c](../../krnl/tests/nested_owner_pool.c) | 70 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_owner_typed.c](../../krnl/tests/nested_owner_typed.c) | 133 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_owner_typed_bootstrap.c](../../krnl/tests/nested_owner_typed_bootstrap.c) | 75 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_owner_typed_contexts.c](../../krnl/tests/nested_owner_typed_contexts.c) | 119 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_parallel.c](../../krnl/tests/nested_parallel.c) | 47 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_profile.c](../../krnl/tests/nested_profile.c) | 82 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_source_replace_payload.py](../../krnl/tests/nested_source_replace_payload.py) | 223 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/nested_vcpu_policy.c](../../krnl/tests/nested_vcpu_policy.c) | 49 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/nested_vmx.c](../../krnl/tests/nested_vmx.c) | 128 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | OS 配置分支 |
| [krnl/tests/paging_alias.c](../../krnl/tests/paging_alias.c) | 66 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/paging_alias.sh](../../krnl/tests/paging_alias.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/paging_rw_wb.c](../../krnl/tests/paging_rw_wb.c) | 164 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/paging_rw_wb.sh](../../krnl/tests/paging_rw_wb.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/pci_discovery.c](../../krnl/tests/pci_discovery.c) | 80 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/pci_discovery.sh](../../krnl/tests/pci_discovery.sh) | 7 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/pci_pt.c](../../krnl/tests/pci_pt.c) | 203 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/pci_pt.sh](../../krnl/tests/pci_pt.sh) | 9 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/pci_pt_string.c](../../krnl/tests/pci_pt_string.c) | 89 | 测试 | 未见显式文件名 | 0 | — | 文本组合、OS 配置分支 |
| [krnl/tests/pci_pt_string.sh](../../krnl/tests/pci_pt_string.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/pic0.sh](../../krnl/tests/pic0.sh) | 9 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/pic0_glue.sh](../../krnl/tests/pic0_glue.sh) | 9 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/pic0_ports.sh](../../krnl/tests/pic0_ports.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/pic_irq5.c](../../krnl/tests/pic_irq5.c) | 20 | 测试 | 未见显式文件名 | 0 | — | OS 配置分支 |
| [krnl/tests/pic_irq5.sh](../../krnl/tests/pic_irq5.sh) | 9 | 测试 | 未见显式文件名 | 0 | — | OS 配置分支 |
| [krnl/tests/pic_master_04.sh](../../krnl/tests/pic_master_04.sh) | 9 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/pic_master_04_glue.sh](../../krnl/tests/pic_master_04_glue.sh) | 9 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/pit0.sh](../../krnl/tests/pit0.sh) | 9 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/pit0_transaction.sh](../../krnl/tests/pit0_transaction.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/run_linux_apic_irq_combo.sh](../../krnl/tests/run_linux_apic_irq_combo.sh) | 14 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/shootdown.c](../../krnl/tests/shootdown.c) | 58 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/simple_guest_dispatch.c](../../krnl/tests/simple_guest_dispatch.c) | 61 | 测试 | [experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 0 | — | 待语义审查 |
| [krnl/tests/simple_guest_dispatch.sh](../../krnl/tests/simple_guest_dispatch.sh) | 6 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/simple_guest_image.c](../../krnl/tests/simple_guest_image.c) | 36 | 测试 | [experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 1 | — | 待语义审查 |
| [krnl/tests/simple_guest_image.sh](../../krnl/tests/simple_guest_image.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/simple_guest_io.c](../../krnl/tests/simple_guest_io.c) | 78 | 测试 | [experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 0 | — | 待语义审查 |
| [krnl/tests/simple_guest_io.sh](../../krnl/tests/simple_guest_io.sh) | 8 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/simple_guest_memory.c](../../krnl/tests/simple_guest_memory.c) | 70 | 测试 | [experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 0 | — | 待语义审查 |
| [krnl/tests/smp_acpi.c](../../krnl/tests/smp_acpi.c) | 134 | 测试 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/smp_bootstrap.c](../../krnl/tests/smp_bootstrap.c) | 43 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/smp_guest.c](../../krnl/tests/smp_guest.c) | 29 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/smp_vmx.c](../../krnl/tests/smp_vmx.c) | 46 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/stackpart.c](../../krnl/tests/stackpart.c) | 56 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/typed_directory_contexts.c](../../krnl/tests/typed_directory_contexts.c) | 36 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/typed_overlap_runtime_gates.c](../../krnl/tests/typed_overlap_runtime_gates.c) | 65 | 测试 | 未见显式文件名 | 0 | — | 文本组合 |
| [krnl/tests/typed_root_overlap_fixture.h](../../krnl/tests/typed_root_overlap_fixture.h) | 32 | 测试 | 未见显式文件名 | 2 | — | 待语义审查 |
| [krnl/tests/user_elf.c](../../krnl/tests/user_elf.c) | 50 | 测试 | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/vcpu.c](../../krnl/tests/vcpu.c) | 114 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/virtio_rw.c](../../krnl/tests/virtio_rw.c) | 134 | 测试 | 未见显式文件名 | 0 | — | OS 配置分支 |
| [krnl/tests/virtio_rw.sh](../../krnl/tests/virtio_rw.sh) | 19 | 测试 | 未见显式文件名 | 0 | — | OS 配置分支 |
| [krnl/tests/vmexit.c](../../krnl/tests/vmexit.c) | 41 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/vmx_guest.c](../../krnl/tests/vmx_guest.c) | 44 | 测试 | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/vmx_memory.c](../../krnl/tests/vmx_memory.c) | 71 | 测试 | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/vmx_policy.c](../../krnl/tests/vmx_policy.c) | 25 | 测试 | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/tests/write_window.c](../../krnl/tests/write_window.c) | 39 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/xhci_failure_log.c](../../krnl/tests/xhci_failure_log.c) | 27 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/xhci_failure_log.sh](../../krnl/tests/xhci_failure_log.sh) | 10 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [krnl/tests/xhci_ring.c](../../krnl/tests/xhci_ring.c) | 27 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/typed_directory.c](../../hv/typed_directory.c) | 154 | typed | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/typed_directory.h](../../hv/typed_directory.h) | 87 | typed | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/typed_directory_registry.c](../../hv/typed_directory_registry.c) | 95 | typed | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/typed_directory_registry.h](../../hv/typed_directory_registry.h) | 47 | typed | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/typed_directory_registry_test.c](../../hv/typed_directory_registry_test.c) | 87 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/typed_directory_test.c](../../hv/typed_directory_test.c) | 128 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/typed_root_atomic.c](../../hv/typed_root_atomic.c) | 430 | typed | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 文本组合 |
| [hv/typed_root_atomic.h](../../hv/typed_root_atomic.h) | 103 | typed | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 6 | — | 待语义审查 |
| [hv/tests/typed_root_atomic_entry_review_test.c](../../hv/tests/typed_root_atomic_entry_review_test.c) | 138 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/typed_root_atomic_maintenance.h](../../hv/typed_root_atomic_maintenance.h) | 91 | typed | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 4 | — | 待语义审查 |
| [hv/typed_root_atomic_maintenance.inc](../../hv/typed_root_atomic_maintenance.inc) | 377 | typed | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/typed_root_atomic_maintenance_review_test.c](../../hv/typed_root_atomic_maintenance_review_test.c) | 559 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/typed_root_atomic_maintenance_test.c](../../hv/typed_root_atomic_maintenance_test.c) | 204 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/typed_root_atomic_review_test.c](../../hv/typed_root_atomic_review_test.c) | 558 | 测试 | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/typed_root_atomic_test.c](../../hv/typed_root_atomic_test.c) | 320 | 测试 | 未见显式文件名 | 1 | — | 待语义审查 |
| [hv/typed_root_concurrent_test.c](../../hv/typed_root_concurrent_test.c) | 330 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/typed_root_lease.c](../../hv/typed_root_lease.c) | 262 | typed | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/typed_root_lease.h](../../hv/typed_root_lease.h) | 137 | typed | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/typed_root_lease_test.c](../../hv/typed_root_lease_test.c) | 282 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/typed_root_local_provider.c](../../hv/typed_root_local_provider.c) | 91 | typed | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/typed_root_local_provider.h](../../hv/typed_root_local_provider.h) | 48 | typed | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 9 | — | 待语义审查 |
| [hv/typed_root_local_provider_test.c](../../hv/typed_root_local_provider_test.c) | 341 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/typed_root_overlap.c](../../hv/typed_root_overlap.c) | 99 | typed | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/typed_root_overlap.h](../../hv/typed_root_overlap.h) | 52 | typed | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 6 | — | 待语义审查 |
| [hv/typed_root_overlap_concurrent_test.c](../../hv/typed_root_overlap_concurrent_test.c) | 154 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/tests/typed_root_overlap_test.c](../../hv/tests/typed_root_overlap_test.c) | 96 | 测试 | 未见显式文件名 | 0 | — | 待语义审查 |
| [hv/typed_root_registry.c](../../hv/typed_root_registry.c) | 368 | typed | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/typed_root_registry.h](../../hv/typed_root_registry.h) | 154 | typed | 未见显式文件名 | 7 | — | 待语义审查 |
| [hv/typed_root_registry_test.c](../../hv/typed_root_registry_test.c) | 384 | 测试 | 未见显式文件名 | 2 | — | 待语义审查 |
| [hv/typed_root_source_replace.h](../../hv/typed_root_source_replace.h) | 106 | typed | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 3 | — | 待语义审查 |
| [hv/typed_root_source_replace.inc](../../hv/typed_root_source_replace.inc) | 210 | typed | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [hv/typed_root_source_successor.inc](../../hv/typed_root_source_successor.inc) | 148 | typed | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 1 | — | 待语义审查 |
| [krnl/user_elf.c](../../krnl/user_elf.c) | 67 | user | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/user_elf.h](../../krnl/user_elf.h) | 12 | user | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/vcpu.c](../../hv/vcpu.c) | 89 | vcpu.c | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/vcpu.h](../../hv/vcpu.h) | 33 | vcpu.h | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 4 | — | 待语义审查 |
| [krnl/virtio_blk/ata_piix_dma.inc](../../krnl/virtio_blk/ata_piix_dma.inc) | 60 | 块设备与存储 | 未见显式文件名 | 2 | — | 待语义审查 |
| [krnl/virtio_blk/ata_pio.c](../../krnl/virtio_blk/ata_pio.c) | 108 | 块设备与存储 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-persistent.mk](../../experiments/efi-make/firmware-persistent.mk) | 0 | — | 文本组合、OS 配置分支 |
| [krnl/virtio_blk/ata_pio.h](../../krnl/virtio_blk/ata_pio.h) | 12 | 块设备与存储 | 未见显式文件名 | 2 | — | 待语义审查 |
| [krnl/virtio_blk/backend.c](../../krnl/virtio_blk/backend.c) | 79 | 块设备与存储 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-persistent.mk](../../experiments/efi-make/firmware-persistent.mk) | 0 | — | 待语义审查 |
| [krnl/virtio_blk/backend.h](../../krnl/virtio_blk/backend.h) | 36 | 块设备与存储 | 未见显式文件名 | 3 | — | 明确能力缺口 |
| [krnl/virtio_blk/firmware_ram_adapter.c](../../krnl/virtio_blk/firmware_ram_adapter.c) | 27 | 块设备与存储 | [cmake/M2.cmake](../../cmake/M2.cmake) | 0 | — | 待语义审查 |
| [krnl/virtio_blk/firmware_ram_adapter.h](../../krnl/virtio_blk/firmware_ram_adapter.h) | 16 | 块设备与存储 | 未见显式文件名 | 4 | — | 待语义审查 |
| [krnl/virtio_blk/rw_backend.c](../../krnl/virtio_blk/rw_backend.c) | 147 | 块设备与存储 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-persistent.mk](../../experiments/efi-make/firmware-persistent.mk) | 0 | — | 待语义审查 |
| [krnl/virtio_blk/rw_backend.h](../../krnl/virtio_blk/rw_backend.h) | 36 | 块设备与存储 | 未见显式文件名 | 6 | — | OS 配置分支 |
| [krnl/virtio_blk/rw_transport.c](../../krnl/virtio_blk/rw_transport.c) | 125 | 块设备与存储 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-persistent.mk](../../experiments/efi-make/firmware-persistent.mk) | 0 | — | OS 配置分支 |
| [krnl/virtio_blk/rw_transport.h](../../krnl/virtio_blk/rw_transport.h) | 29 | 块设备与存储 | 未见显式文件名 | 3 | — | OS 配置分支 |
| [krnl/virtio_blk/transport.c](../../krnl/virtio_blk/transport.c) | 89 | 块设备与存储 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-persistent.mk](../../experiments/efi-make/firmware-persistent.mk) | 0 | — | 待语义审查 |
| [krnl/virtio_blk/transport.h](../../krnl/virtio_blk/transport.h) | 24 | 块设备与存储 | 未见显式文件名 | 2 | — | 待语义审查 |
| [krnl/virtio_blk/usb_task.h](../../krnl/virtio_blk/usb_task.h) | 37 | 块设备与存储 | 未见显式文件名 | 2 | — | 待语义审查 |
| [krnl/virtio_blk/write_window.h](../../krnl/virtio_blk/write_window.h) | 34 | 块设备与存储 | 未见显式文件名 | 2 | — | 待语义审查 |
| [krnl/virtio_blk/xhci_bot.c](../../krnl/virtio_blk/xhci_bot.c) | 1406 | 块设备与存储 | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-persistent.mk](../../experiments/efi-make/firmware-persistent.mk) | 2 | — | 待语义审查 |
| [krnl/virtio_blk/xhci_bot.h](../../krnl/virtio_blk/xhci_bot.h) | 27 | 块设备与存储 | 未见显式文件名 | 3 | — | 待语义审查 |
| [hv/vmexit.c](../../hv/vmexit.c) | 27 | vmexit.c | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/vmexit.h](../../hv/vmexit.h) | 11 | vmexit.h | 未见显式文件名 | 4 | — | 待语义审查 |
| [hv/vmx.c](../../hv/vmx.c) | 104 | vmx.c | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile)、[experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 0 | — | 待语义审查 |
| [hv/vmx.h](../../hv/vmx.h) | 11 | vmx.h | 未见显式文件名 | 5 | — | 待语义审查 |
| [hv/vmx_guest.S](../../hv/vmx_guest.S) | 148 | vmx | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile)、[experiments/efi-make/simple-guest.mk](../../experiments/efi-make/simple-guest.mk) | 0 | — | 待语义审查 |
| [hv/vmx_guest.c](../../hv/vmx_guest.c) | 1083 | vmx | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/vmx_guest.h](../../hv/vmx_guest.h) | 47 | vmx | 未见显式文件名 | 9 | — | 待语义审查 |
| [hv/vmx_memory.c](../../hv/vmx_memory.c) | 80 | vmx | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [hv/vmx_memory.h](../../hv/vmx_memory.h) | 25 | vmx | [experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 56 | — | 待语义审查 |
| [hv/vmx_policy.c](../../hv/vmx_policy.c) | 15 | vmx | [efi/CMakeLists.txt](../../efi/CMakeLists.txt)、[cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/Makefile](../../experiments/efi-make/Makefile) | 0 | — | 待语义审查 |
| [krnl/vtd_iommu.c](../../krnl/vtd_iommu.c) | 394 | vtd | [cmake/M2.cmake](../../cmake/M2.cmake)、[experiments/efi-make/firmware-persistent.mk](../../experiments/efi-make/firmware-persistent.mk) | 0 | — | 待语义审查 |
| [krnl/vtd_iommu.h](../../krnl/vtd_iommu.h) | 23 | vtd | 未见显式文件名 | 2 | — | 待语义审查 |

#GP 边界更新：共享提交/清除位于 [vcpu/gp_event.c](../../hv/vcpu/gp_event.c) 和 [头文件](../../hv/vcpu/gp_event.h)，runtime/firmware_gp_policy 保留严格固件准入适配。提交测试位于 [hv/tests/gp_event.c](../../hv/tests/gp_event.c)，由原固件测试入口同时运行。

后续 HV 归置：纯 PIC 主控制器模型已从 hv/pic_master_04.c/.h 移至 hv/devices/pic/master.c/.h；注入 glue/runtime 保持独立，详见 hv-refactor.md 的迁移记录。


### 宿主参考时钟模块迁移

`hv/core/firmware_reference_clock.h` 已移至 `hv/host/reference_clock.h`；`hv/firmware_host_reference.inc` 中的采样与资源生命周期实现归入 `hv/host/reference_clock.c`，运行器保留原生能力探测和操作适配。M2 源集直接编译新模块，测试直接链接正式实现。


### ISA 平台设备组合迁移

`hv/linux_pic04_domain.c/.h` 迁至 `hv/platform/legacy_isa.c/.h`，保留 lpd_* 接口。该模块组合 PIC、PIT 与 COM1 状态及既有端口适配，不再以 Linux/阶段编号命名其实现文件；独立设备模型保持各自边界。


### ISA 执行适配迁移

`hv/platform/legacy_isa.c/.h` 中的三类 CPU I/O 适配移入 `hv/vcpu/legacy_io.c/.h`。平台只保留设备访问与状态组合；执行模块持有 qualification/GPR/RIP 适配和写回后发布，调用方显式包含执行头。


### PIC 掩码执行实现迁移

`hv/linux_pic_mask.c` 的 lpic_io/lpic_io_flags 与 CPU 编码验证移至 `hv/vcpu/pic_mask_io.c`；原文件仅保留设备模型。执行使用者显式链接新模块，纯 LINT0/ISA 组合无需链接它。


### UART 执行实现迁移

`hv/linux_uart_model_io.c/.h` 移至 `hv/vcpu/uart_model_io.c/.h`；`hv/linux_uart_runtime.c` 的 lurt_guest_io 移至 `hv/vcpu/uart_runtime_io.c`。设备和执行路径共用 `hv/devices/uart/runtime_internal.h` 的串行回调保护，保持既有行为。


### UART 设备目录归位

`hv/linux_uart.c/.h` → `hv/devices/uart/model.c/.h`；`hv/linux_uart_runtime.c/.h` → `hv/devices/uart/runtime.c/.h`。执行实现保留在 vcpu，linux_uart/lurt 符号保留，旧文件路径删除。


### PIC/PIT 纯模型目录归位

`hv/linux_pic_mask.c/.h` → `hv/devices/pic/masked.c/.h`；`hv/pit0.c/.h` → `hv/devices/pit/channel0.c/.h`。原有 lpic/pit0 符号保留；CPU 提交继续由 vcpu 提供，平台组合直接依赖设备目录。


### PIT 通道 2 的设备与执行分离

`hv/linux_pit2.c/.h` 拆为 `hv/devices/pit/channel2.c/.h` 与 `hv/vcpu/pit2_io.c/.h`，旧文件删除。lpit2 状态、端口语义与单调时间推进归设备；qualification、RIP/GPR 提交及历史合成 RDTSC 归执行模块。符号保留，M2、测试和 persistent snapshot 显式依赖同步更新。


### RTC 历史程序布局探针归档

正式运行器的 rtc_observation 及首次 RTC 秒寄存器读取触发已删除；函数原文保存到 `experiments/m2-snapshots/pm-delay-progress/rtc_probe.inc`，仅供追溯，不参与编译。通用 `hv/firmware_observer_stack` 工具和测试保留，正式 M2 源集合不再包含它。
