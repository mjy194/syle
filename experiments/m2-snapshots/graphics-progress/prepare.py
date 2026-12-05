#!/usr/bin/env python3
from pathlib import Path
import argparse,hashlib,json,shutil
p=argparse.ArgumentParser();p.add_argument('--output',type=Path,required=True);a=p.parse_args();repo=Path(__file__).resolve().parents[3];base=repo/'efi/build/managed-firmware-remount-20261118';dest=a.output/'source';a.output.mkdir(parents=True,exist_ok=False)
for line in (base/'source.sha256').read_text().splitlines():
 h,name=line.split(None,1);name=name.strip();f=base/'source'/name;assert hashlib.sha256(f.read_bytes()).hexdigest()==h
 t=dest/name;t.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(f,t)
files=['krnl/arch/x86_64/exceptions.h','hv/firmware_managed.inc','hv/firmware_fwcfg.c','hv/firmware_fwcfg_transaction.c','hv/firmware_fwcfg_transaction.h','hv/firmware_ramfb.c','hv/firmware_ramfb.h','hv/ramfb_config.c','hv/ramfb_config.h','hv/firmware_display.c','hv/firmware_display.h','efi/firmware-graphics.mk','user/mgmt/firmware_lifecycle.h','guest/uefi-disk/boot.c','guest/uefi-disk/fb-probe.c','guest/uefi-disk/build.sh']
for name in files:
 t=dest/name
 t.parent.mkdir(parents=True,exist_ok=True)
 source = repo / name
 if name == "hv/firmware_managed.inc":
     source = repo / "hv/experiments/quiet/firmware_managed.inc"
 if source.suffix == ".mk":
     source = repo / "experiments/efi-make" / source.name
 shutil.copy2(source, t)
 # Keep the verified snapshot's archived C entry and Make rule.
 if source.suffix == '.mk':
     t.write_text((t).read_text().replace('../krnl/main.cpp | build\n\t$(CXX) $(KCXXFLAGS)',
         '../krnl/main.c | build\n\t$(CC) $(KFLAGS)'))
 if name == "hv/firmware_managed.inc":
     text = t.read_text().replace('#include "../../../hvpp/', '#include "../hvpp/')
     text = text.replace('#include "../../../include/', '#include "../include/')
     t.write_text(text.replace('#include "../../', '#include "'))
managed_make = dest/'efi/firmware-managed.mk'
# Restore the frozen include layout; leave verified baseline fragments intact.
managed_make.write_text(managed_make.read_text().replace('../hv/experiments/quiet/', '../hv/'))
for fragment in ('firmware_boot_perf.inc', 'firmware_display_trace.inc', 'firmware_host_resources.inc'):
    t = dest / 'hv' / fragment
    if not t.exists():
        shutil.copy2(repo / 'hv' / 'experiments' / 'quiet' / fragment, t)
shutil.copy2(Path(__file__).with_name('firmware_lifecycle.h'),dest/'user/mgmt/firmware_lifecycle.h')
(a.output/'source.sha256').write_text(''.join(hashlib.sha256(f.read_bytes()).hexdigest()+'  '+str(f.relative_to(dest))+'\n' for f in sorted(dest.rglob('*')) if f.is_file()))
(a.output/'preparation.json').write_text(json.dumps({'base':str(base),'profile':'Ring3 + ramfb DMA/GOP + bounded host scanout + writable disk'},indent=2))
