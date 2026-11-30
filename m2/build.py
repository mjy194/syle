"""Build a manual M2 firmware profile in a new, isolated directory."""
import argparse
from pathlib import Path
import shutil
import subprocess

p=argparse.ArgumentParser()
p.add_argument('output',type=Path)
p.add_argument('efi_prefix')
p.add_argument('ovmf_code')
p.add_argument('ovmf_vars')
p.add_argument('--windows', action='store_true', help='Windows UEFI bring-up profile with NX')
p.add_argument('--memory-mib',type=int,choices=(1024,4096),help='Windows guest RAM in MiB')
p.add_argument('--dual-vcpu',action='store_true',help='alias for --vcpus 2')
p.add_argument('--vcpus',type=int,choices=range(1,9),metavar='1..8',help='L1 guest vCPU count')
p.add_argument('--runtime-vcpus',action='store_true',
               help='enable runtime L1 vCPU selection up to 128')
p.add_argument('--kernel-debug',action='store_true',help='enable the native Syle COM1 debugger')
p.add_argument('--nested',action='store_true',help='enable the guest VMX initialization profile')
p.add_argument('--host-cpus',type=int,choices=range(1,129),metavar='1..128',
               help='default QEMU host topology for the runtime L1 profile')
p.add_argument('--host-parallel',action='store_true',help='build the SMP host, with CPU selection at boot')
p.add_argument('--trace-display',action='store_true',help='sample Windows boot and BasicDisplay framebuffer mappings')
p.add_argument('--trace-e1-cr8',action='store_true',help='trace BSP CR8 writes during Windows vector 0xe1')
p.add_argument('--trace-l2-clock',action='store_true',help='trace explicitly tagged L2 RDTSC samples')
p.add_argument('--trace-windows-ipi',action='store_true',help='count post-receipt AP interrupt groups and delivered guest IPIs')
p.add_argument('--trace-l1-latency',action='store_true',help='account for tagged L1 wakeup probe windows')
p.add_argument('--nested-vmx-timer',action='store_true',help='advertise the L1 VMX preemption timer')
a=p.parse_args()
if a.memory_mib and not a.windows:
    p.error('--memory-mib requires --windows')
if a.windows and (a.runtime_vcpus or a.dual_vcpu or a.vcpus not in (None,1,4)):
    p.error('--windows supports fixed 1 or 4 vCPUs')
if a.windows and a.nested and not (a.vcpus==4 and a.host_parallel):
    p.error('nested Windows requires --vcpus 4 --host-parallel')
if a.host_cpus is not None:
    if not a.runtime_vcpus or (a.host_parallel and a.host_cpus==1):
        p.error('--host-cpus requires --runtime-vcpus and one core uses the serial profile')
    a.host_parallel=a.host_cpus>1
runtime_hosts=a.host_cpus or 4
if a.dual_vcpu and a.vcpus not in (None,2):
    p.error('--dual-vcpu is an alias for --vcpus 2')
vcpu_count=a.vcpus if a.vcpus is not None else (2 if a.dual_vcpu else 1)
if a.host_parallel and not a.runtime_vcpus and vcpu_count not in (2, 4):
    p.error('--host-parallel requires --vcpus 2 or 4')
if a.trace_display and not (a.windows and a.host_parallel and a.vcpus==4):
    p.error('--trace-display requires --windows --vcpus 4 --host-parallel')
if a.trace_e1_cr8 and not (a.windows and a.host_parallel and a.vcpus==4):
    p.error('--trace-e1-cr8 requires --windows --vcpus 4 --host-parallel')
if a.trace_l2_clock and not (vcpu_count==2 and a.nested and not a.runtime_vcpus):
    p.error('--trace-l2-clock requires a fixed --vcpus 2 build with --nested')
if a.trace_windows_ipi and not (a.windows and a.host_parallel and a.vcpus==4):
    p.error('--trace-windows-ipi requires --windows --vcpus 4 --host-parallel')
if a.trace_l1_latency and not a.runtime_vcpus:
    p.error('--trace-l1-latency requires --runtime-vcpus')
if a.nested_vmx_timer and not (a.host_parallel and a.nested):
    p.error('--nested-vmx-timer requires --host-parallel and --nested')
