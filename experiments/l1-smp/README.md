# L1 Linux SMP bring-up

The fixed-size profile takes the L1 CPU count at build time with
`m2/build.py --vcpus 1..8` (default 1, with `--dual-vcpu` as an alias for
`--vcpus 2`). Each vCPU has its own VMCS, register state, xAPIC and timer.
They share the guest EPT. OVMF discovers the CPU count via fw_cfg and
installs the MADT with consecutive local APIC IDs and legacy PIC routing.
The default schedule interleaves the L1 vCPUs on one Syle CPU.
The `--host-parallel` profile supports two or four vCPUs.

Build an x86-64 EFI-stub Linux kernel with the M2 guest disk drivers, ACPI, CONFIG_SMP=y and CONFIG_NR_CPUS=2. Use the existing M2 ext2 root as the base. The fixture adds a static test init. It reports the online CPU list and checks its executing CPU after binding to CPU 0 and then CPU 1.

    sh experiments/l1-smp/build-disk.sh "$bzimage" "$rootfs" "$efi_prefix" "$fixture"
    python3 m2/build.py "$build" "$efi_prefix" "$ovmf_code" "$ovmf_vars" --dual-vcpu

Reference boot using a snapshot of the fixture disk:

    qemu-system-x86_64 -machine q35,accel=kvm -cpu host -smp 2 -m 128M \
      -bios /usr/share/edk2/x64/OVMF.4m.fd -drive "if=virtio,format=raw,snapshot=on,file=$fixture/seed.img" \
      -display none -monitor none -nic none -serial stdio -no-reboot

Run the same image on Syle and enter the manager commands c, s and a:

    python3 m2/run.py "$build" "$run_directory" --seed "$fixture/seed.img" \
      --disk "$persistent_disk" --vars /usr/share/edk2/x64/OVMF_VARS.4m.fd

The success marker is SMP_DUAL_PASS. The test init stays idle after reporting its result.

For a four-vCPU run, use a Linux kernel with `CONFIG_NR_CPUS >= 4`,
set `SMP_VCPUS=4` when building the fixture and pass `--vcpus 4` to
`m2/build.py`. Start the same launcher with `--socket`, then run:

    python3 experiments/l1-smp/check-clock.py "$run_directory" --vcpus 4

The checker requires all four CPUs online and verifies per-CPU
affinity, the manager's pause and resume of the same guest, and
VMX and page reclamation on close.

Cold boots with four and eight vCPUs passed with Linux 6.12,
`CONFIG_NR_CPUS=8` and `CONFIG_HZ=250`. Both configurations also passed
the sequential KVM probe on every L1 CPU and retained TSC after the probe.

## Runtime L1 topology

Build once with `--runtime-vcpus`. In the Ring3 manager, enter `v`, a
count from 1 through 128 and Enter before creating the guest with `c`.
The selected count drives OVMF fw_cfg, MADT type 0 entries with physical
xAPIC IDs, CPUID topology and per-vCPU VMCS/LAPIC creation. Targeted IPIs
use those physical IDs. The default runtime profile schedules all L1
vCPUs on one Syle execution CPU. Adding `--host-parallel` starts four
physical VMX owners. Use `--runtime-vcpus --host-cpus N` to select
1–128 host cores at build time. The manager selects the guest count at
creation. vCPU `id` runs on owner `id % N`. The launcher requires N
distinct physical cores in its allowed CPU set and records QEMU thread
affinities in `affinity.json`. Syle uses xAPIC-compatible host APIC IDs.
The runtime profile gives the guest 192 MiB so Linux can create its
per-CPU kernel workers and userspace can create a latency worker per CPU.

Use the same EFI-stub Linux kernel for both fixtures, with
`CONFIG_NR_CPUS=128`, `CONFIG_HZ=250` and `CONFIG_HZ_PERIODIC=y`.

    python3 m2/build.py "$build" "$efi_prefix" "$ovmf_code" "$ovmf_vars" --runtime-vcpus
    SMP_VCPUS="$count" SMP_SHUTDOWN=1 sh experiments/l1-smp/build-disk.sh \
      "$bzimage" "$rootfs" "$efi_prefix" "$fixture"
    python3 m2/run.py "$build" "$run_directory" --seed "$fixture/seed.img" \
      --disk "$persistent_disk" --vars /usr/share/edk2/x64/OVMF_VARS.4m.fd --socket

Run the checker in a second terminal with `count=17` or `count=128`.

    python3 experiments/l1-smp/check-clock.py "$run_directory" --vcpus "$count" \
      --runtime-vcpus --l1-shutdown --l1-boot-timeout 720

The shutdown fixture uses `efi=noruntime` in Linux and keeps ACPI
discovery and UEFI disk boot. PID 1 verifies each affinity and executes
a checksum workload before requesting Linux system halt. The checker
requires halted BSP and AP state, distinct VMCS pages, same-guest
management resume and resource reclamation. It reports Linux's final
clocksource selection.

For the 4 ms scheduler test, rebuild the fixture with `SMP_LATENCY=1`
and add `--l1-latency` to the checker. One thread per vCPU measures 64
absolute `CLOCK_MONOTONIC` deadlines in the same 4 ms phase. The report
gives p50, p99, maximum and the number of wakeups at least one period late.
This measures guest thread wakeup lateness under simultaneous timer
load on the single-host-CPU scheduler. The probe keeps every original
deadline, so the distribution includes accumulated lateness when a
worker falls behind.

