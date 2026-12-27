"""Run the manual M2 kernel with a persistent disk and local serial console."""
import argparse
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import socket
import subprocess
import sys
import time

p=argparse.ArgumentParser(description=__doc__)
p.add_argument('build',type=Path)
p.add_argument('run_directory',type=Path,help='new private directory for this launch')
p.add_argument('--seed',type=Path,required=True)
p.add_argument('--second-seed',type=Path,help='64 MiB read-only Linux seed for a multi-vm build (defaults to --seed)')
p.add_argument('--disk',type=Path,required=True,help='persistent disk, raw images are created from seed on first use')
p.add_argument('--disk-format', choices=('raw','qcow2'), default='raw',
               help='qcow2 uses an existing standalone guest disk copy')
p.add_argument('--disk-snapshot',action='store_true',help='discard guest disk writes at the end of this launch')
p.add_argument('--disk-overlay',action='store_true',help='allow an existing private qcow2 overlay and retain writes in it')
p.add_argument('--vars',type=Path,required=True)
p.add_argument('--socket',action='store_true',help='use serial.sock for an external terminal')
p.add_argument('--check',action='store_true',help='run the single-VM serial acceptance check and shut down QEMU')
p.add_argument('--idle',type=int,default=130,help='seconds of guest idle in --check mode')
p.add_argument('--display',choices=('none','gtk'),default='none')
p.add_argument('--host-cpus',type=int,choices=range(1,129),metavar='1..128',
               help='override the number of logical CPUs QEMU presents to Syle')
p.add_argument('--vm-pool',metavar='A,B,C',help='runtime vCPU counts, A,0,0 for single, A,B,0 for two slots')
p.add_argument('--host-parallel',action='store_true',help='pin the Syle host vCPUs to distinct physical cores')
p.add_argument('--usb-disk',action='store_true',help='attach persistent guest disk via qemu-xhci + usb-storage instead of PIIX3 IDE')
p.add_argument('--baremetal-clock',action='store_true',help='omit hv-time=on and use invtsc=on to test CPUID.15H bare-metal clock fallback')
p.add_argument('--no-serial',action='store_true',help='detach COM1 UART to test single-VM bare-metal auto-start')
p.add_argument('--debug',action='store_true',help='pause at reset and expose Syle to local GDB')
a=p.parse_args()
if a.disk_overlay and (a.disk_snapshot or a.disk_format!='qcow2'):
    p.error('--disk-overlay requires qcow2 without --disk-snapshot')
if a.debug and a.check:
    p.error('--debug requires interactive execution and cannot be combined with --check')
windows_profile=a.build/'windows-profile'
host_memory='512M'
if windows_profile.is_file():
    guest_mib=windows_profile.read_text().strip() or '1024'
    if guest_mib not in ('1024','4096'):
        p.error('invalid Windows RAM size in build profile')
    host_memory=f'{int(guest_mib)+1024}M'
def validate_profile(menu, hosts, first, second, third):
    if not 1<=hosts<=128 or not 1<=first<=128:
        p.error('invalid vm-pool CPU count')
    if menu in (0,1):
        if second or third:
            p.error('single vm-pool cannot have extra slots')
    elif menu==2:
        if hosts>2 or (first,second,third)!=(1,1,0):
            p.error('invalid paired vm-pool topology')
    elif menu==3:
        if hosts>4 or first>hosts or not 1<=second<=hosts or not 0<=third<=hosts:
            p.error('vm-pool widths must fit 1..4 hosts, with A and B enabled')
    else:
        p.error('unknown vm-pool menu')

runtime=a.build/'runtime-profile'
config=None
if (a.build/'domain-probe').is_file():
    if runtime.is_file() or a.vm_pool is not None:
        p.error('domain-probe does not support runtime vm-pool profiles')
    if a.host_cpus not in (None,2):
        p.error('domain-probe requires --host-cpus 2')
if runtime.is_file():
    record=runtime.read_text().strip()
    if not re.fullmatch(r'[0-3](?: [0-9]{1,3}){4}',record):
        p.error('invalid runtime vm-pool profile')
    menu,host_cpus,first,second,third=map(int,record.split())
    validate_profile(menu,host_cpus,first,second,third)
    if a.vm_pool is not None:
        if not re.fullmatch(r'[0-9]{1,3},[0-9]{1,3},[0-9]{1,3}',a.vm_pool):
            p.error('--vm-pool requires A,B,C')
        first,second,third=map(int,a.vm_pool.split(','))
        menu=3 if second or third else 0
        if menu==3:
            host_cpus=max(min(host_cpus,4),first,second,third)
    if a.host_parallel and not (a.build/'host-cpus').is_file():
        host_cpus=max(host_cpus,2)
    if a.host_cpus is not None:
        host_cpus=a.host_cpus
    validate_profile(menu,host_cpus,first,second,third)
    multi_vm=menu in (2,3)
    if a.vm_pool is not None or a.host_cpus is not None or a.host_parallel:
        config=f'{menu} {host_cpus} {first} {second} {third}\n'
    a.host_parallel=a.host_parallel or host_cpus>1 or multi_vm
    if third:
        host_memory=f'{int(host_memory[:-1])+512}M'
