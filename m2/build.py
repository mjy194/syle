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
p.add_argument('--windows', action='store_true', help='single-vCPU Windows UEFI bring-up profile with NX')
p.add_argument('--dual-vcpu',action='store_true',help='alias for --vcpus 2')
p.add_argument('--vcpus',type=int,choices=range(1,9),metavar='1..8',help='L1 guest vCPU count')
p.add_argument('--runtime-vcpus',action='store_true',
               help='enable runtime L1 vCPU selection up to 128')
p.add_argument('--nested',action='store_true',help='enable the guest VMX initialization profile')
p.add_argument('--host-cpus',type=int,choices=range(1,129),metavar='1..128',
               help='number of physical execution cores for the runtime L1 profile')
p.add_argument('--host-parallel',action='store_true',help='use four host CPUs for runtime L1 guests or one per fixed vCPU')
p.add_argument('--trace-l2-clock',action='store_true',help='trace explicitly tagged L2 RDTSC samples')
p.add_argument('--trace-l1-latency',action='store_true',help='account for tagged L1 wakeup probe windows')
p.add_argument('--nested-vmx-timer',action='store_true',help='advertise the L1 VMX preemption timer')
a=p.parse_args()
if a.windows and (a.nested or a.runtime_vcpus or a.host_parallel or a.dual_vcpu or a.vcpus not in (None,1)):
    p.error('--windows currently requires one vCPU without nesting')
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
if a.trace_l2_clock and not (vcpu_count==2 and a.nested and not a.runtime_vcpus):
    p.error('--trace-l2-clock requires a fixed --vcpus 2 build with --nested')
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
    build_windows_acpi(out, src/'krnl')
with (src/'efi/firmware-managed-runtime.mk').open('a') as f:
    f.write('\nbuild/fmg-ring3.o build/fconsole-runtime.o: KFLAGS += -DSYLE_HOST_UART_INPUT\n')
    if a.windows or vcpu_count>1 or a.runtime_vcpus:
        f.write('build/fmg-observer.o: ../krnl/firmware_hpet.inc ../krnl/firmware_lapic_register.inc\n')
    if a.windows:
        f.write('build/fmg-observer.o: ../krnl/firmware_windows_irq.inc ../krnl/firmware_hpet_irq.h\n'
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
    if a.trace_l2_clock:
        f.write('build/fmg-observer.o: KFLAGS += -DSYLE_TRACE_L2_CLOCK\n')
    if a.trace_l1_latency:
        f.write('build/fmg-observer.o: KFLAGS += -DSYLE_TRACE_L1_LATENCY\n'
                'build/fmg-observer.o: ../krnl/firmware_l1_latency.inc\n')
    if a.nested_vmx_timer:
        f.write('build/fmg-observer.o build/fmg-nested-model.o: KFLAGS += -DSYLE_NESTED_VMX_TIMER\n')
    if a.host_parallel:
        f.write('build/fdisk-loader.o: CFLAGS += -DSYLE_M2_HOST_PARALLEL\n'
                'build/fmg-ring3.o build/fmg-observer.o build/fp-linux_vcpu_backend.o build/fp-linux_vcpu_native.o: KFLAGS += -DSYLE_M2_HOST_PARALLEL\n'
                'build/fp-native-asm.o: FP_NATIVE_FLAGS += -DSYLE_M2_HOST_PARALLEL\n'
                'build/fmg-observer.o: ../krnl/firmware_host_parallel.inc ../krnl/smp_boot_platform.inc\n'
                'build/krnl-firmware-disk.elf: build/k-smp-acpi.o build/k-smp-cpu.o build/k-smp-entry.o\n')
        if a.runtime_vcpus:
            f.write(f'KFLAGS += -DSYLE_HOST_CPU_COUNT={runtime_hosts}\n')
            if runtime_hosts>4 or a.nested:
                # Per-owner VMX state, stacks and interrupt tables live in ELF BSS.
                f.write('KFLAGS += -DSYLE_KERNEL_MAX_SPAN=67108864u\n'
                        'CFLAGS += -DSYLE_KERNEL_MAX_SPAN=67108864u\n'
                        'build/krnl-firmware-disk.elf: KERNEL_LINK_FLAGS += --defsym=syle_kernel_span=67108864\n')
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
    (out/'windows-profile').touch()