The 2026-11-20 cold boots used one Syle and manager build and the same
Linux 6.12 image. The kernel configuration changed only `CONFIG_NR_CPUS`
from the four-host 4 ms checkpoint. At 17 and 128 vCPUs every CPU came
online, ran the pinned checksum and halted. Both manager releases
returned to 262 allocated pages. Both cold boots retained TSC.
The fixed four-physical-core L2 BusyBox regression also passed.

The latency runs shared host logical CPU 10 on an Intel Core Ultra 9
185H. Both used the same 250 Hz kernel and synchronized 4 ms deadlines.

| L1 vCPUs | p50 | p99 | Maximum | At least 4 ms late |
| --- | ---: | ---: | ---: | ---: |
| 17 | 8.817 s | 23.586 s | 24.597 s | 1,088 / 1,088 |
| 128 | 37.826 s | 62.646 s | 89.978 s | 8,191 / 8,192 |

The 17-vCPU run retained TSC. The 128-vCPU run switched to HPET
under load after a 2.466 ms watchdog read-back window exceeded its
125 µs limit. CPU 0's maximum lateness was 65.194 ms and 60.860 ms
in the respective runs. The AP workers accounted for the long tail.
Serial logs and build hashes are recorded under
`efi/build/smp-completion/l1-runtime-128/`.

### AP wakeup breakdown and scheduling changes

Use `--trace-l1-latency` when building the runtime and
`SMP_LATENCY_TRACE=1` when making the latency fixture.
Add `--l1-latency-trace` to the checker to match the per-CPU firmware
and guest timing windows. The firmware timestamps AP run slots, LAPIC
deadline detection and interrupt injection staging on the host's
100 ns reference. Linux supplies each worker's runqueue time from
`/proc/thread-self/schedstat`. The outer KVM thread's host runqueue
counter is in `/proc/<tid>/schedstat` on the host.
The firmware's AP ready time can include outer KVM wait, and Linux
runqueue time can include L1 descheduling. The counters describe
different layers and can overlap. In future-deadline mode, the
first guest runqueue read precedes the start gate.

In the traced 17-vCPU baseline, the longest AP window lasted 108.928 s.
AP 3 spent 104.294 s waiting between runnable Syle slots and received
19,003 LAPIC timer interrupts. Its Linux worker accumulated 198 ms on
the guest runqueue. Over all APs, the maximum deadline-to-poll delay was
15.322 ms and the maximum poll-to-injection-staging delay was 64.922 ms.
On the host, the outer KVM thread's total runqueue wait across the
entire run was under 11 s. Repeated timer handling across AP slots,
combined with expired deadlines in the original probe, dominated the
seconds-long windows. The traced 128-vCPU baseline reached all 128
workers' affinity checks and stopped at an RCU stall that attempted an
NMI IPI. The earlier untraced 128-vCPU baseline completed.

The runtime uses the validated Hyper-V TSC reference page when available.
APs with VMX TSC scaling read the same 10 MHz virtual clock directly.
The runtime falls back to trapped reads if the reference conversion
becomes invalid. An AP can retire a bounded batch of exits in one slot,
so EOI and timer rearming can finish before another round. PAUSE yields
use the host reference and the scheduler skips halted BSP entries with
no interrupt ready. The Linux kernel and 4 ms period are unchanged.

The same fixed-deadline probe, with tracing enabled, measured p99 of
3.610 ms at 17 vCPUs and 2.848 s at 128 vCPUs after the changes.
At 128 vCPUs most calls were already overdue when issued.

Set `SMP_LATENCY_FRESH=1` on the fixture build to report wakeup latency
for future deadlines and count missed periods separately. The threads
remain aligned to the original 4 ms grid. Set `SMP_TSC_WATCH=1` and pass
`--l1-tsc-watch` to the checker to verify the selected clocksource after
the workload and again after 70 seconds of guest time.

| L1 vCPUs | p50 | p99 | Maximum | At least 4 ms late | Skipped periods | TSC after workload and 70 s |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| 17 | 1.046 ms | 3.109 ms | 6.857 ms | 3 / 1,088 | 3 | Passed |
| 128 | 15.500 ms | 19.367 ms | 60.984 ms | 8,184 / 8,192 | 27,564 | Passed |

The 128-vCPU future-deadline run had a maximum AP deadline-to-poll
delay of 20.597 ms and poll-to-injection-staging delay of 34.595 ms.
The longest AP sample window was 1.313 s, with 16.880 ms of Syle
ready wait and 0.092 ms charged to the Linux worker's runqueue.
Both runs halted every CPU and reclaimed the guest's pages.
The existing four-physical-core L2 BusyBox regression passed on four
P-cores. A separate run using three P-cores and one E-core exceeded
the 320 s L2 userspace boot budget.
The follow-up logs are in
`efi/build/smp-completion/l1-runtime-128/latency-fix/`.

### Host core count acceptance

Build an ordinary L1 profile with `--runtime-vcpus --host-cpus 128`.
On a machine with 128 available physical cores, the normal runner selects
one logical CPU from each distinct package/core pair before resuming QEMU.
Select 128 in the guest manager to use one guest vCPU per owner.

