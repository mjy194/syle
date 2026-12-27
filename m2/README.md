# UEFI disk guests

Run from the checkout root on the Intel nested-KVM host used for the graphics checkpoint. The profile uses the accepted 64 MiB GPT disk with an EFI system partition, an EFI Linux kernel and an ext2 root. Paths beginning with NEW must be unused. Build tools include CMake 3.20+, Ninja and the x86-64 GNU toolchain. The build stages the checkout and the profile-specific platform sources together under the output directory.

```sh
python3 m2/build.py NEW_BUILD GNU_EFI_PREFIX GUEST_OVMF_CODE GUEST_OVMF_VARS
python3 m2/run.py NEW_BUILD NEW_RUN --seed SEED_DISK --disk WRITABLE_DISK --vars HOST_OVMF_VARS
```

The runner copies the seed when the writable disk is first created. Reuse the writable disk with a fresh run directory for subsequent launches. The build uses the guest firmware passed on its command line. The runner uses the host code image at `/usr/share/edk2/x64/OVMF_CODE.4m.fd` and makes a private copy of the supplied host variables. Add `--display gtk` for a host framebuffer window. Management and shell input use the serial terminal.

| Key | Operation |
| --- | --- |
| c | Create a fresh guest using the backing disk |
| s | Start or resume the guest |
| a | Forward serial input to the guest |
| Ctrl-] | Return to management while the guest continues running |
| p | Pause the guest and retain its execution state |
| d | Destroy the guest and release its resources |
| q | Destroy any remaining guest and exit management |

New managed images include SMP and all three slot configurations. Add `--host-cpus 2 --vm-pool 1,1,1` to the run command for three guests on two host CPUs. Use `--vm-pool 2,1,0` for two guests or `--vm-pool 2,0,0` for one two-vCPU guest. Each launch needs a fresh run directory. B and C share an immutable 64 MiB seed (`--second-seed`, defaulting to `--seed`) with separate volatile writes. The fixed M4 probe is excluded.

Build with `--runtime-vcpus` to default to the single-guest `v` command. Enter a count from 1 through 128 before creating the guest. In multi-guest menus select A/B/C with `a`/`b`/`t`, then `1` through `4` to set the next CREATE width or `0` for the slot default. Each multi-guest width must fit the online CPU count.

