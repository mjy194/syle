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
p.add_argument('--vcpus',type=int,choices=range(1,129),metavar='1..128',help='L1 guest vCPU count')
p.add_argument('--runtime-vcpus',action='store_true',
               help='enable runtime L1 vCPU selection up to 128')
p.add_argument('--kernel-debug',action='store_true',help='enable the native Syle COM1 debugger')
p.add_argument('--perf',action='store_true',help='collect per-vCPU VMX and host timings')
p.add_argument('--nested',action='store_true',help='enable the guest VMX initialization profile')
p.add_argument('--host-cpus',type=int,choices=range(1,129),metavar='1..128',
               help='default QEMU host topology')
p.add_argument('--host-parallel',action='store_true',help='default to SMP discovery at boot')
p.add_argument('--trace-display',action='store_true',help='sample Windows boot and BasicDisplay framebuffer mappings')
p.add_argument('--trace-e1-cr8',action='store_true',help='trace BSP CR8 writes during Windows vector 0xe1')
p.add_argument('--trace-l2-clock',action='store_true',help='trace explicitly tagged L2 RDTSC samples')
p.add_argument('--trace-windows-ipi',action='store_true',help='count post-receipt AP interrupt groups and delivered guest IPIs')
p.add_argument('--trace-l1-latency',action='store_true',help='account for tagged L1 wakeup probe windows')
p.add_argument('--nested-vmx-timer',action='store_true',help='advertise the L1 VMX preemption timer')
p.add_argument('--domain-probe',action='store_true',help='M4 two-host-CPU isolation test with a single L1 vCPU')
p.add_argument('--multi-vm',action='store_true',help='two managed single-vCPU machines on one or two host CPUs')
p.add_argument('--vm-pool',metavar='A,B,C',help='vCPUs per machine, e.g. 2,2,0 or 4,2,1 (0 disables C)')
a=p.parse_args()
if a.vm_pool is not None:
    if a.multi_vm or a.domain_probe or a.runtime_vcpus or a.vcpus is not None or a.dual_vcpu:
        p.error('--vm-pool supplies its own machine and vCPU counts')
    counts=a.vm_pool.split(',')
    if len(counts)!=3 or any(v not in ('0','1','2','3','4') for v in counts) or '0' in counts[:2]:
        p.error('--vm-pool requires A,B in 1..4 and C in 0..4')
    a.host_cpus=a.host_cpus or max(2,*map(int,counts))
    if not 1<=a.host_cpus<=4 or max(map(int,counts))>a.host_cpus:
        p.error('--vm-pool requires 1..4 host CPUs and each VM must fit the host')
    a.multi_vm=a.host_parallel=True
    a.vcpus=int(counts[0])
elif a.multi_vm:
    if a.domain_probe or a.runtime_vcpus or a.dual_vcpu or a.vcpus not in (None,1) or a.host_cpus not in (None,1,2):
        p.error('--multi-vm requires one fixed vCPU per machine and one or two host CPUs')
    if a.host_parallel and a.host_cpus == 1:
        p.error('--host-parallel conflicts with --host-cpus 1')
    a.host_parallel = a.host_parallel or a.host_cpus == 2
if a.domain_probe:
    if not a.nested or a.windows or a.runtime_vcpus or a.dual_vcpu or a.vcpus not in (None, 1):
        p.error('--domain-probe requires --nested and a single fixed Linux vCPU')
    a.host_parallel=True
if a.memory_mib and not a.windows:
    p.error('--memory-mib requires --windows')
if a.windows and (a.runtime_vcpus or a.dual_vcpu or a.vcpus not in (None,1,4)):
    p.error('--windows supports fixed 1 or 4 vCPUs')
if a.host_cpus is not None and not a.multi_vm:
    if a.domain_probe and a.host_cpus!=2:
        p.error('--domain-probe requires two host CPUs')
    if a.host_parallel and a.host_cpus==1:
        p.error('--host-parallel conflicts with --host-cpus 1')
    a.host_parallel=a.host_cpus>1