On 2026-11-20 the 17-vCPU Linux fixture completed on 6 and 16 distinct
physical cores, including pinned guest work, the 70-second TSC check,
halt and resource reclamation. The timestamps recorded 1,092 six-way
and 3,048 sixteen-way execution overlaps. This machine has 16 physical
cores. A separate oversubscribed KVM topology exercised the 128-owner
image: the BSP brought up 127 APs, Ring3 created a 128-vCPU guest, and
all AP owners acknowledged shared EPT invalidation and released VMX on
destroy. Allocated pages returned to 264. That test ended after creation
and destruction. The 128-physical-core parallel workload still requires
a machine with 128 available cores. Evidence is under
`efi/build/smp-completion/host-core-count/`.

### Runtime L1 on four host cores

Build with `--runtime-vcpus --host-parallel --trace-l1-latency`, then
use the same `SMP_LATENCY_TRACE=1 SMP_LATENCY_FRESH=1 SMP_TSC_WATCH=1`
fixture as for the single-host run. Run `m2/run.py` under `taskset` with
four logical CPUs on distinct physical cores. The runner pins the outer
KVM vCPU threads and records their topology in `affinity.json`. Use the
runtime topology checker with these additional options.

    python3 experiments/l1-smp/check-clock.py "$run_directory" --vcpus "$count" \
      --runtime-vcpus --host-parallel --l1-shutdown --l1-boot-timeout 720 \
      --l1-latency-trace --l1-tsc-watch

At 128 vCPUs each owner runs 32 vCPU VMCS contexts in rotation,
including the BSP on owner 0. The BSP coordinates device exits and IPI
delivery after all four owners retire their entries for the round. The
checker verifies per-vCPU ownership, overlapping guest entries on distinct
physical cores, cross-owner IPIs and EPT invalidation, and resource
reclamation on every owner. This profile boots ordinary L1 guests.

The 2026-11-20 comparison used the same 250 Hz Linux image and the
same future-deadline disk fixtures as the single-host runs above. The
single-host runs used CPU 10. The four-host runs used CPUs 1, 3, 6
and 10 on distinct P-cores of the same Intel Core Ultra 9 185H.

| L1 vCPUs | Host cores | p50 | p99 | Maximum | At least 4 ms late | Skipped periods |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 17 | 1 | 1.046 ms | 3.109 ms | 6.857 ms | 3 / 1,088 | 3 |
| 17 | 4 | 1.305 ms | 2.737 ms | 3.117 ms | 0 / 1,088 | 0 |
| 128 | 1 | 15.500 ms | 19.367 ms | 60.984 ms | 8,184 / 8,192 | 27,564 |
| 128 | 4 | 9.424 ms | 20.514 ms | 1,105.067 ms | 8,128 / 8,192 | 47,159 |

The 128-vCPU run recorded 120,275 four-way VM-entry overlaps and
3,391 cross-owner IPIs. At 17 vCPUs the owner counts were 5, 4, 4, 4
and the trace recorded 19,077 four-way overlaps. Both runs completed
the pinned workloads and halted every vCPU. The manager returned to
its 264-page baseline and released VMX on all four owners. Linux used
TSC after each workload and after the 70-second watch.

The 128-vCPU AP trace showed up to 11.409 ms from LAPIC timer
deadline to detection and 790.851 ms from detection to injection
staging. The four-host run improved the median at 128 vCPUs, with
slightly higher p99 and more missed periods.

Serial logs, CPU affinity, QEMU commands and artifact hashes are under
`efi/build/smp-completion/l1-runtime-128/four-host-runtime/`.

### 128-vCPU interrupt delivery and local TLB invalidation

The four-owner scheduler previously rotated a large guest after one
BSP round or at most two AP rounds. At 32 vCPUs per owner this delayed
completion of multi-exit, interrupt-disabled guest code. The scheduler
now allows up to 16 AP-only rounds on the large topology, checks a 350 µs
rotation budget between rounds and handles a bounded sequence of xAPIC
ICR accesses on the sending vCPU. A group containing a BSP entry
returns after its first round to settle the pending PIC receipt.

With these scheduling changes alone, CPU 127 still spent 352.497 ms
with a timer pending when sampled with IF clear. Its last exit was
INVLPG at `0xffffffff810a8ba0`, which the tested kernel's System.map
identifies as `native_flush_tlb_one_user`. The emulation had issued
a synchronous EPT invalidation on all owners for each guest INVLPG.
On this ordinary L1 profile, APs use native guest INVLPG when VMX
permits it and the direct TSC controls are installed. The trapped
fallback verifies EPT and disabled VPID before relying on the next
VM entry to invalidate local guest translations. Actual EPT changes
continue to use shared invalidation acknowledgements.

In a tagged AP measurement window, `blocked_age` (100 ns units)
records the greatest sampled age of a pending timer while entry could
not stage an interrupt. The associated fields record the last exit RIP,
reason and MMIO address. Gate 1 denotes no selectable LAPIC vector,
2 denotes IF clear, 3 denotes interrupt blocking and 4 denotes an
existing entry event. The observation identifies a point during the
delay. It does not measure the duration of a single guest instruction.

Two consecutive cold boots of the final build used the same 128-vCPU
fixture, kernel, host CPU affinity and 4 ms probe as the previous run.
Each row contains 8,192 wakeups.