repo=Path(__file__).resolve().parents[1]
out=a.output.resolve()
out.mkdir(parents=True,exist_ok=False)
src=out/'source'
for part in ['efi','boot','krnl','include','user']:
    shutil.copytree(repo/part,src/part,ignore=shutil.ignore_patterns('build','tests','__pycache__','.git'))
shutil.copytree(repo/'m2/platform',src,dirs_exist_ok=True)
shutil.copyfile(src/'user/mgmt/firmware_manual.c',src/'user/mgmt/firmware_lifecycle.c')
if a.windows:
    from windows.acpi import build as build_windows_acpi
    build_windows_acpi(out, src/'krnl', vcpu_count)
with (src/'efi/firmware-managed-runtime.mk').open('a') as f:
    f.write('\nbuild/fmg-ring3.o build/fconsole-runtime.o: KFLAGS += -DSYLE_HOST_UART_INPUT\n')
    if a.kernel_debug:
        f.write('KFLAGS += -DSYLE_KERNEL_DEBUG -fno-omit-frame-pointer -fno-optimize-sibling-calls\n'
                'EXCEPTION_ASM_FLAGS += -DSYLE_KERNEL_DEBUG\n'
                'build/krnl-firmware-disk.elf: build/fmg-kernel-debugger.o\n'
                'build/fmg-kernel-debugger.o: ../krnl/kernel_debugger.c | build\n'
                '\t$(CC) $(KFLAGS) -c $< -o $@\n')
        if a.nested:
            f.write('KFLAGS += -DSYLE_KERNEL_DEBUG_NESTED\n')
    if a.windows or vcpu_count>1 or a.runtime_vcpus:
        f.write('build/fmg-observer.o: ../krnl/firmware_hpet.inc ../krnl/firmware_lapic_register.inc\n')
    if a.windows and a.memory_mib==4096:
        f.write('KFLAGS += -DSYLE_WINDOWS_RAM_4G\n')
    if a.windows:
        f.write('build/fmg-observer.o: ../krnl/firmware_windows_irq.inc ../krnl/firmware_windows_ps2.inc ../krnl/firmware_windows_msr_switch.inc ../krnl/firmware_hpet_irq.h\n'
                'build/fp-linux_vcpu_native.o: ../krnl/firmware_native_pmu.inc ../krnl/guest_pmu.h\n'
                'build/fp-native-asm.o: FP_NATIVE_FLAGS += -DSYLE_M2_WINDOWS\n'
                'build/fmg-win-ioapic.o: ../krnl/ioapic.c | build\n'
                '\t$(CC) $(KFLAGS) -c $< -o $@\n'
                'build/krnl-firmware-disk.elf: build/fmg-win-ioapic.o\n'
                'KFLAGS += -DSYLE_M2_WINDOWS -DSYLE_KERNEL_MAX_SPAN=67108864u\n'
                'CFLAGS += -DSYLE_KERNEL_MAX_SPAN=67108864u\n'
                'build/krnl-firmware-disk.elf: KERNEL_LINK_FLAGS += --defsym=syle_kernel_span=67108864\n')
    if vcpu_count>1 or a.runtime_vcpus:
        f.write(f'build/fmg-observer.o: KFLAGS += -DSYLE_M2_DUAL_VCPU -DSYLE_M2_VCPU_COUNT={vcpu_count}\n'
                'build/fmg-observer.o: ../krnl/firmware_ap_start.inc\n')
    if a.runtime_vcpus:
        f.write('KFLAGS += -DSYLE_M2_RUNTIME_SMP\n'
                'build/fmg-manager.o: FMG_USER_FLAGS += -DSYLE_M2_RUNTIME_SMP\n')
    if a.trace_display:
        f.write('build/fmg-observer.o: KFLAGS += -DSYLE_TRACE_DISPLAY\n'
                'build/fmg-observer.o: ../krnl/firmware_display_trace.inc\n')
    if a.trace_e1_cr8:
        f.write('build/fmg-observer.o: ../krnl/firmware_e1_trace.inc\n'
                'build/fmg-observer.o build/fhalt-model.o: KFLAGS += -DSYLE_TRACE_E1_CR8\n')
    if a.trace_l2_clock:
        f.write('build/fmg-observer.o: KFLAGS += -DSYLE_TRACE_L2_CLOCK\n')
    if a.trace_windows_ipi:
        f.write('build/fmg-observer.o: KFLAGS += -DSYLE_TRACE_WINDOWS_IPI\n')
    if a.trace_l1_latency:
        f.write('build/fmg-observer.o: KFLAGS += -DSYLE_TRACE_L1_LATENCY\n'
                'build/fmg-observer.o: ../krnl/firmware_l1_latency.inc\n')
    if a.nested_vmx_timer:
        f.write('build/fmg-observer.o build/fmg-nested-model.o: KFLAGS += -DSYLE_NESTED_VMX_TIMER\n')
    if a.windows and a.host_parallel:
        f.write('build/fmg-main.o: KFLAGS += -DSYLE_EARLY_STORAGE_LOG\n')
    if a.host_parallel:
        f.write('build/fdisk-loader.o: CFLAGS += -DSYLE_M2_HOST_PARALLEL\n'
                'build/fmg-ring3.o build/fmg-observer.o build/fp-linux_vcpu_backend.o build/fp-linux_vcpu_native.o: KFLAGS += -DSYLE_M2_HOST_PARALLEL\n'
                'build/fp-native-asm.o: FP_NATIVE_FLAGS += -DSYLE_M2_HOST_PARALLEL\n'
                'build/fmg-observer.o: ../krnl/firmware_host_parallel.inc ../krnl/smp_boot_platform.inc\n'
                'build/krnl-firmware-disk.elf: build/k-smp-acpi.o build/k-smp-cpu.o build/k-smp-entry.o\n')
        f.write('KFLAGS += -DSYLE_HOST_SMP\n')
        if not a.windows:
            f.write('KFLAGS += -DSYLE_KERNEL_MAX_SPAN=67108864u\n'
                'CFLAGS += -DSYLE_KERNEL_MAX_SPAN=67108864u\n'
                'build/krnl-firmware-disk.elf: KERNEL_LINK_FLAGS += --defsym=syle_kernel_span=67108864\n')
        if a.runtime_vcpus:
            f.write('build/fmg-observer.o: ../krnl/firmware_runtime_parallel.inc\n')
            if a.nested:
                f.write('build/fmg-observer.o: ../krnl/firmware_runtime_nested.inc\n')
    if a.nested:
        f.write('build/fmg-observer.o build/k-guest-control.o build/fmg-nested-model.o build/fmg-nested-ept.o: KFLAGS += -DSYLE_M2_NESTED\n'
                'build/fmg-manager.o: FMG_USER_FLAGS += -DSYLE_M2_NESTED\n'
                'build/fmg-observer.o: ../krnl/firmware_kvm_init.inc ../krnl/firmware_nested_entry.inc\n'
                'build/fmg-nested-operand.o: ../krnl/nested_operand.c | build\n'
                '\t$(CC) $(KFLAGS) -c $< -o $@\n'
                'build/fmg-nested-model.o: ../krnl/nested_vmx.c | build\n'
                '\t$(CC) $(KFLAGS) -c $< -o $@\n'
                'build/fmg-invept.o: ../krnl/nested_local_invept.c | build\n'
                '\t$(CC) $(KFLAGS) -c $< -o $@\n'
                'build/fmg-nested-ept.o: ../krnl/nested_ept.c | build\n'
                '\t$(CC) $(KFLAGS) -c $< -o $@\n'
                'build/fmg-sparse.o: ../krnl/nested_ept_sparse.c | build\n'
                '\t$(CC) $(KFLAGS) -c $< -o $@\n'
                'build/krnl-firmware-disk.elf: build/fmg-sparse.o build/fmg-nested-ept.o build/fmg-nested-operand.o build/fmg-nested-model.o build/fmg-invept.o\n')
subprocess.run(['sh',str(repo/'experiments/m2-snapshots/graphics-progress/build.sh'),str(out),a.efi_prefix,a.ovmf_code,a.ovmf_vars],check=True)
if a.host_parallel or a.host_cpus is not None:
    (out/'host-cpus').write_text(f'{runtime_hosts if a.runtime_vcpus else vcpu_count}\n')

if a.windows:
    (out/'windows-profile').write_text(f'{a.memory_mib or 1024}\n')
