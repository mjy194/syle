#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../devices/vtd_iommu.cpp"
#include "../mem/memory.cpp"

static uint32_t registers[1024];
static unsigned maps;
namespace krnl::page {
    svc &ref() noexcept { static svc s; return s; }
    krnl::ptr<std::byte> svc::mmio(uint64_t pa, size_t bytes) const noexcept {
        return krnl::ptr<std::byte>(reinterpret_cast<uintptr_t>(paging_map_mmio(pa, bytes)));
    }
}
void *paging_map_mmio(uint64_t pa, size_t bytes){
 assert(pa==4096u&&bytes==4096u);++maps;return registers;
}
void *paging_phys_to_virt(uint64_t pa){
 (void)pa;assert(!"no ACPI probing for an unauthorized BDF");return 0;
}

int main(void){
 const bool selected=SYLE_PLATFORM_IOMMU_BDF==0x30u;
 assert(krnl_platform_vtd_authorized(0,6,0)==selected);
 assert(!krnl_platform_vtd_authorized(0,7,0));
 assert(!host_dma_device_supported(4096,0,7,0)&&!maps);
 if(!selected)assert(!host_dma_device_supported(4096,0,6,0)&&!maps);
 /* This calls only the production register reader against an ordinary
  * in-memory register block. No PCI I/O, allocators or DMA are involved. */
 registers[VTD_VER/4u]=0x10u;
 registers[VTD_CAP/4u]=1u<<10;
 registers[VTD_ECAP/4u]=(0x10u<<8)|(1u<<6);
 uint32_t before[1024];memcpy(before,registers,sizeof before);
 struct vtd_unit unit={0};uint64_t cap=0;
 assert(probe_unit(4096u,&unit,&cap)&&unit.reg_base==4096u&&unit.iro==0x100u);
 assert(cap==(UINT64_C(1)<<10)&&maps==1);
 struct vtd_unit again={0};
 assert(probe_unit(4096u,&again,0)&&again.regs==unit.regs&&maps==1&&
        !memcmp(before,registers,sizeof before));
 /* Read-only checks for an ordinary complete active record; no VT-d
  * commands are written by this fixture. No-owner flush is a no-op. */
 unit.root_state=ROOT_INSTALLED;unit.translation_requested=true;unit.enabled=true;
 unit.our_root=0x2000u;unit.bdfs[0]=0x30u;unit.bdf_count=1;
 registers[VTD_RTADDR/4u]=0x2000u;
 registers[VTD_GSTS/4u]=GSTS_TE;
 assert(vtd_bdf_matches(&unit,0x30u)&&vtd_bdf_matches(&unit,0xffffu));
 assert(vtd_translation_ready(&unit));
 assert(host_dma_flush_iotlb(0x30u)&&host_dma_flush_iotlb(0xffffu));
 puts(selected ? "VT-d platform policy: exact opt-in and read-only compatible CAP/ECAP PASS" :
                 "VT-d platform policy: default denies probing and compatible CAP/ECAP accepts PASS");
}
