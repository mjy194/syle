# Single-vCPU UEFI disk guest

Run from the checkout root on the Intel nested-KVM host used for the graphics checkpoint. The profile uses the accepted 64 MiB GPT disk with an EFI system partition, an EFI Linux kernel and an ext2 root. Paths beginning with NEW must be unused. The build stages the checkout and the profile-specific platform sources together under the output directory.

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

Build with `--runtime-vcpus` to enable the `v` command. Enter a count
from 1 through 128 before creating the guest. Add `--host-parallel` to
assign L1 vCPUs by ID across four physical VMX owners. Select a different
host count with `--runtime-vcpus --host-cpus N` (1 through 128). The runner
pins one KVM thread per distinct physical core within its allowed CPU set. See the
[L1 SMP acceptance procedure](../experiments/l1-smp/README.md#runtime-l1-topology).

The parallel runtime accepts up to 16 L1 vCPUs for the nested boot profile
when built with `--nested`. Use `v` to select the count and `n` to
create the guest. For the tested configurations and current Linux boot
limits, see [runtime nested SMP](../experiments/l1-smp/README.md#runtime-host-scheduling-with-a-nested-guest).

For repeatable acceptance, add `--check` to the run command. This writes a fresh token to `/persist/probe.txt` on the writable disk. It checks the same shell after pause/resume and 130 seconds of idle running, remounts the root read-only before destroying the guest, checks the token after a fresh boot, and checks resource release for both generations. Each run stores its serial transcript and QEMU command in its run directory. `--idle SECONDS` selects another observation interval. `--socket` exposes the same serial stream to a separate client instead.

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

The example discards disk writes at exit so the next launch sees the same boot entry.
Omit `--disk-snapshot` to persist changes on the copy.

On the serial management terminal, press `c` to create the guest and `s` to
start it. Press `a` once the manager reports `M2 running` to attach. Watch
the framebuffer for Windows Boot Manager. The original VM in this experiment used AHCI.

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
