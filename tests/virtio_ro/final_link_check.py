"""Static assertions for the isolated default-kernel-shaped link proof only."""
import hashlib,json,pathlib,subprocess,sys
build,out=map(pathlib.Path,sys.argv[1:])
def cmd(*args):return subprocess.check_output(args,text=True)
elf=out/'authority-link-proof.elf'
linkmap=(out/'kernel.map').read_text()
objects=[build/line[5:] for line in linkmap.splitlines() if line.startswith('LOAD ')]
assert objects.count(build/'k-authority.o')==1
assert all(p.suffix=='.o' and p.name not in ('k-memory.o','memory.cpp.o') for p in objects)
assert not list(build.rglob('memory.cpp.o')) and not (build/'k-memory.o').exists()
for p in objects:
    assert '.gnu.lto_' not in cmd('readelf','-SW',str(p)),p
    assert not any(t in cmd('nm','-u',str(p)) for t in ('pmm_raw_','pmm_owned_','vlm_')),p
symbols=cmd('nm','-g','--defined-only',str(elf))
assert not any(tag in symbols for tag in ('pmm_raw_','pmm_owned_','vlm_','pna_test_'))
for name in ('pmm_init','pmm_free_page','pmm_alloc_page','pna_start','pna_end','vro_wb_publish','kernel_entry'):
    assert sum(line.split()[-1]==name for line in symbols.splitlines())==1,name
if any(p.name.endswith('linux_guest_memory.o') for p in objects):
    for name in ('lgm_prepare','lgm_prepare_roles','lvh_open','lvh_open_roles'):
        assert sum(line.split()[-1]==name for line in symbols.splitlines())==1,name
assert not cmd('nm','-u',str(elf)).strip()
values={line.split()[-1]:int(line.split()[0],16) for line in symbols.splitlines()}
assert values['__kernel_start']==0x04000000
assert 0<values['__kernel_end']-values['__kernel_start']<=0x800000
assert 'EXEC (Executable file)' in cmd('readelf','-h',str(elf))
assert 'There are no relocations' in cmd('readelf','-r',str(elf))
assert 'There is no dynamic section' in cmd('readelf','-d',str(elf))
assert 'mfence' in cmd('objdump','-d','--disassemble=vro_wb_publish',str(elf))
assert 'rdmsr' in cmd('objdump','-d',str(elf))
sources={}
# Ninja consumes compiler dependency files. Check every linked compilation
# against its dependency log, excluding the separately localized PMM.
for obj in objects:
    if obj==build/'k-authority.o':continue
    deps=cmd('ninja','-C',str(build),'-t','deps',str(obj.relative_to(build))).splitlines()
    assert deps and '(VALID)' in deps[0] and len(deps)>1,obj
    for line in deps[1:]:
        if not line.strip():continue
        p=(build/line.strip()).resolve()
        if str(p) not in sources:sources[str(p)]=hashlib.sha256(p.read_bytes()).hexdigest()
here=pathlib.Path(__file__).resolve().parent
for name in ('native_compile.sh','native_candidate.c','native_candidate.h','lease_model.c','lease_model.h','pmm_authority.c','pmm_authority.h','wb_publish.c','wb_publish.h','../../krnl/mem/memory.cpp','../../include/krnl/mem.hpp','../../krnl/arch/x86_64/link.ld','link_proof.cmake','../../CMakeLists.txt','../../efi/CMakeLists.txt','../../efi/tests/CMakeLists.txt','../../hv/CMakeLists.txt','../../hvpp/CMakeLists.txt'):
    p=(here/name).resolve();sources[str(p)]=hashlib.sha256(p.read_bytes()).hexdigest()
manifest={'sources':sources,'kernel_memory_bytes':values['__kernel_end']-values['__kernel_start'],'scope':'static final-link proof only; NOT booted, no DMA integration',
          'elf_sha256':hashlib.sha256(elf.read_bytes()).hexdigest(),
          'objects':{str(p.relative_to(build)):hashlib.sha256(p.read_bytes()).hexdigest() for p in objects},
          'elf_bytes':elf.stat().st_size,'no_lto_sections':True,'native_executed':False}
(out/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
print('final ELF static checks: PASS (no native runtime proof)')