| Four-host run | Median | p99 | Maximum | At least 4 ms late | Skipped periods |
| --- | ---: | ---: | ---: | ---: | ---: |
| Previous | 9.424 ms | 20.514 ms | 1,105.067 ms | 8,128 | 47,159 |
| Final boot 1 | 8.755 ms | 30.883 ms | 223.238 ms | 8,037 | 28,509 |
| Final boot 2 | 7.029 ms | 33.043 ms | 132.996 ms | 7,970 | 25,026 |

The maximum and missed periods improved in both boots. The p99 increased.
Boot 1 sampled CPU 127 with IF clear in Linux's `__free_one_page`
during the longest pending-interrupt window. A pending timer still
depends on guest interrupts becoming deliverable and the vCPU obtaining
an execution slot. Logs and artifact hashes are in
`efi/build/smp-completion/l1-runtime-128/tlb-latency/`.

### Isolating the p99 change at 128 vCPUs

The follow-up retained local guest TLB invalidation and used the same
four physical cores, kernel, seed and 4 ms workload. The first variant
restored the two-round, 150 µs AP-only budget and kept bounded xAPIC ICR
handling. Two boots measured p99 of 29.362 and 43.167 ms, maxima of
81.760 and 264.002 ms, and 34,920 and 54,727 skipped periods. Shorter
rounds alone did not consistently lower p99.

Removing the additional ICR handling from that variant gave p99 of
22.409 ms, a maximum of 1,310.153 ms and 49,783 skipped periods in one
completed run. CPU 127's timer had been pending for 1,303.317 ms when
sampled with IF clear at `default_send_IPI_mask_sequence_phys` on an
xAPIC ICR access. A separate cold boot stopped at BSP PIC receipt
validation before the workload. The completed runs retained TSC.
Two contemporary retries of the original four-host binary stopped before
producing latency summaries. Its 20.514 ms p99 is a historical single-run
reference. The runtime retains the previous 16-round implementation. Raw logs are
under `efi/build/smp-completion/l1-runtime-128/tlb-latency/budget-comparison/`.

## Firmware handoff and affinity verification

Linux 6.12.0 disables the BSP LAPIC through the spurious-interrupt vector
register, reprograms the local vectors and timer, then enables the LAPIC again.
The BSP keeps the masked firmware timer's phase across the handoff. Each vCPU
has its own local timer and accepts fixed IPIs. On this PC-compatible profile
the 8259 uses BSP INTR in the IMCR reset mode. In IMCR APIC mode the route
instead requires an enabled BSP LAPIC and an unmasked ExtINT LINT0.

The reference and Syle runs used the same kernel and seed image. This disk
mounts its ext2 root read-only and starts the affinity probe as PID 1.

| Artifact | SHA-256 |
| --- | --- |
| EFI-stub bzImage | `b4542ed81b236eadd8a1d46df5ef9dad7443ff00d4fe98b58dcde07d17c7f5d1` |
| Seed disk | `b4763adfd17b7d18a8cdbf21f223af9e47d245bff4c5f016f73c6cfdaaab307a` |

Both environments printed:

    SMP_ONLINE=0-1
    SMP_PIN requested=0 actual=0
    SMP_PIN requested=1 actual=1
    SMP_DUAL_PASS

Syle schedules the two L1 vCPUs on one execution CPU.

## Clocksource regression

The kernel uses a 250 Hz periodic tick. Before HPET was exposed, its watchdog
compared the 10 MHz TSC against refined-jiffies. The boot CPU initially
received its ticks from PIT IRQ0 and later from its LAPIC. A serial trace from the failing configuration showed 25 PIT
periods elapsed with only 10 IRQ0 receipts in about 100 ms. The watchdog
could consequently measure 976.5 ms of TSC time over 508.0 ms of jiffies.

The dual-vCPU profile now retains elapsed unmasked periodic ticks at the
device and presents them to the PIC or the target LAPIC as its interrupt
request latch becomes available. Both CPUs sample the same host reference
at the RDTSC exit and subtract the same guest origin.

Tick replay alone still produced a 156 ms discrepancy in one of five cold
boots. The profile now publishes an ACPI HPET table for a 32-bit, 10 MHz
main counter at 0xfed00000. Linux can read elapsed time directly for its
watchdog while timer interrupts await delivery. The main counter uses the
host time reference and supports stop, set, restart and 32-bit wrap. The
PIT and LAPIC continue to deliver interrupts. HPET interrupt routing and
legacy replacement mode are outside this profile.

To repeat the check, start the documented Syle launch with `--socket` and
a fresh run directory and disk copied from the seed for each cold boot.
From the repository root run:

    python3 experiments/l1-smp/check-clock.py "$run_directory" --observe 15

The checker records the serial transcript, waits for both affinity markers
and observes the guest for another 15 seconds. It checks Linux's clocksource
switch messages through manager pause and close. Acceptance requires the
kernel to register `hpet`, select and retain `tsc` and the watchdog to report no instability.

Five consecutive cold boots of the clean build passed with the kernel and
seed hashes above. In a separate run, a read-only inspection at manager
pause matched Linux's curr_clocksource pointer to clocksource_tsc and its
watchdog pointer to clocksource_hpet in the same kernel's symbol table.

## KVM on both L1 CPUs