if a.windows and a.nested and not (a.vcpus==4 and a.host_parallel):
    p.error('nested Windows requires --vcpus 4 --host-parallel')
runtime_hosts=a.host_cpus or 4
if a.dual_vcpu and a.vcpus not in (None,2):
    p.error('--dual-vcpu is an alias for --vcpus 2')
vcpu_count=a.vcpus if a.vcpus is not None else (2 if a.dual_vcpu else 1)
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
for part in ['efi','boot','krnl','hv','hvpp','include','user']:
    shutil.copytree(repo/part,src/part,ignore=shutil.ignore_patterns('build','tests','__pycache__','.git'))
# HV implementations belong to hv; only firmware/host assembly is overlaid.
platform_dir=repo/'m2/platform'
if platform_dir.is_dir():
    for platform_part in platform_dir.iterdir():
        if platform_part.name not in ('efi','krnl'):
            raise RuntimeError(f'unsupported source overlay: {platform_part.name}')
        shutil.copytree(platform_part,src/platform_part.name,dirs_exist_ok=True)
build_dir = src / 'efi/build'
settings = {
    'BUILD_TESTING': 'OFF',
    'SYLE_EFI_TESTS': 'OFF',
    'SYLE_UEFI_RUNTIME': 'ON',
    'SYLE_PERF': 'ON' if a.perf else 'OFF',
    'SYLE_SOURCE_DIR': src,
    'EFI_PREFIX': Path(a.efi_prefix).resolve(),
    'OVMF_CODE': Path(a.ovmf_code).resolve(),
    'OVMF_VARS': Path(a.ovmf_vars).resolve(),
    'VCPUS': vcpu_count,
}
if a.windows:
    settings['MEMORY_MIB'] = a.memory_mib or 1024
if a.vm_pool:
    settings.update(VM_POOL='ON', POOL_B=counts[1], POOL_C=counts[2], POOL_HOSTS=a.host_cpus)
for option in ('windows', 'host_parallel', 'runtime_vcpus', 'nested', 'kernel_debug',
               'trace_display', 'trace_e1_cr8', 'trace_l2_clock', 'trace_windows_ipi',
                'trace_l1_latency', 'nested_vmx_timer', 'domain_probe', 'multi_vm'):
    if option.startswith('trace_') and not getattr(a, option):
        continue
    settings[option.upper()] = 'ON' if getattr(a, option) else 'OFF'
subprocess.run(['cmake', '-S', str(repo), '-B', str(build_dir), '-G', 'Ninja',
                *(f'-D{name}={value}' for name, value in settings.items())], check=True)
subprocess.run(['cmake', '--build', str(build_dir), '--target', 'image'], check=True)
hosts=1
if a.multi_vm:
    (out/'multi-vm').touch()
    hosts=a.host_cpus or (2 if a.host_parallel else 1)
    (out/'host-cpus').write_text(f'{hosts}\n')
    if a.vm_pool:
        (out/'vm-pool').write_text(' '.join(counts)+'\n')
elif a.host_parallel or a.host_cpus is not None:
    hosts = a.host_cpus or (2 if a.domain_probe else (runtime_hosts if a.runtime_vcpus else max(2,vcpu_count)))
    (out/'host-cpus').write_text(f'{hosts}\n')

# Record the launch defaults alongside the image. The M4 probe has its own
# fixed topology and cannot participate in runtime pool overrides.
if a.domain_probe:
    (out/'domain-probe').touch()
else:
    menu=3 if a.vm_pool else 2 if a.multi_vm else int(a.runtime_vcpus)
    widths=' '.join(counts) if a.vm_pool else f'{vcpu_count} {int(a.multi_vm)} 0'
    (out/'runtime-profile').write_text(f'{menu} {hosts} {widths}\n')

if a.windows:
    (out/'windows-profile').write_text(f'{a.memory_mib or 1024}\n')