An optional ESP `/syle/runtime.cfg` supplies `menu hosts A B C` on one line. For example `1 0 4 0 0` selects the interactive single-guest menu, MADT discovery and four default guest CPUs. Without this file a numeric `host_cpus` in `/syle/boot.cfg` overrides the loader default. Explicit host counts must be available. See [runtime configuration and limits](../hvpp/docs/phase7-runtime.md).
For these guests, `restart=guest` (the default) restarts Windows in place.
On guest shutdown the Syle manager displays the powered-off VM. Press 1 or Enter to power Windows on again.
Set `restart=host` in the same file to request a full machine reboot when
Windows issues a reset. Linux guest vCPU count is selected independently. Guest vCPUs share VMX owners when necessary, and additional
online host CPUs wait for work when the guest has fewer vCPUs.
Use `m2/run.py --host-cpus N` to change the QEMU topology for the same image. The runner
pins one KVM thread per distinct physical core within its allowed CPU set. See the
[L1 SMP acceptance procedure](../experiments/l1-smp/README.md#runtime-l1-topology).

The parallel runtime accepts up to 16 L1 vCPUs for the nested boot profile
when built with `--nested`. Use `v` to select the count and `n` to
create the guest. For the tested configurations and current Linux boot
limits, see [runtime nested SMP](../experiments/l1-smp/README.md#runtime-host-scheduling-with-a-nested-guest).

Multi-VM management requires a serial console. Use the terminal directly or pass `--socket` for an external client. The runner rejects `--check` and `--no-serial` whenever the selected configuration has multiple VMs, including after a `--vm-pool` override.

The M4 `--domain-probe` build fixes the host CPU count at two and rejects `--vm-pool`. Rebuild older probes in a fresh directory so the runner can identify them by the `domain-probe` marker and enforce `--host-cpus 2`.

For repeatable single-VM acceptance, add `--check` to the run command. This writes a fresh token to `/persist/probe.txt` on the writable disk. It checks the same shell after pause/resume and 130 seconds of idle running, remounts the root read-only before destroying the guest, checks the token after a fresh boot, and checks resource release for both generations. Each run stores its serial transcript and QEMU command in its run directory. `--idle SECONDS` selects another observation interval. `--socket` exposes the same serial stream to a separate client instead.

## Acceptance on 2026-11-18

Two independent QEMU/KVM launches used the same writable backing file. Each launch created two guest generations and ended with management exit status zero. Evidence is under `efi/build/m2-run-v1/serial.log` (130 seconds of running idle) and `efi/build/m2-run-v2/serial.log` (5 seconds, randomized disk token). All four releases returned to 262 allocated pages, with VMX inactive and the EPT and disk adapter released. A read-only offline e2fsck of the second GPT partition after both launches returned zero. The built kernel passed the ELF loader contract. Display pixel verification for the base profile is recorded in [the graphics checkpoint](../docs/firmware-graphics.md).

Each run recorded two L1 WBINVD attempts. With the preceding graphics checkpoint, the cumulative ledger is 85 observed plus one historical capture uncertainty, giving a conservative upper bound of 86. The idle interval exercised a running guest. The host clock's maximum sampling gap still bounds pause/resume.

For the optional single-vCPU nested KVM profile, add
`--nested` to the build command. The Ring3 menu then offers `n` for nested
guest creation alongside `c` for ordinary creation. See the
[L2 Linux direct64 acceptance](../experiments/m4-linux-kvm/README.md#single-vcpu-l2-linux-direct64).
For an interactive L2 boot with the recovered 250 Hz kernel, use the
[shell disk and serial instructions](../experiments/m4-linux-kvm/README.md#interactive-shell-on-the-original-250-hz-kernel).
The [writable L2 disk profile](../experiments/m4-linux-kvm/README.md#l2-linux-with-a-writable-disk-root)
boots Linux from ext2 on virtio-blk and checks a shell-written file across
two L2 cold starts within one L1.

## Windows disk boot experiment

Install the ACPICA compiler (`iasl`) to build the Windows PCI root description.
Build the single-vCPU Windows profile and point the runner at an independent,
writable qcow2 copy. The profile provides 1 GiB of guest RAM and starts the
outer VM with 2 GiB. The launcher still uses the M2 seed during Syle startup.
Guest disk requests go to the supplied qcow2 through Syle's virtio-blk device.

```sh
python3 m2/build.py NEW_BUILD GNU_EFI_PREFIX GUEST_OVMF_CODE GUEST_OVMF_VARS --windows
python3 m2/run.py NEW_BUILD NEW_RUN --seed SEED_DISK --disk WINDOWS_COPY.qcow2 --disk-format qcow2 --disk-snapshot --vars HOST_OVMF_VARS --display gtk
```

For the four-core Windows profile, append `--vcpus 4 --memory-mib 4096 --host-parallel`
to the build command. The same runner reads that profile, reserves 5 GiB for
the outer VM and pins its execution threads to four distinct physical cores.
Windows receives 4 GiB of RAM. In a cold boot, the Windows kernel reported
four active processors and 1,046,594 physical pages (3.99 GiB).

For nested VMX in the fixed four-core profile, also pass `--nested` at build time.
At the serial menu, press `n` to create the nested guest and `s` to start it.
The local launcher selects this build with `./dev.sh --nested` and accepts
`--persist` to write to the saved Windows disk.

On 2026-11-23, a snapshot of the saved Windows 11 disk reproduced service
error 31 on this profile. The registered VT_Driver.sys (SHA-256
`dd8fe254d350ee880bdaae1dbd8ba1902a12607058f5e440a80bc26a41421035`)
passed its CPUID VMX check. On guest CPU 0 its first VMXON at image offset
`0xa101` supplied guest physical address `0x1bcd9a000`. That page is in the
Windows high RAM bank. The nested instruction handler only reads the revision
from low RAM, and its VMX model validates region pointers against 32 bits.
That build returned VMfailInvalid and the driver unwound before VMCLEAR.

After the control-page fix, VMXON and VMCS regions use the guest RAM ranges
and the four-core 4 GiB profile uses its advertised 36-bit address width.
A cold boot using the saved disk in snapshot mode passed the previous failure
and reached register-form VMWRITE (exit 25, instruction bytes `0f 79 c1`,
RAX `0x4000`). Syle stopped the guest there. The driver did not reach RUNNING.
The release log returned from 0x40d pages to the same baseline and recorded
EPT release. See `efi/build/win11-queue-recheck/wnest-high-test/serial.log`.

The register-form VMCS access path now uses the same privileged long-mode CS
check as the disk runtime. On a fresh four-core boot the driver passed field
`0x4000` and next attempted the absent MSR bitmap field `0x2004`. M2 now
reports VM-instruction error 12 to L1 on access to an absent VMCS component.
Two subsequent snapshot boots advanced to guest PAT field `0x2804`.
The diagnostic run recorded a general-protection fault on RDMSR `0x38f`
(IA32_PERF_GLOBAL_CTRL) at driver offset `0xc2a6`. The Windows CPU profile
exposes no architectural PMU. Windows subsequently wrote `0xc00` to LAPIC
ICR low, an unsupported logical NMI request. The guest stopped and Syle
released its resources. HyperPlatform startup is still pending acceptance.
The exception and subsequent stop are recorded in
`efi/build/win11-queue-recheck/wnest-diag-test/serial.log`.

The example discards disk writes at exit so the next launch sees the same boot entry.
Omit `--disk-snapshot` to persist changes on the copy.

On the serial management terminal, press `c` to create the guest and `s` to
start it. Press `a` once the manager reports `M2 running` to attach. Watch
the framebuffer for Windows Boot Manager. The original VM in this experiment used AHCI.

For interactive Windows use, rebuild the Windows profile and launch with
`--display gtk`. Click the QEMU window to capture the keyboard and mouse;
`Ctrl+Alt+G` releases them. The management terminal remains the serial
console. The Windows ACPI tables advertise a PS/2 keyboard and mouse to
the inbox i8042 driver. Syle uses the dedicated outer Q35 PS/2 devices for
key and relative pointer data, keeps reset and output-port commands local,
and routes keyboard IRQ 1 and mouse IRQ 12 through the guest I/O APIC.
Existing builds must be restarted with the updated firmware and ACPI tables.

A Windows 11 image originally configured for AHCI reached the desktop in the
1 GiB reference KVM guest. Switching its boot disk to virtio-blk produced
`INACCESSIBLE_BOOT_DEVICE (0x7B)`. Installing the Windows 11 x64
`viostor` driver on the copy while booted via AHCI with a second virtio disk
attached, then shutting down, allowed a cold boot to the desktop from a
legacy virtio-blk disk in reference KVM.

With a single-CPU ACPI description, CR8 support and guest exception delivery,
Syle ran instructions in `ntoskrnl.exe`. A one-time Windows boot entry on the
copy and disposable disk writes made the normal boot repeatable. Reading the
kernel's exported `KiBugCheckData` initially showed `0x5D`. The Windows
profile now exposes MTRR, MCA and PAT with guest-owned MSR state, applies
MTRR changes to EPT mappings, and loads the guest PAT on VM entry.

Cold boots of the same disk passed that CPU check and reached
`HalpInitializeTimers`. The guest reported `0x5C` with arguments
`0x110, 0x05250631, 0x14, 0xffffffffc0000001`. The matching ntkrnlmp
symbols (GUID 0762CF42-EF7F-3E81-16EF-7329ADAA09A3, age 1) place the
failure in `HalpTimerSelectRoles`: the guest could not select a clock
interrupt timer. Its timer list contained a TSC near 10 MHz, a 3,579,545 Hz
ACPI PM timer and a local APIC timer with frequency zero. In a separate
cold boot, enabling the always-running APIC timer CPUID flag changed the
reported APIC capabilities from 0x6863 to 0x0863 but left the frequency
at zero and reproduced the stop.

The Windows ACPI tables now describe one I/O APIC at 0xfec00000 and a
10 MHz HPET at 0xfed00000. The first HPET comparator supports one-shot
and periodic interrupts on GSI 3. With the comparator present and the
I/O APIC omitted, the guest advanced to `HalpTimerConfigureInterrupt`,
where `HalpInterruptGsiToLine` returned 0xc0000225 (timer problem 0x10).
With both devices present, Windows programmed the GSI 3 redirection
entry, enabled the comparator and executed `MiUnlockWorkingSetShared`.
In a subsequent cold boot the LAPIC accepted 1,806 external interrupts and
retired 1,806 EOIs before Windows stopped at the performance LVT write.
Kernel samples reached the PCI configuration-space enumeration routines.
The EPT MMIO path checks NX and effective page permissions against VM-exit
evidence and completes missing A/D bits for the emulated device page.
After accepting the LAPIC performance LVT configuration, the guest wrote the
RTC calendar through port 0x71, including BCD century 0x20 in register 0x32.
The guest now owns a writable 2000–2099 calendar and its reference clock keeps
ticking across date writes. A cold boot then accepted and acknowledged
45,043 interrupts before stopping on an intercepted RDTSC immediately after
STI. The matching kernel image places it at RVA 0xbd5570. TSC emulation now
clears the STI shadow when committing that instruction.
Two cold boots advanced past RDTSC to the word read of PM1_STS at 0xb000
in `HalpAcpiPmRegisterReadPort`. The Windows profile implements the PM timer
status bit, write-one-to-clear, and the corresponding enable bit. An enabled
timer event asserts SCI on GSI 9 while SCI_EN is set.
After the PM1 change, Windows probed port 0x5658 with the VMware signature in
EAX. The unclaimed port now returns all ones for a dword read. Windows then
wrote a word at the legacy virtio-blk BAR offset 0x14. The read-only capacity
field ignores writes and retains its original value. The next cold boot reached
`HalpApic1WriteIcr` with disk status 7, an assigned queue PFN and PCI command
5 (I/O and bus mastering enabled). The guest wrote ICR 0x4001f, a fixed
self-IPI using priority class one. An independent symbol-sampled run reached
the same instruction at kernel RVA 0x42bee3 and read zero from KiBugCheckData.

With priority-class-one fixed IPIs supported, Windows viostor.sys read the
legacy interrupt status register at port 0xc013. A longer run completed NTFS
boot I/O. At one sample, all 21,480 Windows queue notifications had matching
GSI 5 interrupt deliveries and positive driver ISR reads, with the available
and consumed indices equal. The matched Ntfs.sys symbols showed NTFS reading
its boot sector, then creating cache maps for internal streams. Windows later
executed CPUID at user address 0x00007ffda5b1b767. At that exit the monitor
had accepted and retired 526,017 interrupts and the guest bugcheck data was
zero. The user-segment identity check now recognizes Windows I/O APIC
ownership. A subsequent release diagnostic identified Windows CS 0x33,
access rights 0x20fb, and SS 0x2b, access rights 0xc0f3. Long-mode user CS
can have its granularity bit clear, and the Windows profile accepts both
granularities while checking segment privilege and user page permissions.

A separate cold boot with the updated checks stopped on a guest single-step
debug exception (VM exit interruption information 0x80000301, qualification
0x4000) at the entry to `KiSystemCall64Shadow`, kernel RVA 0xbb3200.
KiBugCheckData was zero at the stop. The Windows profile now lets VMX deliver
#DB through the guest IDT after the Windows I/O APIC handoff. PIC
initialization preserves that decision. The vCPU switches DR6 on entry and
exit so the Windows handler can read and clear the single-step status bit.
MOV DR instructions remain intercepted and hardware breakpoints stay disabled.

Two cold boots with live guest-memory inspection subsequently stopped on a
CR4 write during a Windows global TLB flush. The matching kernel symbols
place the writes at KiStackAttachProcess+0x2e5 and
KiUnstackDetachProcess+0x37a. In both cases Windows read CR4, toggled PGE
and attempted to write 0x2678. The second stop recorded guest CR4 and its
VMCS read shadow as 0x6f8, a guest/host mask of 0xffffffffffffffff and
hardware guest CR4 of 0x26f8. The write operand contained the hardware
VMXE bit. The source of that discrepancy is unresolved. The last sampled
bugcheck code before each stop was zero. A login screen has yet to be
verified on Syle. The reference KVM desktop is a separate result.

Two headless cold boots reached the one-hour test limit without a Syle
failure message. The serial logs alone do not identify their final Windows
boot stage. The Windows profile logs the first retired user-mode
CPUID and the first guest MOV-from-DR6 that reads BS set.

A cold boot with these markers retired user-mode CPUID at
0x00007ffa6ba88cff. The serial marker is emitted after the RIP commit.
In a separate boot, pausing the vCPU for consistent process-list reads
showed System and Registry at 22,423 disk notifications. At 25,218
notifications the same guest also had two smss.exe processes (PIDs 396 and
524); its virtqueue had completed 25,218 requests, and KiBugCheckData was
zero at both samples.

That guest subsequently started csrss.exe, wininit.exe, winlogon.exe,
services.exe and lsass.exe. It stopped on a user-mode PAUSE (VM exit 40,
RIP 0x00007ff8a28c7bc1, bytes F3 90). The Windows dispatcher now routes
user-mode PAUSE to the existing instruction handler after I/O APIC handoff.
A host test using the recorded RIP, flags and opcode advanced RIP by two
and rejected a supervisor-only ancestor page without advancing RIP.

A fresh cold boot of the same copy on the updated dispatcher then retired
user-mode CPUID at 0x00007ff8dd188cff and PAUSE at 0x00007ff8dd127bc1.
After the PAUSE marker, live process sampling found winlogon.exe (PID 668),
services.exe and lsass.exe, with KiBugCheckData zero.
The guest then started fontdrvhost.exe and svchost.exe. The next stop was
a 16-bit OUT to 0xc010 (virtio-blk queue 0 notification), with driver
status 7 and guest AX zero. The Windows stop report now captures the queue
indices and pending descriptor metadata before the adapter is released.
As a display control, a separate reference KVM boot of the same disk copy
with one vCPU, 1 GiB, legacy virtio-blk, RAM framebuffer and no VGA device
reached the Windows desktop. This verifies the guest's RAM framebuffer
display path independently of Syle's queue-notification stop.

In a reference boot with a 128-entry legacy queue and indirect descriptors
disabled, viostor used five consecutive writable 4 KiB data descriptors
pointing to the same guest page in one completed request. The shared
virtio-blk backend used to reject that layout. Disk reads now scatter data
in descriptor order even when destination ranges overlap. Header, status
and ring metadata checks remain in force. The virtio_rw host regression
checks the last page written, the full used length and rejection of aliases
with request metadata before disk I/O.
A second capture confirmed request type IN at sector 1,324,938. Replaying
its 63 page-sized data descriptors (10 distinct destination pages) against
both backends left the old used index at zero. The updated backend advanced
it to one with status OK and used length 258,049. The replay verified the
final bytes of every destination against the scatter order.

A Syle control boot of the Windows disk reproduced the queue-notify stop
with avail 0x7303 and used 0x7302. The backend diagnostic identified the
old overlap check. The pending IN at sector 0x200d80 had 31 data segments
of 4 KiB each. Sixteen referenced the same guest page, 0x3e1de000.
Replaying this Syle request with the original alias pattern reproduced the
rejection. The updated backend completed 126,976 payload bytes, returned
status OK and used length 126,977, and matched every final destination byte.

The updated Syle boot reached dwm.exe and sysprep.exe after winlogon.exe.
The used index rose above 30,600 and KiBugCheckData was zero at the process
samples. The test overlay's Sysprep setupact.log gained 12 lines relative
to the boot disk and recorded opening ReSpecialize.xml. The framebuffer
was black at that sample.

On the HPET QPC boot, Windows reported a QPC frequency of 10 MHz and
KUSER_SHARED_DATA.QpcData of zero. Across two minutes the KPRCB recorded
39,617 more interrupts and seven more user-time ticks. Two Winlogon threads
accumulated 2,141 kernel-time ticks in the same interval. The HPET comparator
was armed in one-shot mode on GSI 3. These measurements describe CPU load
during hardware reconfiguration.

Advertising invariant TSC alone reproduced a triple fault on two cold boots
before viostor initialized. A diagnostic boot found HalpArtQueryCounter+0x1f
on the exception stack during HAL calibration. The instruction there reads
IA32_TSC_ADJUST. The Windows CPU profile now exposes this MSR and implements
its virtual offset together with IA32_TSC writes. Reads of both the TSC MSR
and RDTSC use the adjusted counter. Host tests cover writes to both MSRs,
negative offsets, privilege checks and failed retirement. A cold boot with
the completed clock interface passed calibration and reported 10 MHz QPC
with QpcData 0x23. Its early System/Registry sample had a zero bugcheck.

The adjusted-TSC boot also retired user-mode CPUID and started smss.exe
(PID 396) with QpcData 0x23 and KiBugCheckData zero. On the disk-only
control, Sysprep logged device installation and deferral of system services.
Two observations of Sysprep's waiting threads found matching ALPC message
waiters and server threads in services.exe. The main Sysprep thread (616)
called StartAndWaitForService for DeviceInstall; the call site passes that
literal service name. SCM thread 492 and its peer 540 were in
CServiceRecord::WaitForServiceStart, both waiting on unsignaled events.
DcomLaunch and RPCSS service-host processes existed. The framebuffer was
still black and the disk used index passed 32,200.
SCM's two reply threads held the same DeviceInstall service record. At
this sample it was STOPPED (Win32 status 1077). SCM's auto-start thread
held a BrokerInfrastructure record in START_PENDING, checkpoint 1, wait
hint 200 ms. The DcomLaunch process had loaded bisrv.dll. This localizes
the wait before login.

On the same HPET run, the Broker service-host thread (276) was ready to run
during the pending sample. Matched public symbols and return addresses place
it in PsmInitializeServiceExtension4, RmpStartAllModules and RmpRpExtStart.
At the later sample BrokerInfrastructure was RUNNING with error zero.
DeviceInstall was still STOPPED with status 1077, and the two SCM reply
threads were still waiting for its startup. The SCM auto-start thread had
advanced to registering service triggers. The active SYSTEM control set lists
RpcEptMapper, DcomLaunch and RpcSs as BrokerInfrastructure dependencies.
DeviceInstall is demand-start and declares no service or group dependency.
The samples locate the delay during Broker initialization and rule out a
declared dependency between these services. They do not establish the cause
of the remaining DeviceInstall wait.

The Windows profile uses the verified outer reference page when available
and skips instruction fetches used solely for suppressed diagnostic output.
On a cold boot with the same qcow2 copy and a fresh write overlay, Syle
counted 0x747187 fast clock reads. Windows reached System and Registry
with QpcData 0x23, then stopped in KiStackAttachProcess+0x2e5 on a CR4
write. The preceding instructions read CR4 into RCX and clear PGE in a
copy in RAX. The write operand was 0x2678, guest CR4 and its VMCS read
shadow were 0x6f8, the mask was all ones, and the hardware field was
0x26f8. A preceding cold boot had the same mismatch in SwapContext+0x3fb.
The KiStackAttachProcess run used read-only live sampling with no monitor
stop/resume. The service timeout and desktop boot remain unresolved.

The test host reports IA32_VMX_CR4_FIXED0 = 0x2000. The Windows profile
keeps VMXE in the VMCS hardware field and excludes it from the guest read
shadow. The Windows CR3 handler now commits only the new page-table root.
The VMCS uses EPT without VPID.

For live physical-memory observations on the outer QEMU 11.1.3 fixture,
use QMP `pmemsave` on RAM addresses. HMP `xp` calls
`mon_get_cpu_sync(..., true)` before its physical-memory read. An ioctl
trace on a separate diskless KVM VM showed that one such query caused both
KVM_GET_SREGS2 and KVM_SET_SREGS2. The idle and QMP `pmemsave` control
windows issued only KVM_RUN. Earlier CR4 failure samples taken via HMP
therefore included a vCPU register save/restore.

With the original qcow2 and a fresh write overlay, a diagnostic build
slowed the common guest time reference by 32 after Windows took over the
LAPIC. Physical-memory samples saw three CR3 roots and repeated CR4
transitions between 0x6f8 and 0x678. The guest started winlogon and SCM.
At 29.6 guest seconds both BrokerInfrastructure and DeviceInstall reported
SERVICE_RUNNING with Win32 exit code zero. The framebuffer subsequently
showed “Getting devices ready”. This timing control is separate from the
normal 10 MHz wall-clock boot.

The normal-rate cold boot of the CR3-only build also entered smss.exe.
Eleven consecutive sampled CR4 states alternated between 0x6f8 and 0x678
while three distinct page-table roots were observed. The unmodified
control build using the same physical-memory observation method also
reached smss.exe. These observations verify that guest page-table switches
can complete with the expected CR4 values. They do not isolate a behavioral
difference between the two CR3 commit implementations.

The 1/32 clock control subsequently started LogonUI. Its last sample had
no Explorer process. The VM stopped on the ICR-high store in
`HalpApic1WriteIcr+0x26` at GPA 0xfee00310. The following store targets
ICR-low with EDX 0x8d2 (fixed logical IPI, vector 0xd2). The single-BSP
xAPIC now latches the destination byte independently, then routes the
message on the low write using the current logical destination register,
physical ID or destination shorthand.

Over the last 611 host seconds of the old normal-rate run, Windows recorded
199,270 interrupts and 79 user ticks out of 39,218 kernel plus user ticks.
Over the last 570 host seconds of the slow control it recorded 15,313
interrupts and 64 user ticks out of 1,141. These are processor-wide counts
at different boot stages. The sampled Broker initialization thread was
ready to run. Exit sampling also found control-register accesses dominant.

The Windows LAPIC now uses VMX TPR shadowing when supported. CR8 updates
then run in the guest. The MMIO TPR and software interrupt selector use
the same priority, with a threshold exit when a lower CR8 unblocks a
pending interrupt. The retired, masked firmware timer still advances its
time reference without repeating a VMCS identity check on each sample.
Neither change adjusts the 10 MHz guest clock.

A normal-rate cold boot from the same qcow2 with fresh disposable writes
enabled the TPR shadow. At 229.9 guest seconds the Broker was starting
and DeviceInstall was stopped. At 255.0 seconds both reported RUNNING
and Win32 exit code zero. The Windows context-switch count rose from
17,244 to 26,449 between these samples.

On that boot DeviceInstall subsequently stopped with exit code zero, and
Sysprep ran its primitive-driver installation callback. Winlogon reached
the Welcome screen. Userinit and Explorer (PID 2336) appeared at 1,111.9
guest seconds, before the desktop had painted. A later CPUID exit at
0x7669934c stopped the VM. Its CS 0x23 had access rights 0xc0fb, a flat
32-bit user code segment under the 64-bit kernel. The previous segment
check admitted only 64-bit user code. At release, the 0xc233e staged
interrupts matched the accepted interrupts and EOIs, and the allocated
page count returned to its pre-guest baseline.

The Windows dispatcher now admits flat 32-bit user code with a full-size
code and stack segment. Instruction fetch still checks user and execute
permissions through the page tables, and advancing EIP uses 32-bit
semantics. A regression maps the recorded instruction address with user
permissions and checks the 4 GiB limit against a present higher alias.

The 2026-11-21 acceptance boot used the same Windows qcow2, a fresh write
overlay and the normal 10 MHz clock. At 261.4 guest seconds both
BrokerInfrastructure and DeviceInstall reported RUNNING with exit code zero.
Explorer (PID 1744), ShellHost and StartMenuExperienceHost
started. At 18:29:41 local time the framebuffer showed the configured
lighthouse wallpaper and desktop icons. At 18:31:02 it also showed the
taskbar, Start button, search box and notification area. Windows reported
1,426.1 seconds of uptime, 855,285 context switches and zero bugcheck
code. BrokerInfrastructure was running. DeviceInstall had previously
run and stopped with Win32 exit code zero. This verifies a visible
Windows 11 Explorer desktop on the single-vCPU, 1 GiB Syle profile.

[Windows 11 Explorer desktop at 18:31:02](windows/explorer-desktop.png)


### Four-vCPU Windows cold-boot profiling

The BSP and AP port dispatchers share one PIIX PM device. The Windows
port test writes SCI_EN through one register bank, reads it back through
another at port 0xB004 and repeats in the opposite direction. Run
`sh krnl/tests/firmware_piix_pm.sh` for the register and retirement checks.

The Windows dispatcher counts HPET MMIO and PAUSE exits on all vCPUs.
Times below use the 10 MHz host reference around exit handling. They exclude
guest execution and time spent waiting for a vCPU to return to the coordinator.
Both four-vCPU measurements used 4 GiB, the same qcow2 base with fresh
disposable writes, and physical CPU affinity 0, 1, 3 and 6.

| Build and wall time after guest start | HPET exits | HPET handler time | PAUSE exits | PAUSE handler time |
| --- | ---: | ---: | ---: | ---: |
| Shared ACPI dispatcher, 150.6 s | 339,793 | 4.63 s | 1,025,946 | 20.12 s |
| Owner-side VMCS field capture, bounded HPET dispatch and 50 µs repeated-spin delay, 153.1 s | 354,816 | 2.23 s | 759,781 | 8.17 s |
| Native PAUSE, per-vCPU TPR shadows, TSC scaling and shared CMOS, 154.1 s | 584,343 | 2.54 s | 1,343 | 4.55 s |

A later sample of 3,000 most recently published AP exit locations during
driver initialization found 1,247 in PAUSE at `KxWaitForSpinLockAndAcquire`.
CR8 operations in `HalpAcquireHighLevelLock` accounted for 259 samples.
These samples describe locations observed by a periodic sampler; use the
dispatcher counters above for actual exit counts.

On an earlier native-PAUSE run, CPU 3 completed the PM1 control read at
0xB004. Between 140 s and 218.5 s the PAUSE count held at 1,332 and its
handler time held at 4.78 s. HPET advanced from 552,033 exits and 3.77 s
to 1,264,167 exits and 8.63 s. Windows retained
its HPET comparator, a 10 MHz performance counter and four active CPUs.
The hardware TSC conversion uses the verified host reference and each
vCPU's TSC adjustment. A bounded VMX preemption timer returns control to
Syle while Windows spins. Each vCPU accepts its injected interrupt before
importing priority changes made by the handler.

Session Manager appeared at 501.3 s on this boot. A later AP write to the
CMOS index port (0x70) ended the run during autochk. The BSP and Windows
APs now use the same CMOS index latch, clock, register handlers and
instruction retirement, with the calling vCPU's registers.

The cold boots below used the same standalone Windows qcow2 with
`snapshot=on`, fresh UEFI variables, 4 GiB of guest RAM and the normal
10 MHz clock. The four-vCPU run pinned the four Syle host CPUs to separate
physical cores (logical CPU IDs 0, 1, 3 and 6). The single-vCPU control
used host CPU 8. Times start at the Ring3 start command and use host wall
time. Process and framebuffer samples were approximately 15 s apart.

| First observed stage | 1 vCPU | 4 vCPUs |
| --- | ---: | ---: |
| Session Manager (smss.exe) | 5:26 | 4:07 |
| Winlogon | 9:21 | 7:44 |
| LogonUI | 14:34 | 13:11 |
| Explorer process | 19:47 | 18:41 |
| Desktop wallpaper first sampled | 29:12 | 21:15 |

The four-vCPU framebuffer showed the lighthouse wallpaper and desktop
icons. The guest had Explorer, ShellHost and StartMenuExperienceHost running.
The single-vCPU framebuffer also showed the taskbar at 33:24. On the first
four-vCPU run the display subsequently went black while Explorer and
ShellHost remained alive. No taskbar was captured in that run.


A direct KVM control booted four vCPUs and 4 GiB from the same Windows
disk, OVMF code and variable template. The disk used legacy virtio-blk
with one queue, RAMFB supplied the display, and no NIC was present. The
taskbar appeared 27.56 s after releasing the vCPUs, sampled once per second.
The guest issued 27,096 reads totaling 1,607,709,184 bytes. The control ran
concurrently with a Syle boot and shared some physical cores through SMT.

With Syle's single-sector host IDE backend, the first 365.5 s produced
1,937,330 host reads totaling 991,966,720 bytes and 89.46 s of cumulative
backend read time. The Windows guest sees virtio-blk in both configurations.
Syle now uses the IDE drive's advertised READ/WRITE MULTIPLE block size for
contiguous data in a guest descriptor. Short transfers and split sectors
retain their single-sector path, and writes still flush before completion.
At 175.2 s the new path had issued 76,448 reads for 604,544,000 bytes, with
3.60 s of cumulative backend read time. These are different boot stages.

The 4 GiB allocation path previously read host MTRRs, PAT and CPUID for
every physical page. It now takes one host memory-type snapshot for the
synchronous allocation. Every page still undergoes its own mapping and
cache-type checks. After preparation the allocator restores the live
validation callback. In back-to-back create/destroy runs pinned to host
CPU IDs 12–15, Ring3 create-to-ready fell from 66.24 s to 5.61 s.
Both releases returned to exactly 0x40d allocated pages and released EPT.
This interval precedes the Windows guest start times above.

When Windows owns the LAPIC, native INVLPG and CR3 reads are enabled
where the VMX controls permit. CR3 writes retain guest RAM validation.
Only CR4.PGE passes through the CR4 mask, and Syle imports that bit from
the VMCS on exit. CR4.VMXE retains its guest shadow. The AP's validated
CR3-only update now writes just the guest page-table root.

The batched-storage and native-PGE runtime was then booted with 4 GiB in
both configurations. The first complete taskbar frame included the Start
button, search and notification area. Each time starts at the Ring3 start
command. The display sampler ran about every two seconds after login.

| First observed stage | 1 vCPU | 4 vCPUs |
| --- | ---: | ---: |
| Session Manager | 1:33 | 2:19 |
| Winlogon | 2:35 | 4:08 |
| Explorer process | 12:31 | 12:01 |
| Lighthouse desktop | 16:14 | 14:27 |
| Taskbar | 19:37 | 16:49 |

The four-vCPU run used CPU IDs 2, 4, 5 and 8. An earlier four-vCPU test
shared three of their physical cores via SMT during part of this boot.
The single-vCPU run used host CPU 10. At the four-vCPU taskbar sample
Windows reported four active processors, 1,046,594 physical pages and
zero bugcheck code. Explorer PID 4148 and ShellHost PID 3860 were present.
The separate create/destroy measurement above covers the subsequent
allocation-only change.

A direct KVM cold boot with exclusive use of the same four physical cores
(host CPU IDs 2, 4, 5 and 8) showed the taskbar at 19.59 s. This control
used the same Windows disk and guest firmware inputs, 4 GiB and host CPUID.
The Syle test adds a hypervisor layer and exposes Syle's guest CPU model.

The allocation-optimized Syle build then booted alone on those cores.
From Ring3 start, Explorer was first observed at 355.3 s, the wallpaper at
407.26 s and the populated taskbar at 524.51 s (8:45). Including outer
launch and VM creation, the taskbar appeared at approximately 527.6 s.
Windows reported four active CPUs, 1,046,594 physical pages, a 10 MHz QPC
and zero bugcheck code. The firmware log confirmed CPU 3 read PM1 control.
Each result is a single cold boot with its own temporary disk overlay.

At 526.6 s Syle had handled 1,842,407 HPET exits in 5.46 s and 1,450
PAUSE exits in 2.69 s. These counters cover handler time only. At 315 s
the outer KVM counters across all four threads already showed 6.91 million
nested runs and 284.65 million exits. The total includes host-side VMX
operations and does not partition elapsed time by exit reason.

[Four-vCPU Windows 11 taskbar at 524.51 seconds](windows/explorer-four-vcpu.png)

### Windows four-core entry, exit and mailbox timing

All timed runs below cold-booted Windows from the same standalone qcow2
with a fresh temporary write layer, 4 GiB, normal guest time and physical
host CPU IDs 2, 4, 5 and 8. Only one test VM ran at a time. The start is
the Ring3 start command. The endpoint is the first screen sample with the
Start button, search box and notification area, sampled about every two seconds.

| Configuration | First complete taskbar |
| --- | ---: |
| Previous four-core build | 524.51 s |
| Hardware guest MSR lists | 443.51 s |
| Host MSRs refreshed per management slice and synchronous PIIX DMA | 276.50 s |
| Hardware CR3 loads and guest FS/GS/KERNEL_GS_BASE access | 102.83 s |
| Same final build, new overlay, per-control image check | 99.67 s |

Ordered owner-local TSC samples bracket the whole run and the assembly
entry/exit stub. The middle interval includes Windows execution and both
hardware transitions. Mailbox waits are measured separately on the BSP and
overlap the owners' execution. TSC calibration was approximately 3.072 GHz.

| Mean duration | Previous state switch at 210 s | Final build at taskbar (~101 s) |
| --- | ---: | ---: |
| BSP prepare / execute and transition / restore | 10.93 / 10.60 / 8.91 µs | 4.48 / 17.26 / 2.02 µs |
| AP prepare | 11.29–12.87 µs | 4.34–4.95 µs |
| AP execute and transition | 11.46–12.30 µs | 23.29–23.54 µs |
| AP restore | 9.15–10.38 µs | 1.59–1.83 µs |
| BSP waiting per AP run acknowledgement | 19.78 µs | 18.89 µs |

At the final sample, 2.04 million AP run acknowledgements accounted for
38.50 s of BSP wall time. Read and write acknowledgements accounted for
0.41 s and 1.53 s. The longer interval inside each guest entry is consistent
with more Windows work completing before an exit. The timestamps measure
different cumulative boot windows. A live sample with the matching kernel
ELF can be collected on this host with the following command.

```sh
python3 m2/windows/round_profile.py ELF QMP_SOCKET --tsc-hz 3072000000
```

During service startup, 633 of 1,200 randomized BSP instruction-pointer
samples were in the PIO transfer loop, including 601 at REP OUTSW. After
switching the fixed outer PIIX controller to DMA, only 10 of 1,200 samples
were in the DMA transfer routine. Guest descriptors never reach that DMA
engine. Syle builds its own PRD table over a supervisor-owned bounce area
and checks both controller and ATA completion before returning data.
Reads and writes use the existing guest virtio disk and flush semantics.

With DMA, AP exit samples frequently landed on CR3 loads in system calls,
returns and address-space changes. Windows now switches its page tables
inside EPT on the four-core profile. At exit, Syle checks the root is aligned
and in guest RAM before using it for host emulation. FS/GS bases are switched
by the VMCS and KERNEL_GS_BASE by the per-owner MSR lists. All other MSRs
retain interception in the bitmap. The final desktop sample showed four
active CPUs, 1,046,594 physical pages, a 10 MHz QPC, Explorer and ShellHost,
and zero bugcheck code.

For this image and resolution, verify the Start button, Search, Task View
and notification area individually with `python3 m2/windows/check_taskbar.py FRAME`.
A separate boot painted the tray by 100.72 s but still lacked the centered
controls in that frame. Its complete frame was captured by 122.2 s, with
no intervening image to establish when the centered controls appeared.
Including outer VM launch and creation, the two individually verified
cold starts took approximately 105.6 s and 102.4 s.

[Complete Windows taskbar at 102.83 seconds](windows/explorer-four-vcpu-103s.png)

### Where the four-core coordinator waits

A diagnostic build split the BSP's FMP_RUN waits by call site. The disk,
temporary snapshot policy, 4 GiB guest, host CPU IDs 2, 4, 5 and 8, and
per-control taskbar check matched the preceding cold boots. Each wait was
timed once on the coordinator's TSC. AP guest time overlaps these waits.

| Scheduling path | AP acknowledgements | BSP wall time waiting |
| --- | ---: | ---: |
| Group including the BSP | 1,036,146 | 9.16 s |
| AP group while the BSP was halted | 72,081 | 1.84 s |
| First individual AP entry after a BSP interrupt or wake receipt | 228,412 | 9.27 s |
| Extra individual entries following an HPET exit | 403,315 | 9.01 s |
| Extra individual entries following other exits | 420,580 | 12.28 s |
| Other individual entries | 4,800 | 0.13 s |

At the first complete taskbar (105.26 s), the sample at 105.67 s reported
41.68 s waiting for runs and a separate 2.06 s waiting for remote VMCS
reads and writes. The extra individual entries accounted for 51% of
run-wait time. This category counts the next AP run triggered by the
preceding exit, including useful work by that AP. The grouped path times
only the residual wait after BSP execution. It does not add together the
three workers' simultaneous execution times.

Two isolated variants changed one scheduling decision each. The first
rechecked AP eligibility after the BSP receipt. When at least two APs
were still runnable, it sampled the clock and called the existing AP
group routine. That routine settles all interrupt receipts before
dispatching exits that can modify shared interrupt or device state.
A lone AP followed the original path. In the second variant, the original
post-receipt policy remained active. An AP could get one immediate
HPET/high-priority continuation with another AP runnable, instead of up
to seven (the existing elapsed-time and ordinary clock-read rules remained).

| First comparison | Complete taskbar | Total run wait | Post-receipt individual wait | Extra individual wait |
| --- | ---: | ---: | ---: | ---: |
| Original scheduler | 105.26 s | 41.68 s | 9.27 s | 21.29 s |
| Group runnable APs after the BSP receipt | 95.72 s | 33.09 s | 0.64 s | 17.85 s |
| Limit immediate AP continuations | 103.99 s | 35.17 s | 9.18 s | 12.61 s |

Limiting continuations removed 8.68 s of extra individual wait, but the
wait for AP groups increased from 11.00 s to 13.23 s and the BSP spent
19.30 s inside guest runs and transitions compared with 16.58 s on the
original scheduler. The 1.27 s taskbar difference is smaller than the
roughly two-second display sampling interval.

Repeating the faster variant first and then the original scheduler gave
99.76 s and 101.90 s to the complete taskbar, respectively. Total run
wait was 34.79 s and 38.52 s, of which 0.66 s and 8.73 s was spent on
the first individual AP entries after BSP receipts. Across the two pairs
the observed desktop advantage was 2.14–9.54 s (two-run mean 5.84 s).
The individual wait is repeatably reduced; the desktop benefit varies.
Both group runs showed four active CPUs, Explorer and ShellHost, with
zero bugcheck code. These variants were measured in isolated builds.

### Default four-core Windows scheduling after a BSP interrupt receipt

The coordinator rechecks the previously eligible APs after it processes
the BSP interrupt receipt. Two or more runnable APs enter as a group on
their own host cores. A single runnable AP keeps its individual entry.
The coordinator commits all interrupt receipts from the group before
emulating any exit that could send an IPI to a peer.

To check this path during a Windows boot, add `--trace-windows-ipi` to
the four-vCPU `--windows --host-parallel` build. Once the taskbar appears,
run the following against the running guest, using the matching ELF and
the calibrated host TSC frequency in Hz.

```sh
python3 m2/windows/round_profile.py "$elf" "$qmp" --tsc-hz "$hz" --check-ipi
```

The diagnostic counts APs with confirmed interrupt delivery in each
post-receipt group. Its overlap check requires the guest execution
intervals of at least two interrupt recipients to overlap beyond the TSC
calibration uncertainty and transition margin. It also requires a fixed
IPI accepted in each direction between each pair of APs over the boot.
Duplicate sends to an already pending vector share an IRR bit and do not
increase the count. The timed default builds omit this diagnostic.

On 2026-11-22, sequential Windows 11 cold boots used the same qcow2
base with a fresh disposable overlay and UEFI variable store per boot.
Windows had 4 GiB of RAM. The four vCPUs were pinned individually to
host CPUs 2, 4, 5 and 8 (physical core IDs 8, 12, 16 and 24).
Time starts at the managed guest start command. The screen was sampled
about every two seconds for Start, Search, Task view and the notification
area. Run wait was sampled immediately after the first matching frame.

| Default cold boot | Complete taskbar | BSP run wait | AP acknowledgements | Mean wait |
| --- | ---: | ---: | ---: | ---: |
| 1 | 136.29 s | 52.78 s | 2,703,268 | 19.52 µs |
| 2 | 130.18 s | unavailable | unavailable | unavailable |
| 3 | 125.75 s | 48.24 s | 2,482,895 | 19.43 µs |
| 4 | 124.04 s | 47.52 s | 2,408,078 | 19.73 µs |

Boot 2 produced a verified taskbar frame, but the checker opened a second
copy before its PNG write finished and the timing capture was skipped.
The harness waited for the screenshot writer to finish on subsequent
boots. All three full snapshots showed four active Windows CPUs,
Explorer, ShellHost and a zero bugcheck code.

A separate diagnostic cold boot reached the taskbar in 126.33 s.
After BSP receipts, exactly two APs accepted interrupts in 10,862 groups,
and all three did so in 81 groups. In 10,885 of these 10,943 groups, at
least two recipients had overlapping guest execution intervals. The
accepted AP-to-AP fixed IPI counts through the taskbar were:

| Sender / recipient | AP 1 | AP 2 | AP 3 |
| --- | ---: | ---: | ---: |
| AP 1 | — | 15,695 | 14,718 |
| AP 2 | 16,950 | — | 13,927 |
| AP 3 | 13,150 | 13,128 | — |

A sequential control boot restored individual AP dispatch after BSP
receipts in an otherwise identical default build. It reached the full
taskbar at 132.34 s, with 54.07 s of BSP run wait across 2,492,693
acknowledgements (21.69 µs each). The grouped boots had a median taskbar
time of 127.97 s and every measured mean acknowledgement wait was lower
(19.43–19.73 µs). The slowest grouped boot took longer than the control.
No boot in this retest reached the complete taskbar within 120 s.

### Windows cold-start stages and early serial output

In the 124–136 s series the first black screen after the boot logo took
45.78–47.99 s from guest start. The later “Please wait” screen to wallpaper
took 36.8–37.0 s. Wallpaper to the complete taskbar took 8.42–16.60 s,
the largest spread. The coordinator waited 47.52–52.78 s for AP runs over
the entire boot. Its mean wait per acknowledgement measures neither the
number of acknowledgements nor time spent outside those waits.

The four-core Windows path used to print roughly 1.58 MB to the diagnostic
UART, mostly register dumps and routine firmware exits. It now reports the
first 16 exits and samples one in 256 thereafter until the existing quiet
phase. Failure reporting and guest console output keep their existing paths.
The production tests emitted 18–22 kB. With the same disk, CPU pinning,
memory, screen checks and two-second sampling, the following results were
recorded later on November 22. Each launch had fresh UEFI variables and a
discarded disk overlay. Host disk caches were not flushed.

| Build and boot | First black screen | Complete taskbar | BSP run wait |
| --- | ---: | ---: | ---: |
| Original, first control | 34.07 s | 66.94 s | 19.86 s |
| Original, repeat control | 40.41 s | 77.36 s | 20.94 s |
| New default, boot 1 | 27.97 s | 66.94 s | 20.95 s |
| New default, boot 2 | 27.92 s | 71.12 s | 22.66 s |
| New default, boot 3 | 28.02 s | 67.05 s | 21.31 s |

All three release boots had four active Windows CPUs, Explorer, ShellHost
and zero bugcheck code. Including the outer VM launch adds 3.05–3.15 s.
Sampling an otherwise equivalent build also produced complete taskbars at
60.27, 63.10 and 67.33 s. The original build itself ran faster than in the
earlier series, with 1.48–1.56 million acknowledgements at 13.39–13.46 µs
instead of 2.41–2.70 million at 19.43–19.73 µs. The full difference
between series therefore cannot be attributed to reduced output.

On the repeat control, Windows process creation times put services.exe at
about 39.92 s and Explorer at 60.57 s. On the three default boots the
corresponding ranges were 26.88–28.03 s and 47.95–51.38 s. The release
taskbar appeared 18.99–19.74 s after Explorer creation. The earlier service
startup accounts for the reproducible early gain. These process times are
estimates from the matching Windows process objects and system clock.

Two isolated scheduler experiments kept native PAUSE enabled. Quadrupling
the VMX preemption quantum with original logging reduced the AP receipt
count to 1.18 million but raised the mean wait to 31.52 µs and the time to
taskbar to 89.58 s. Halving the quantum with sampled logging shortened the
mean wait to 8.78 µs but increased the count to 2.47 million and the desktop
time to 75.49 s. The default retains its previous quantum. Limiting the
VM-exit MSR store list to KERNEL_GS_BASE in another isolated test produced
a 63.00 s taskbar, within the sampled-logging range.

A separate login trace sampled Windows process accounting every four seconds.
Between 54.28 s (Explorer already present) and 70.14 s (before the first
complete frame at 71.18 s), Explorer accounted for 33% of the observed
process cycle increase, SearchIndexer 28%, and the svchost instances 23%.
These percentages describe measured process work; they do not identify a
blocking dependency. An instrumented full-frame scanout spent 0.75 s in
664 refreshes over a 69.33 s boot. A comparison writing only changed
pixels reduced framebuffer stores from 318.72 million to 5.36 million
but spent 0.80 s in scanout and took 68.98 s to the taskbar. The default
keeps the original scanout and refresh cadence.

### Windows xAPIC NMI delivery

The four-vCPU Windows profile accepts NMI IPIs after LAPIC handoff. Each
target has a pending NMI independent of its fixed-interrupt priority and
EOI state. VM entry uses interruption type 2 and vector 2. The VMCS retains
virtual-NMI blocking across emulated device accesses and clears it on guest
IRET. BSP and AP port accesses use the same PIT channel 2 device.

A throwaway four-core, 4 GiB Windows 11 run injected one physical IPI to
CPU 2 after Windows reached user mode. The pending mask was 0x4. CPU 2
exited from the guest handler with interruptibility 0x8 and no IDT vectoring
in progress. Its port 0x61 read completed. Subsequent NMI receipts were
observed on CPUs 1 and 3. Windows displayed NMI_HARDWARE_FAILURE (0x80).
The injection was present only in the diagnostic build.

The normal nested-enabled build reached wallpaper at 95.15 s and the full
Explorer taskbar at 97.29 s on the same persistent image using a disposable
write overlay. One earlier ordinary boot stopped during a 16-bit AP output
to port 0xc010 (disk I/O BAR 0xc000). The specific rejection in the queue
notification path has not been isolated.

### Windows nested driver startup check

On the four-vCPU, 4 GiB profile, starting the HyperPlatform service from an
elevated console on two independent disposable boots produced Windows stop
0x7e with exception 0xc0000096 at VT_Driver.sys+0xc2a6. The second
exception context identifies RDMSR (0f 32) with ECX=0x38f, the architectural
performance-monitoring global control register. The Windows CPU profile
reports version zero in CPUID leaf 0x0a. Neither run reached a confirmed
running service. Direct KVM also showed stop 0x7e naming the same driver;
its faulting instruction was not sampled.

The writable legacy PCI disk now accepts a zero queue PFN as a device
reset, including immediately after a status reset. This allowed Windows to
display the crash and start writing its dump. A later dump write was
rejected when its 64 KiB source spanned the active queue. The exception
record was collected from guest memory before that rejection.

A follow-up direct KVM run from the same Win11 image also faulted at
VT_Driver.sys+0xc2a6, with exception 0xc0000096, opcode 0f 32 and ECX=0x38f.
The independent EFI probe in experiments/pmu-probe ran from the same disk
image on both four-vCPU configurations. Both reported all zeros for CPUID
0x0a, and both raised #GP for a read and a zero write to MSR 0x38f. The
host's kvm/parameters/enable_pmu was N. VMX capability reporting did differ:
direct KVM allowed loading PERF_GLOBAL_CTRL at VM entry and exit in the
true control MSRs, while Syle allowed neither in its legacy controls.
The standalone probe tested the advertised controls, not an actual L2
state switch. These runs isolate the observed driver dependency to an
unavailable MSR; they do not establish how the driver chooses to access it.

### Syle 内核调试器

运行 `./dev.sh --nested --debug`。启动脚本会用当前源码构建四核 Syle，并在内核启动后通过宿主管理串口显示 `syle-kdb>`。用 `m2/build.py` 构建其他配置时加上 `--kernel-debug`，即可在同一个管理串口使用调试器。

| 命令 | 作用 |
| --- | --- |
| `regs` | 查看停止时保存的 Syle CPU 寄存器 |
| `bt` | 查看 Syle 调用栈的返回地址 |
| `stack` | 查看已注册的 Syle 内核栈内容 |
| `break nested` | 在嵌套配置中设置一次性断点，于下一次 L2 VM exit 分派前停住 |
| `break nested msr` | 在下一次 L2 的 MSR 读写退出时停住，用 `vm` 查看 MSR 编号和 RIP |
| `vm` | 在嵌套断点查看 L1 vCPU 编号、L2 RIP 和退出信息。在受管运行失败时查看 Syle 源码行号和可用的 VMCS 字段 |
| `pt <根表GPA> <Windows虚拟地址>` | 从 L1 的四级页表根逐级读取，显示表项地址、原值、叶大小和 L1 GPA |
| `ept <根表GPA> <L2物理地址>` | 遍历 Windows 驱动在 L1 RAM 中建立的四级 EPT，可检查尚未用于 VM entry 的表 |
| `continue` | 从主动断点恢复。受管运行失败时继续原有错误处理和清理流程 |
| `halt` | 让当前 CPU 保持停止 |

在启动断点输入 `break nested` 和 `continue`，然后用管理菜单创建并启动嵌套来宾。命中断点时输入 `vm`、`bt`，再输入 `continue` 恢复执行。Syle 内核遇到无效指令、一般保护异常或页错误时也会进入只读调试会话。致命异常现场只能检查或停机。

当前断点位于 Syle 预设的执行位置。调用栈显示地址，可用同一次构建的 `source/efi/build/krnl-firmware-disk.elf.debug` 和 `addr2line` 定位源码。需要从复位入口使用外部 GDB 时，运行 `./dev.sh --nested --gdb`，然后执行启动器打印的连接命令。

页表命令可在受管 VM 失败或嵌套退出断点使用。参数以十六进制输入，根表参数取 CR3 或 EPTP 的页基址（去掉低 12 位标志）。例如在上述 v4 蓝屏记录对应的现场，`pt 1ae000 ffff9502c2dfd000` 可查 Windows 为 EPT 根表分配的虚拟页；再以得到的 L1 GPA 为根，对内层物理地址 `1000` 执行 `ept`。每一级会显示原始表项，即使后续表项缺失也能看到中断位置。结果是逐项读取的结构观测，不模拟硬件权限检查，也不冻结其他 vCPU。

### VMX 运行时性能统计

运行以下命令采集开发版 Windows 虚拟机的串口日志。`--perf` 自动重新构建，支持同时指定 `--nested`。其他配置可在 `m2/build.py` 加 `--perf`，或在 UEFI runtime 的 CMake 配置中加 `-DSYLE_PERF=ON`。默认关闭详细计时，保留原有 `PERF ms=` 和 `PERF(PAR)` 日志。

```sh
./dev.sh --perf 2>&1 | tee perf.log
python3 tools/vm_perf.py perf.log
python3 tools/vm_perf.py perf.log --json > perf.json
```

每个 VM 单独计时。BSP 在同一批 VM 的所有 worker 和内部 vCPU 轮次结束后，以共同的截止时间检查约 5 秒的窗口，并按槽位依次输出。Guest 自行关机时保留刷盘结束时间，等整批执行完成后再输出。若等待超时，BSP 会等到确认所有 worker 退出后再发布。管理端停止或销毁时也会输出剩余窗口。

`PERF.WINDOW` 标记槽位、创建代次、起点、墙钟时长和 TSC 频率，随后是 `PERF.HOST`、每个 vCPU 一行 `PERF.CPU` 和 `PERF.END`。解析器也接受包含这些记录的 `SYLELOG1`，遇到损坏或不完整窗口会提示并跳过。新开关不启用 ESP 自动持久化。配置主机测试后可运行 `ctest --test-dir <构建目录> -L performance --output-on-failure` 验证窗口发布、解析和 VMX 入口观测。

| 指标 | 计时范围 |
|---|---|
| `prepare_ms` | 本核进入 `run_cpu` 或 `run_in_round` 到调用 VMX `session::enter`，含准入、定时器、中断准备和切换前状态保存 |
| `guest+switch_ms` | VMX `session::enter` 整段，含 Guest、软硬件进出切换以及外层调度造成的停顿 |
| `post_ms` | VMX 返回到本核执行调用结束，含状态恢复、退出解码及同步设备处理，扣除 `relock_ms` |
| `relock_ms` | 并行执行退出后重新获取协调锁的耗时 |
| `acquire_ms` | 并行循环开始时获取协调锁的耗时，也包括未调度成功的循环 |

`share` 是 Guest 加切换时间在前四项之和中的占比。仅统计已确认发生 VM Exit 的有效执行步。`skipped` 包括未进入、VM Entry 失败或无法确认退出原因的调用，耗时见 JSON 的 `skipped_ms`。`invalid` 是时序异常的样本数。`wall_ns` 包含管理循环和空闲间隔，各 vCPU 可以重叠，不能把各核耗时之和解释为墙钟时间。

退出表按 `post_ms` 降序排列。`xN` 使用 Intel VMX 基本退出号，`x80` 汇总 80 及以上编号。LAPIC、IOAPIC、HPET 仅细分有有效 GPA 的 EPT violation。每项三元组为次数、累计 TSC ticks、最大 ticks。宿主表中 `dispatch` 和 `join` 是提交与等待 AP 的调用耗时，`remote` 包含整个远程单步。`poll` 是固件设备轮询，`display` 是 RAMFB 提交，`shootdown` 是广播 INVEPT 调用。VirtIO 的 `notify` 可包含 Guest 内存搬运 `memory` 和后端 `read/write/flush`，批量传输算一次调用。宿主各项可能彼此嵌套，也可能包含在退出处理中，不能相加。

详细计时使用带 LFENCE 的 RDTSC，沿用宿主检测的频率。CPUID 缺少校准信息时可能使用基频或 2 GHz 回退值。串口同步输出和打点本身会影响负载，`log_ms` 估算本窗口报告的输出耗时。比较优化前后请使用相同配置、负载和日志通道。运行 `sh krnl/tests/vm_perf.sh` 可用合成时序验证统计和解码，`CXX='g++ -DSYLE_PERF' sh hv/tests/hv_core_design.sh` 验证模拟 VMX 入口。

### Windows 启动性能日志（历史格式）

以下说明适用于已接入启动采样的历史 Windows host-parallel 构建。若保存的 ESP 或串口日志有 `PERF.BOOT` 和 `PERF.SAMPLE`，可以使用旧解析器。当前 `--perf` 输出使用上面的 `vm_perf.py`。

```sh
python3 tools/boot_perf.py /run/media/$USER/SYLE-ESP/syle/boot.log
```

`PERF.BOOT` 标记 CPU 上线、创建客户机、内存就绪、存储就绪、直通设置结束、虚拟机就绪、首次绘制、Windows 接管中断及首次观测到用户态 CPUID 或 PAUSE 退出。最后三个事件在管理循环中观察，首次绘制可以是 OVMF 画面。登录界面需单独观察。宿主事件属于第 0 代，每次重新创建 Windows 都开始新一代。

`PERF.SAMPLE` 从第一批 VM exit 处理完成开始，在约 0、1、5、15、30、60、120、300、600、1200 秒采样。原始计数在本代内累加。解析器用宿主 10 MHz 参考时钟换算 TSC 时间，输出相邻采样间的 BSP 退出数、读写 MiB、flush 次数、队列通知处理时间、实际绘制帧数及耗时、BSP 在客户机中的时间和等待辅助处理器的时间。最长队列通知耗时取本代至今的最大值。各类计时可能重叠，不宜相加。只有一次采样时保留原始 ticks。UEFI 加载 Syle 和进入宿主 CPU 初始化之前的时间不在测量范围内。

`PERF.SCREEN` 在每代 Windows 的前 30 分钟内约每 5 秒记录一次。画面曾经可见，随后亮像素降至 0.1% 或以下时记为 `black`，恢复时记为 `visible`。亮像素指任一 RGB 通道至少为 8 的客户机像素。前 24 次切换各触发约 10 秒的一秒采样窗口。正常心跳约每 30 秒写回启动 U 盘，切换期间写回间隔最短 2 秒；宿主忙于 I/O 时采样可能延后。每行中的 host polls、BSP exits 和最长轮询间隔说明管理循环是否继续取得进展。键盘记录 PS/2 数据就绪及客体读取次数（按字节统计，可包含键盘协议应答），不记录键值。读写和显式刷盘耗时按成功处理的虚拟磁盘请求计时，直写模式的写请求包含自身的落盘时间。物理屏幕黑而亮像素持续存在时，需要继续检查宿主输出路径。宿主或同一块日志盘完全停止响应时，以最后成功持久化的时间为观测边界。