Use a base ext2 root without the SMP probe installed, and a kernel with
built-in KVM and KVM_INTEL. These commands add a 64-bit L2 probe to the
SMP disk and build a Syle runtime with both features:

    sh experiments/l1-smp/build-disk.sh "$bzimage" "$rootfs" "$efi_prefix" "$fixture" --nested
    python3 m2/build.py "$build" "$efi_prefix" "$ovmf_code" "$ovmf_vars" --dual-vcpu --nested

Boot the resulting disk with the reference QEMU command above. For Syle,
use the documented launcher with `--socket` and a new disk copy, then run:

    python3 experiments/l1-smp/check-clock.py "$run_directory" --nested

The checker selects Ring3's nested boot command (`n`). An ordinary create
(`c`) continues to hide VMX. CPU 0 and CPU 1 each have their own VMXON
and VMCS12 state, hardware VMCS02 and composed EPT cache. A nested VM exit
returns to the VMCS01 and register bank of the L1 CPU that entered it.

The two tests run sequentially. PID 1 binds itself to a single L1 CPU and
checks its CPU number. Its child inherits that affinity, opens /dev/kvm
and creates a fresh VM with one 64-bit vCPU. Three KVM_RUN calls must
produce OUT 'A', OUT 'B' and HLT. The probe checks the final RIP (0x18)
and the 64-bit R8 and RAX values (0x1234567800000042) before reporting
success for that L1 CPU. This exercises two independent L2 instances.

For additional L1 CPUs, pass `SMP_VCPUS=N` to the fixture builder and
`--vcpus N` to the runtime builder and checker. The same probe runs
sequentially on every L1 CPU.

The reference boot and two clean Syle cold boots passed with seed SHA-256
`22ab225f6ba1ecadb32411f78c2b6f4130802a019cd026317db70e599612219e`
and the bzImage hash above. Both Syle runs retained TSC through the 15-second
post-probe observation and returned to the original page count on release.

### Interleaved KVM workers

Build a separate fixture with `build-disk.sh ... --concurrent` and use the
same Syle runtime built with `--dual-vcpu --nested`. Run the fixture on
reference KVM using the QEMU command above, then run it on Syle with
`m2/run.py ... --socket` and the serial checker:

    python3 experiments/l1-smp/check-clock.py "$run_directory" --concurrent

The two workers bind to L1 CPU 0 and CPU 1. They both create their own
64-bit L2 and report ready before the coordinator releases either
worker. The coordinator releases both first entries before waiting for
their exits, then alternates subsequent resumes. Each worker checks eight
I/O exits and a final HLT. The L2s share the same guest physical layout, with
different R8 seeds and RAM contents at GPA `0x800`. On every exit the probe
checks RIP, RCX, R8, R9, R10, the updated RAM word and an adjacent sentinel.
The checker verifies all 18 exit records, checks TSC, and confirms
that VMX and page allocation return to baseline after closing the guest.

Reference KVM and three Syle cold boots passed the interleaved state
checks with seed SHA-256
`3b136997cda8956e0c0725f3aeeec34764c512ebc2f688750090b24b69b4258f`.
All Syle runs returned pages to baseline. Two kept TSC through the
15-second observation. In the second run, after both probes passed,
Linux reported excessive watchdog read-back delay on CPU 1 and switched
from TSC to HPET.

### Migrating one L2 vCPU

Build the disk with `build-disk.sh ... --migrate` and use the
`--dual-vcpu --nested` runtime. The reference boot command above runs the
same probe. For Syle, start `m2/run.py ... --socket` and run:

    python3 experiments/l1-smp/check-clock.py "$run_directory" --migrate

The probe creates one KVM VM, one vCPU and one RAM mapping. It pins the
same thread to L1 CPUs 0, 1 and 0 before the three KVM_RUN calls. The
probe checks the actual CPU before entry and after exit. It retains the
same vCPU file descriptor and checks RIP, RCX, R8, R9, R10, the updated
word at GPA 0x800 and its adjacent sentinel at every exit.

The two I/O exits stop at RIP 0x19. The second exit increments R8 and
continues the first run's memory accumulation. After the second migration,
HLT returns at RIP 0x1e with RCX zero and the same final R8 and RAM word.

The reference KVM run and both Syle cold boots passed the migration checks
with seed SHA-256
`a97d34f1d43c9c8f6cdb43ba49250358fdd60787cfed94d2e34f14f659e87761`.
Both Syle runs released the VMX and EPT resources and returned pages to
baseline. The second run fell back from TSC to HPET after the migration
probe completed, during the 15-second observation.

### Linux as a two-vCPU L2

L2 boots from initramfs and needs no virtual disk for this nested
virtualization check. The fixture disk belongs to L1 and carries the
runner, L2 kernel and initramfs.

Build the fixture with `build-l2-smp-disk.sh`. It needs a two-CPU
EFI-stub Linux image, the M2 base ext2 root, a GNU-EFI prefix and
`gen_init_cpio` from a Linux build. It packages a statically linked BusyBox
from `PATH` or the `BUSYBOX` environment variable. The optional last argument
supplies a different kernel for L2 while keeping the L1 kernel fixed.

    sh experiments/l1-smp/build-l2-smp-disk.sh "$bzimage" "$rootfs" "$efi_prefix" "$gen_init_cpio" "$fixture" "$l2_bzimage"
    "$fixture/l2-run" "$fixture/l2-kernel" "$fixture/l2-initrd" --smp-shell
    python3 experiments/l1-smp/check-clock.py "$run_directory" --l2-smp