else:
    # Preserve images built before runtime.cfg support, including the M4 probe.
    if a.vm_pool is not None:
        p.error('--vm-pool requires a runtime-profile build')
    multi_vm=(a.build/'multi-vm').is_file()
    host_profile=a.build/'host-cpus'
    pool_profile=a.build/'vm-pool'
    host_cpus=2 if a.host_parallel else 1
    if host_profile.is_file():
        value=host_profile.read_text().strip()
        if not value.isdecimal() or not 1<=int(value)<=128:
            p.error('invalid host CPU count in build profile')
        host_cpus=int(value)
        a.host_parallel=True
    if (a.build/'domain-probe').is_file() and (not host_profile.is_file() or host_cpus!=2 or multi_vm):
        p.error('invalid domain-probe build profile')
    if pool_profile.is_file():
        if not multi_vm or not host_profile.is_file():
            p.error('vm-pool requires multi-vm and host-cpus build profiles')
        counts=pool_profile.read_text().split()
        if len(counts)!=3 or any(n not in ('0','1','2','3','4') for n in counts) or host_cpus<2:
            p.error('invalid guest CPU counts in vm-pool build profile')
        validate_profile(3,host_cpus,*map(int,counts))
        host_memory=f'{int(host_memory[:-1])+512}M'
    if a.host_cpus is not None:
        if multi_vm and a.host_cpus!=host_cpus:
            p.error('multi-vm host CPU count must match the build profile')
        host_cpus=a.host_cpus
if a.second_seed and not multi_vm:
    p.error('--second-seed requires a multi-vm build')
if multi_vm:
    if a.check:
        p.error('--check requires a single VM. Use --socket for external multi-VM checks')
    if a.no_serial:
        p.error('--no-serial is incompatible with the multi-VM management console')
    second_seed=a.second_seed or a.seed
    if not second_seed.is_file() or second_seed.stat().st_size!=67108864:
        p.error('requires a regular 64 MiB second seed')
    host_memory=f'{int(host_memory[:-1])+512}M'
cores={}
if a.host_parallel:
    for cpu in sorted(os.sched_getaffinity(0)):
        topology=Path(f'/sys/devices/system/cpu/cpu{cpu}/topology')
        key=tuple(int((topology/name).read_text()) for name in ('physical_package_id','core_id'))
        if all(part>=0 for part in key):
            cores.setdefault(key,cpu)
    if len(cores)<host_cpus:
        p.error(f'--host-parallel requires {host_cpus} available physical cores')
os.umask(0o077)
out=a.run_directory.resolve()
out.mkdir(exist_ok=False)
disk=a.disk.absolute()
if disk.is_symlink() or not a.seed.is_file() or a.seed.stat().st_size!=67108864:
    p.error('requires a regular 64 MiB seed and a non-symlink disk')
if not disk.exists() and a.disk_format=='raw':
    with disk.open('xb') as target, a.seed.open('rb') as source:
        shutil.copyfileobj(source,target)
if not disk.is_file() or disk.samefile(a.seed) or (multi_vm and disk.samefile(second_seed)) or ',' in str(disk):
    p.error('invalid writable backing file')
if a.disk_format=='qcow2':
    info=json.loads(subprocess.check_output(['qemu-img','info','--output=json','-f','qcow2',str(disk)]))
    size=info['virtual-size']
    if ((info.get('backing-filename') and not a.disk_overlay) or info['format-specific']['data'].get('data-file')
            or not 0<size<=0x0fffffff*512 or size%512):
        p.error('requires a sector-aligned LBA28 qcow2 image; backing files require --disk-overlay')
elif not a.usb_disk and disk.stat().st_size!=67108864:
    p.error('requires a 64 MiB raw disk (or use --usb-disk for larger raw images)')
elif a.usb_disk and (disk.stat().st_size==0 or disk.stat().st_size%512!=0):
    p.error('requires a non-empty 512-byte-aligned raw disk')
esp=out/'esp'
(esp/'EFI/BOOT').mkdir(parents=True)
(esp/'syle').mkdir()
built=a.build/'source/efi/build'
shutil.copyfile(built/'firmware-disk-BOOTX64.EFI',esp/'EFI/BOOT/BOOTX64.EFI')
shutil.copyfile(built/'krnl-firmware-disk.elf',esp/'syle/krnl.elf')
if a.debug:
    symbols=built/'krnl-firmware-disk.elf.debug'
    if not symbols.is_file():
        p.error('debug symbols missing: rebuild this profile with m2/build.py')
    shutil.copyfile(symbols,out/'krnl.debug')
shutil.copyfile(built/'firmware-mgmt.elf',esp/'syle/mgmt.elf')
shutil.copyfile(a.seed,esp/'syle/disk.img')
if multi_vm:
    shutil.copyfile(second_seed,esp/'syle/disk2.img')