The fixture uses one KVM VM with two vCPU file descriptors on separate L1
CPUs. Its ACPI topology describes two local APICs and the KVM I/O APIC.
PID 1 checks both CPU affinities, runs two pinned workers and opens an
interactive BusyBox shell on the L2 serial console. At `L2 busybox # `,
try `uname -s`, `cat /sys/devices/system/cpu/online` and `halt -f`. The
checker sends these commands plus a per-run token through the serial connection
and checks the replies. The runner waits for both vCPUs to enter KVM's HALTED
state with interrupts disabled. The checker also verifies Syle's resource
release and the L1 clocksource.

For a four-vCPU nested run, build the fixture with `SMP_VCPUS=4` and
use `--vcpus 4 --nested` when building the Syle runtime. Both Linux kernels
need `CONFIG_NR_CPUS >= 4`. The same host KVM reference invocation accepts
`--smp-shell 4` with four CPUs available in its affinity mask. Select the
matching guest count in the Syle serial checker:

    python3 experiments/l1-smp/check-clock.py "$run_directory" --l2-smp --vcpus 4

It verifies the L2 online CPU list, bound work on every L2 CPU, serial
command execution and halted state on every L2 vCPU. L2 uses initramfs.
The four-vCPU fixture passed these checks on native KVM. On Syle's
single-host-CPU schedule, the BSP's periodic LAPIC interrupt could take
longer than the 4 ms tick while other APs spun in `cpuhp_ap_sync_alive`.
Syle now yields the AP's execution slot on L2 PAUSE and briefly postpones
APs spinning with interrupts disabled. This allows the BSP to finish the
startup handshake.

For a timer-pressure comparison on one host CPU, build the fixture with
`L2_MIN_TIMER_PERIOD_US=20000`. The fixture sets the KVM periodic LAPIC
interval floor in L1 and restores its original value when the runner
exits. This changes the delivered periodic timer rate. The L2 kernel,
initramfs and boot parameters can stay the same. Use
`--l2-boot-timeout 480` for longer serial runs.

With the 20 ms floor, the original Linux 6.12 and initramfs passed on
Syle. All four pinned workers completed, BusyBox reported CPUs `0-3`
and executed commands over serial, and all four KVM vCPUs halted.
The manager resumed the same L1 guest after the L2 halt and reclaimed
the VMX and EPT resources on close. At the original 4 ms periodic
interval, long interrupt service can still starve kernel threads after
secondary CPU bring-up.

### Runtime host scheduling with a nested guest

For a 16-vCPU Linux guest at both levels, build the L1 fixture with
`SMP_VCPUS=16` and kernels configured for at least 16 CPUs. Build Syle
with `--runtime-vcpus --host-cpus 16 --nested --nested-vmx-timer`.
Use `--host-cpus 4` to share each physical owner among four L1 vCPUs.
Both configurations use the same fixture, including the L2 initramfs.

    python3 m2/run.py "$build" "$run_directory" --seed "$fixture/seed.img" --disk "$disk" --vars "$ovmf_vars" --socket --host-parallel
    python3 experiments/l1-smp/check-clock.py "$run_directory" --runtime-vcpus --vcpus 16 --l2-smp --host-parallel --l2-boot-timeout 300

The checker enters the vCPU count in Ring3, starts the nested boot profile
and checks the online mask, per-CPU work and serial shell in L2. After
halt it checks each owner's entry overlap and EPT invalidations, same-guest
resume and page reclamation.

On 2026-11-20 the runtime four-owner/four-vCPU regression entered BusyBox,
reported CPUs `0-3`, ran all four pinned workers, echoed a serial token
and halted. All three remote owners recorded overlapping L2 entries
and owner-local EPT invalidations. Ring3 resumed the same L1 and guest
pages returned to baseline on close. The serial transcript, affinity
and result are in `efi/build/smp-completion/runtime-nested/four`.

In a separate live-guest check with 16 L1 and 16 L2 vCPUs sharing four
host cores, VMCS02 samples showed execution on all 16 vCPUs before the
manager paused the guest. Each owner ran four L1 vCPUs. All three remote
owners recorded L2 overlap and composed EPT invalidations. Same-guest
resume and close succeeded, and allocated pages returned to 264.
See `efi/build/nest4x16-livevmcs.result` and the corresponding run directory.

With the original Linux 6.12 HZ=250 kernel and initramfs, native KVM
passed the 16-worker, BusyBox and halt checks. Early Syle runs stalled in
`cpuhp_ap_sync_alive`; the four-host log also showed an RCU stall in
`cpuhp/1`. Exposing KVM's TSC deadline capability allowed all 16 L2 CPUs
to come online on both host configurations. Deadline support alone still
timed out before BusyBox.

On the runtime parallel path, L0 allows a spinning L2 to use its VMX
time slice after AP startup. A reflected exit can run its owning KVM
vCPU in the current scheduling round. A remote owner can service a
bounded sequence of register-only VMREAD/VMWRITE exits with interrupts
disabled, saving and restoring the host state once per sequence. On the
larger host configuration the scheduler spaces out full AP rounds so the
BSP can finish sending SIPIs and service its own exits.

Both four shared cores and 16 dedicated cores passed the 300-second
BusyBox boot check. L2 reported `0-15` and `lapic-deadline`, completed
all 16 pinned workers, echoed a fresh serial token and halted all vCPUs.
Ring3 resumed the same L1 and returned allocated pages to 264 on close.
The dedicated run observed 10 simultaneous 16-owner L1 entry intervals.
Every remote owner recorded overlapping L2 execution with a peer; the
16-owner L2 overlap counter was zero. Results, serial transcripts and
physical core assignments are under
`efi/build/smp-completion/runtime-nested/fix-Htn9Qe/` (`final4` and
`stride`).

### Host parallel VMX and INVEPT

The `smp-nested` hardware fixture validates two separate host CPU owners
at a shared L2 barrier and checks local VMX teardown. The
`smp-nested-local-invept` fixture additionally verifies real per-owner
INVEPT and the remote owner's cache behavior. Run both with KVM and two
QEMU vCPU threads bound to distinct physical cores. The success markers
are `SMP.N32B_PASS` and `SMP.N34B_PASS`.

The Ring3-managed profile also supports two or four Syle host CPUs. Build
with `--host-parallel`. The launcher reads the host CPU count from the build
and uses QMP to pin each QEMU vCPU thread to a distinct physical core before
boot. Use `taskset` around the launcher to choose the eligible cores.

    python3 m2/build.py "$build" "$efi_prefix" "$ovmf_code" "$ovmf_vars" --dual-vcpu --nested --host-parallel
    python3 m2/run.py "$build" "$run_directory" --seed "$fixture/seed.img" --disk "$disk" --vars "$host_vars" --socket --host-parallel
    python3 experiments/l1-smp/check-clock.py "$run_directory" --l2-smp --host-parallel

Run the launcher and the checker in separate terminals. For four CPUs,
build the fixture with `SMP_VCPUS=4`, build the runtime with
`--vcpus 4 --nested --host-parallel --nested-vmx-timer`, and pass
`--vcpus 4` to the checker. Leave `L2_MIN_TIMER_PERIOD_US` unset for the
original 4 ms period with the 250 Hz kernel.

Each L1 vCPU has a private VMX owner and VMCS on its assigned host CPU.
VMCS02 runs on the same owner. The BSP waits for the running vCPUs to
exit before emulating shared devices or changing EPT. Shared EPT invalidation
waits for a hardware IPI receipt and local INVEPT from every AP.
Composed EPT invalidation runs on the owning CPU.

The checker verifies overlapping native VM-entry intervals, every L2
exit state after Linux halt, the same guest after pause and resume, and
release of every owner and all guest pages. For four CPUs it requires
one common overlap interval across all four L1 entries and checks that
each L2 AP overlaps the BSP at least once. It also reports how many VM entries
overlapped across all four L2 CPUs. The APs sleep outside VMX operation
after destroy. `affinity.json` and `serial.log` contain the run evidence.

With the original Linux 6.12 kernel and initramfs (matching both original
SHA-256 digests), a cold boot at the 4 ms period reached BusyBox, ran all
four bound workers and halted every L2 vCPU. The serial checker observed
98,462 four-way L1 overlap groups and 320 shared EPT acknowledgements
from each AP. After pause and resume, the manager reclaimed the guest
pages and VMX resources. Other cold trials at the same period stalled
after all four L2 CPUs came online. The captures and original payloads
are in the local build directory `efi/build/smp-completion/four-host-4ms`.

On the slow path, LAPIC timer interrupts repeatedly interrupted
`handle_softirqs` while Linux stopper work waited to run. The accelerated
four-core profile enables VMCS02 TSC scaling so L2 can read the same 10 MHz
clock without a VM exit. It derives the multiplier and offset from the
verified host reference page and applies L1's VMCS12 offset. If the reference
page becomes invalid or L1 requests RDTSC exits, Syle uses the emulated path.
The LAPIC timer period stays at 4 ms.

#### Four-core cold-boot results at 4 ms

On 2026-11-20, three consecutive cold boots passed with
`--vcpus 4 --nested --host-parallel --nested-vmx-timer` and
`L2_MIN_TIMER_PERIOD_US` unset. Each run used a fresh QEMU process,
UEFI variable store and disk copy. QEMU vCPU threads 0–3 ran on host
logical CPUs 1, 3, 8 and 10, on four distinct physical cores.

| Cold boot | Four L2 CPUs online (guest s) | Four pinned workers passed (guest s) | Four-way L1 / L2 entry overlaps | BusyBox and halt |
| --- | ---: | ---: | ---: | --- |
| 1 | 22.905 | 49.465 | 62,955 / 1 | Pass |
| 2 | 23.902 | 49.044 | 76,340 / 1 | Pass |
| 3 | 25.099 | 52.672 | 58,144 / 1 | Pass |

In every run, BusyBox reported CPUs `0-3`, echoed a unique serial token,
and halted all four L2 vCPUs. L2 selected TSC. Each AP acknowledged 319
shared EPT invalidations. The manager resumed the same L1 guest and
reclaimed its VMX, EPT and memory resources on close.

The original Linux 6.12 payloads matched these SHA-256 digests.

- Kernel (`CONFIG_HZ=250`, `CONFIG_NR_CPUS=8`) `25139a53c91d4419e386480e92d44bcf9be3d21d7bb911a02d56d0de66a765a5`
- Initramfs `f5ec47aadd7710509e7093aeb2a64f89f7428d07de62edac0b5f6bd76af4cedc`