if config is not None:
    (esp/'syle/runtime.cfg').write_text(config,encoding='ascii')
shutil.copyfile(Path(__file__).with_name('boot.cfg'), esp/'syle/boot.cfg')
shutil.copyfile(a.vars,out/'vars.fd')
cpu_arg='host,invtsc=on' if a.baremetal_clock else 'host,hv-time=on'
serial_arg='none' if a.no_serial else (('unix:serial.sock,server=on,wait=off' if a.host_parallel else
                'unix:serial.sock,server=on,wait=on') if a.socket or a.check else 'stdio')
cmd=['qemu-system-x86_64','-machine','q35,accel=kvm','-cpu',cpu_arg,
     '-smp',f'{host_cpus},sockets=1,cores={host_cpus},threads=1','-m',host_memory,
     '-drive','if=pflash,format=raw,readonly=on,file=/usr/share/edk2/x64/OVMF_CODE.4m.fd',
     '-drive','if=pflash,format=raw,file=vars.fd','-drive','if=none,id=esp,format=raw,readonly=on,file=fat:esp',
     '-device','virtio-blk-pci,drive=esp,bootindex=1','-nic','none','-display',a.display,'-monitor','none',
     '-serial',serial_arg,
     '-device','isa-debug-exit,iobase=0xf4,iosize=0x04','-no-reboot',
     '-drive','if=none,id=persist-backend,format='+a.disk_format+(',snapshot=on' if a.disk_snapshot else '')+',cache=writeback,aio=threads,file='+str(disk)]
if a.usb_disk:
    cmd.extend(['-device','qemu-xhci,id=persist-xhci',
                '-device','usb-storage,id=persist-usb,bus=persist-xhci.0,drive=persist-backend,removable=off'])
else:
    cmd.extend(['-device','piix3-ide,id=persist-ide,addr=05.0',
                '-device','ide-hd,id=persist-drive,bus=persist-ide.0,unit=0,drive=persist-backend,serial=SYLE-PERSIST-0001,bootindex=2'])
if a.host_parallel:
    cmd.extend(['-qmp','unix:qmp.sock,server=on,wait=off'])
if a.host_parallel or a.debug:
    cmd.append('-S')
if a.debug:
    cmd.extend(['-gdb','unix:gdb.sock,server=on,wait=off'])

def pin_host_cpus():
    with socket.socket(socket.AF_UNIX) as qmp:
        qmp.settimeout(10)
        deadline=time.monotonic()+30
        while True:
            if vm.poll() is not None:
                raise SystemExit(f'QEMU exited before QMP was ready (status {vm.returncode})')
            try:
                qmp.connect(str(out/'qmp.sock'))
                break
            except (FileNotFoundError,ConnectionRefusedError):
                if time.monotonic()>=deadline:
                    raise
                time.sleep(0.05)
        with qmp.makefile('rb') as replies:
            if 'QMP' not in json.loads(replies.readline()):
                raise RuntimeError('invalid QMP greeting')

            def execute(command):
                qmp.sendall(json.dumps({'execute':command}).encode()+b'\n')
                while True:
                    reply=json.loads(replies.readline())
                    if 'return' in reply:
                        return reply['return']
                    if 'error' in reply:
                        raise RuntimeError(reply['error'])

            execute('qmp_capabilities')
            vcpus=sorted(execute('query-cpus-fast'),key=lambda v:v['cpu-index'])
            if [v['cpu-index'] for v in vcpus]!=list(range(host_cpus)):
                raise RuntimeError(f'expected {host_cpus} Syle host CPUs')
            assigned=[]
            for info,((package,core),cpu) in zip(vcpus,cores.items()):
                tid=info['thread-id']
                os.sched_setaffinity(tid,{cpu})
                if os.sched_getaffinity(tid)!={cpu}:
                    raise RuntimeError('host affinity was not applied')
                assigned.append({'syle_cpu':info['cpu-index'],'host_cpu':cpu,
                                 'package':package,'core':core,'qemu_tid':tid})
            (out/'affinity.json').write_text(json.dumps(assigned,indent=2)+'\n')
            if not a.debug:
                execute('cont')

(out/'command.json').write_text(json.dumps(cmd,indent=2))
with subprocess.Popen(cmd, cwd=out) as vm:
    try:
        if a.host_parallel:
            pin_host_cpus()
        if a.debug:
            print('Syle 已暂停在复位入口。在另一个终端运行以下命令连接调试器：', flush=True)
            helper=Path(__file__).with_name('debug.sh').resolve()
            print(shlex.join([str(helper),str(out)]), flush=True)
        if a.check:
            subprocess.run([sys.executable, str(Path(__file__).with_name('check_manual.py')),
                            str(out), '--idle', str(a.idle)], check=True)
        status = vm.wait(timeout=15 if a.check else None)
    finally:
        if vm.poll() is None:
            vm.terminate()
            try:
                vm.wait(timeout=5)
            except subprocess.TimeoutExpired:
                vm.kill()
raise SystemExit(0 if status == 33 else status or 1)