The raw serial and affinity records are in the local build directory
`efi/build/smp-completion/four-host-4ms/stability`.

The 100 Hz L2 fixture passed native KVM and two Syle cold boots with
seed SHA-256 `322bf5ba4c292116f06ed22bba9e7dbc01072796433af9eaabb6f7544634f2dc`.
The original 250 Hz kernel also reached both affinity markers and
both vCPUs halted. A VMX preemption on a dual-vCPU L1 retains the L2 VMCS
and register bank until its next run slot. Pending L1 LAPIC interrupts
are reflected with their acknowledged vector when VMCS12 enables
external-interrupt exiting and acknowledgement on exit.

Short groups of HPET and TSC reads with guest IF clear keep either L1
CPU's watchdog sample from including a peer run slot. The final
interleaved-L2 regression kept the L1 TSC through a 60-second
observation. The L2 kernels run their own clocksource watchdog.

The 250 Hz fixture also passed the full serial checker, including page
and VMX release and the 15-second L1 clock observation. Both kernels
completed the native KVM check using the same inputs as their Syle run.
On the final Syle runtime, a separate load run kept TSC selected while
both pinned L1 tasks performed 60 seconds of computation.

With the original 250 Hz kernel, the interactive BusyBox fixture passed
both native KVM and the Syle host-parallel run. The Syle serial transcript
shows command replies, both L2 vCPUs halted, and VMX and page release after
resuming and closing the same L1 guest.

### L2 clocksource

Add `--trace-l2-clock` to the dual-vCPU nested Syle build, regenerate the
SMP disk fixture, and run the regular serial checker with a clock interval:

    python3 experiments/l1-smp/check-clock.py "$run_directory" --l2-smp --host-parallel --l2-clock 30

The checker samples the L2 clocksource three times, with two nominal
30-second idle windows and no serial output between samples. At each sample
`l2-clock` records the local LAPIC and IRQ0 counts from `/proc/interrupts`
and alternates tagged RDTSC reads on L2 CPUs 0 and 1. The optional Syle
trace pairs tagged reads with the host's 100 ns reference counter and the
physical TSC at VM exit. Interrupt rates use the actual host elapsed time.
The trace is emitted after shutdown.

The original 250 Hz fixture both matched the host counter and had a
0-tick inter-vCPU bias across 24 samples, but delivered only about 89–90
and 134 local timer interrupts per host second. There were no IRQ0 events
in these windows. The same kernel delivered about 251 local timer interrupts
per host second on both CPUs under native KVM. The L2 watchdog compared TSC with `refined-jiffies`,
which falls behind when the periodic timer cannot deliver each tick.
Advertising the KVM TSC deadline timer alone still reproduced the issue.

The SMP runner now supplies a clocksource-only HPET. Its counter uses
`CLOCK_MONOTONIC_RAW` in L1 and advances independently of L2 timer
interrupts. L2 Linux can still use its normal watchdog, with HPET as the
reference and TSC as the selected source. LAPIC interrupt delivery is
unchanged, and LOC counts can still be below the configured tick rate.
In a cold host-parallel run of the 250 Hz fixture, both Linux guests
retained TSC through roughly 75 host seconds between the first and last
L2 sample. The L2 scheduler clock reported stable, and the usual shutdown
and resource release checks passed.

### L2 LAPIC tick rate

For the accelerated clock-event profile, add both `--nested-vmx-timer`
and `--trace-l2-clock` to the host-parallel build, and build the SMP seed
with `L2_CLOCKEVENT=tsc-deadline` to require deadline support. By default
the runner queries KVM and advertises TSC deadline when available. Set
`L2_CLOCKEVENT=lapic` to reproduce the legacy LAPIC clock-event profile.
Then run:

    python3 experiments/l1-smp/check-clock.py "$run_directory" --l2-smp --host-parallel --l2-clock 15 --l2-tick-hz 250

The tolerance is 5% for each vCPU in each window. The trace counts L0
delivery of L1 LAPIC timers, virtual VMX timer expirations reflected to
L1, and L2 LAPIC vectors submitted and delivered via VMCS02. The guest
counts its own handler invocations independently.

In the slow path, L0 delivered nearly every L1 timer and L2 received
nearly every vector submitted by L1. Temporary KVM diagnostics in L1
showed that after L2 switched to one-shot clock events, L2 rarely had a
second expiry pending to merge. Expiry to reprogramming took about 5 ms
on one CPU and 11 ms on the other in the instrumented run. The next
interval programmed by L2 averaged 2.5–3.1 ms. Adjusting idle polling
alone did not solve the shortfall.

The accelerated path lets KVM use a virtual VMX preemption timer backed
by the host clock. L2 programs absolute TSC deadlines rather than
relative LAPIC counts. The runtime batches VMCS access on the remote
owner and uses a validated shared host reference page when available.
It retains a short VMX slice near expiry and longer slices away from it.
The L2 HPET remains the clocksource watchdog reference.

With the original 250 Hz kernel in both guests, the final acceptance run
measured 247.1 and 247.9 interrupts/s on CPU 0, and 246.5 and 247.6 on CPU 1
over two roughly 20-second host windows. Both clock checks retained TSC;
the BusyBox command round trip, VM-entry overlap, and managed teardown
checks also passed.
