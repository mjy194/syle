#define PCI_PT_TEST
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
static uint32_t config[64],probe_masks[6];
static unsigned probing;
static unsigned maps, unmaps;
static uint32_t pci_r32(uint8_t b,uint8_t d,uint8_t f,uint8_t off) {
    (void)b;(void)d;(void)f;
    if(probing && off>=0x10 && off<=0x24 && config[off/4]==UINT32_MAX) return probe_masks[(off-0x10)/4];
    return config[off/4];
}
static void pci_w32(uint8_t b,uint8_t d,uint8_t f,uint8_t off,uint32_t v) {
    (void)b;(void)d;(void)f;
    if(probing && off>=0x10 && off<=0x24 && v==UINT32_MAX) assert(!(config[1]&7));
    config[off/4]=v;
}
static void pci_w16(uint8_t b,uint8_t d,uint8_t f,uint8_t off,uint16_t v) {
    uint32_t shift=(off&2)*8,old=pci_r32(b,d,f,off);
    pci_w32(b,d,f,off,(old&~(0xffffu<<shift))|((uint32_t)v<<shift));
}
#include "../../hvpp/mach/pci_passthrough.cpp"
void log_text(const char *s) {(void)s;}
void log_hex(uint64_t v) {(void)v;}
bool fwm_map_mmio_bar(struct firmware_memory *m,unsigned s,uint64_t g,uint64_t h,size_t n) {
    (void)m;(void)s;(void)g;(void)h;(void)n;maps++;return true;
}
static struct fwm_mmio_hole captured_holes[2];
bool fwm_map_mmio_bar_filtered(struct firmware_memory *m,unsigned s,uint64_t g,uint64_t h,size_t n,const struct fwm_mmio_hole holes[2]) {
    memcpy(captured_holes,holes,sizeof captured_holes);
    return fwm_map_mmio_bar(m,s,g,h,n);
}
bool fwm_map_mmio_bar_large(struct firmware_memory *m,unsigned s,uint64_t g,uint64_t h,size_t n,bool wc) {
    assert(!wc);return fwm_map_mmio_bar(m,s,g,h,n);
}
bool fwm_unmap_mmio_bar(struct firmware_memory *m,unsigned s) { (void)m;(void)s;unmaps++;return true; }
void *paging_map_mmio(uint64_t physical,size_t size) {
    static uint32_t dummy[4096];assert(physical && size<=sizeof(dummy));return dummy;
}
static unsigned dma_checks, dma_dev;
static unsigned dma_enable_calls, dma_disable_calls, dma_flush_calls;
static uint16_t dma_last_flush_bdf;
static bool dma_enabled_mock, dma_enable_ok = true, dma_disable_ok = true, dma_flush_ok = true;
bool host_dma_device_supported(uint64_t rsdp,uint8_t bus,uint8_t dev,uint8_t fn) {
    assert(rsdp==1 && bus==0 && fn==0);
    ++dma_checks;
    dma_dev=dev;
    return true;
}
bool host_dma_enable(uint64_t, const struct host_dma_device *, unsigned, const struct host_dma_range *, size_t) {
    ++dma_enable_calls;
    if (!dma_enable_ok)
        return false;
    dma_enabled_mock = true;
    return true;
}
bool host_dma_disable(void) {
    ++dma_disable_calls;
    if (!dma_disable_ok)
        return false;
    dma_enabled_mock = false;
    return true;
}
bool host_dma_active(void) {
    return dma_enabled_mock;
}
bool host_dma_flush_iotlb(uint16_t bdf) {
    ++dma_flush_calls;
    dma_last_flush_bdf = bdf;
    return dma_flush_ok;
}
static void iommu_hvdev_tests(void) {
    memset(&pt, 0, sizeof(pt));
    memset(config, 0, sizeof(config));
    memset(probe_masks, 0, sizeof(probe_masks));
    dma_enable_calls = dma_disable_calls = dma_flush_calls = 0;
    dma_last_flush_bdf = 0;
    dma_enabled_mock = false;
    dma_enable_ok = dma_disable_ok = dma_flush_ok = true;

    struct pci_pt_dev *d = &pt.devs[0];
    *d = pci_pt_dev{};
    d->active = true;
    d->slot = 0;
    d->bus = 0;
    d->dev = 4;
    d->fn = 0;
    config[1] = 0x00100000u;
    config[4] = 0x90000000u;
    probe_masks[0] = 0xfffff000u;
    probing = 1;
    assert(probe_bars(d));
    probing = 0;

    const host_dma_device devs[1] = {{0, 4, 0}};
    const uint64_t dummy_pages[2] = {0x1000000u, 0x2000000u};
    const host_dma_range ranges[2] = {{0u, &dummy_pages[0], 256u}, {UINT64_C(0x100000000), &dummy_pages[1], 512u}};
    pt.any_active = true;
    pt_iommu = {};
    pt_iommu.acpi_rsdp = 1;
    pt_iommu.bdfs = devs;
    pt_iommu.count = 1;
    pt_iommu.ranges = ranges;
    pt_iommu.range_count = 2;
    pt_iommu.bound_range_count = 2;
    pt_iommu.bound_ranges[0] = {0u, 256u * UINT64_C(4096)};
    pt_iommu.bound_ranges[1] = {UINT64_C(0x100000000), 512u * UINT64_C(4096)};
    const syle::iommu_ops ops{&pt_iommu, pt_iommu_map_dma, pt_iommu_unmap_dma, pt_iommu_flush_iotlb};

    /* Unknown BDF rejected before enabling VT-d. */
    assert(!pt_iommu_map_dma(&pt_iommu, 0x0008u, 0u, 0x1000000u, 4096u, 3u));
    assert(dma_enable_calls == 0);

    /* Multi-range bind (low + high RAM) enables VT-d once and flushes IOTLB per range. */
    assert(hvdev_for(d).bind_iommu(ops, 0u, dummy_pages[0], 256u * UINT64_C(4096), 3u) == syle::hv_status::ok);
    assert(hvdev_for(d).bind_iommu(ops, UINT64_C(0x100000000), dummy_pages[1], 512u * UINT64_C(4096), 3u) == syle::hv_status::ok);
    assert(dma_enable_calls == 1 && dma_flush_calls == 2 && dma_last_flush_bdf == 0x0020u);
    assert(pt_iommu.bound_count == 2 && hvdev_for(d).dma_mapping_count() == 2);
    pt_iommu.bdfs = nullptr;
    pt_iommu.ranges = nullptr;

    /* IOTLB flush failure during shutdown quarantines hvdev and retains state for retry. */
    dma_flush_ok = false;
    assert(!pci_pt_shutdown());
    assert(hvdev_for(d).iommu_quarantined() && hvdev_for(d).iommu_bound());
    assert(pt.any_active && d->active && dma_disable_calls == 0);

    /* Retry after IOTLB flush recovers completes full multi-range unbind and disables VT-d once. */
    dma_flush_ok = true;
    assert(pci_pt_shutdown());
    assert(!hvdev_for(d).iommu_bound() && !hvdev_for(d).iommu_quarantined());
    assert(!pt.any_active && !d->active && dma_disable_calls == 1 && !dma_enabled_mock);
    assert(pt_iommu.bound_count == 0 && pt_iommu.bound_range_count == 0);
}
static void test_admission(void) {
    syle_pci_inventory inventory{};
    inventory.count = 5;
    inventory.devices[0].bdf = 8;  inventory.devices[0].class_revision = 0x02000000u; inventory.devices[0].msi = 0x80;
    inventory.devices[1].bdf = 16; inventory.devices[1].class_revision = 0x01080200u; inventory.devices[1].msi = 0x80; /* Host boot controller. */
    inventory.devices[2].bdf = 24; inventory.devices[2].class_revision = 0x01080200u; inventory.devices[2].msi = 0x80; inventory.devices[2].flags = SYLE_PCI_BAD_CAPS;
    inventory.devices[3].bdf = 32; inventory.devices[3].class_revision = 0x01080200u; inventory.devices[3].msi = 0x80; /* Eligible guest NVMe. */
    inventory.devices[4].bdf = 40; inventory.devices[4].class_revision = 0x01080200u; inventory.devices[4].msi = 0x80; inventory.devices[4].flags = SYLE_PCI_AMBIGUOUS_PARENT;
    discovery_context disc{};
    disc.acpi_rsdp = 1; disc.has_boot_controller = true; disc.boot_controller = host_block_controller{0, 2, 0};
    memset(&pt,0,sizeof(pt));
    memset(config,0,sizeof(config));memset(probe_masks,0,sizeof(probe_masks));
    dma_checks=0;
    config[1]=0x00100000;
    config[2]=0x01080200;
    config[4]=0x90000000;probe_masks[0]=0xfffff000;
    config[0x34/4]=0x80;config[0x80/4]=0x00800005;
    pt.irqs_used=PCI_PT_IRQS-1;
    probing=1;discover_inventory(&inventory,&disc,discover_device);probing=0;
    assert(disc.count==1 && disc.bdfs[0].dev==4);
    assert(dma_checks==1 && dma_dev==4 && pt.irqs_used==PCI_PT_IRQS);
    assert(pt.devs[0].active && pt.devs[0].guest_dev==4 && pt.devs[0].obs.is_nvme);
    assert(!pci_pt_has_nvme()); /* Probe not yet published. */
    pt.any_active=true;
    assert(pci_pt_has_nvme());
    pt.devs[0].active=false;
    assert(!pci_pt_has_nvme());
    memset(&pt,0,sizeof(pt));memset(config,0,sizeof(config));memset(probe_masks,0,sizeof(probe_masks));
    assert(!pci_pt_has_nvme());
}
static void probe_tests(void) {
    pci_pt_dev d{};
    memset(config,0,sizeof(config));memset(probe_masks,0,sizeof(probe_masks));
    config[4]=4;config[5]=0x48;probe_masks[0]=0xffffc004;probe_masks[1]=UINT32_MAX;
    config[6]=0x90000000;probe_masks[2]=0xfffff000;
    config[8]=0x3001;probe_masks[4]=0xffffffe1;
    probing=1;assert(probe_bars(&d));probing=0;
    assert(d.bars[0].size==0x4000 && d.bars[1].high && d.bars[2].size==4096 && d.bars[4].io);
    assert(config[4]==4 && config[5]==0x48 && config[6]==0x90000000 && config[8]==0x3001);
    memset(config,0,sizeof(config));
}
static void probe_failure_tests(void) {
    memset(&pt,0,sizeof(pt));
    memset(config,0,sizeof(config));memset(probe_masks,0,sizeof(probe_masks));
    config[1]=0x00100407;
    config[0x34/4]=0x80;
    config[0x80/4]=0x00819005; /* enabled MSI, then MSI-X */
    config[0x90/4]=0x8000a011;
    config[0xa0/4]=1;config[0xa4/4]=3; /* PM capability in D3 */
    uint32_t saved[64];memcpy(saved,config,sizeof(saved));
    /* Missing BARs must restore decode/BME and both interrupt controls. */
    probing=1;
    assert(!probe_one_device(0,4,0,1,0,false));
    assert(!memcmp(config,saved,sizeof(saved)) && !pt.devs[0].active);
    config[4]=0x90000000;probe_masks[0]=0xfffff000;
    config[0x94/4]=6; /* invalid MSI-X BIR */
    memcpy(saved,config,sizeof(saved));
    assert(!probe_one_device(0,4,0,1,0,false));
    assert(!memcmp(config,saved,sizeof(saved)) && !pt.irqs_used);
    /* A failed reset attempt must stay disabled and retain its BDF. */
    config[0x80/4]=0x00810005; /* MSI only */
    assert(!probe_one_device(0,4,0,2,0,true));
    assert(reset_failed_count==1 && reset_failed_bdfs[0]==16);
    assert(!(config[1]&7) && !pt.devs[0].active);
    memcpy(saved,config,sizeof(saved));
    assert(!probe_one_device(0,4,0,2,0,true));
    assert(!memcmp(config,saved,sizeof(saved)));
    reset_failed_count=0;
    probing=0;memset(&pt,0,sizeof(pt));memset(config,0,sizeof(config));
}
static void bar_tests(void) {
    pci_pt_bar b[6]{};
    assert(pci_pt_bar_decode(0x90000008,0,0xfffff008,0,&b[0]));
    assert(b[0].size==4096 && b[0].flags==8);
    pci_pt_bar_write(b,0,UINT32_MAX);assert(pci_pt_bar_read(b,0)==0xfffff008);
    pci_pt_bar_write(b,0,0x80001128);assert(pci_pt_bar_read(b,0)==0x80001008);
    assert(pci_pt_bar_decode(4,0x48,0xffffc004,UINT32_MAX,&b[2]));b[3].high=true;
    assert(b[2].host==UINT64_C(0x4800000000) && b[2].size==0x4000);
    pci_pt_bar_write(b,2,UINT32_MAX);pci_pt_bar_write(b,3,UINT32_MAX);
    assert(pci_pt_bar_read(b,2)==0xffffc004 && pci_pt_bar_read(b,3)==UINT32_MAX);
    pci_pt_bar_write(b,3,1);pci_pt_bar_write(b,2,0x80000004);
    assert(b[2].guest==UINT64_C(0x180000000));
    pci_pt_bar_write(b,3,0);assert(b[2].guest==0x80000000);
    assert(pci_pt_bar_decode(0x3001,0,0xffffffe1,0,&b[4]) && b[4].size==32);
    pci_pt_bar_write(b,4,UINT32_MAX);assert(pci_pt_bar_read(b,4)==0xffffffe1);
    assert(pci_pt_bar_decode(0,0,0,0,&b[5]) && !b[5].size);
    assert(!pci_pt_bar_decode(4,1,0,0xfffffffe,&b[5])); /* over 512 MiB */
    assert(!pci_pt_bar_decode(0x90000000,0,0xfffef000,0,&b[5])); /* non-power-of-two */
    assert(!pci_pt_message(0xfee00000,1,0x40));
    assert(!pci_pt_message(0xfee00000,0,0x440)); /* NMI delivery */
    assert(pci_pt_message(0xfee03000,0,0x4040));
}
static void put(uint64_t addr,uint64_t value,unsigned width) {
    assert(pci_pt_access(addr,width,false,true,&value));
}
static uint64_t get(uint64_t addr,unsigned width) {
    uint64_t v=0;assert(pci_pt_access(addr,width,false,false,&v));return v;
}
int main(void) {
    bar_tests();probe_tests();probe_failure_tests();test_admission();iommu_hvdev_tests();
    syle::hvdev::mmio_obs trace{}; trace.is_nvme = true;
    syle::hvdev::observe_mmio(trace,0,0x28,8,true,UINT64_C(0x123456789abcdef0));
    assert(trace.nvme_seen==((1u<<6)|(1u<<7)));
    assert(trace.nvme_values[6]==0x9abcdef0 && trace.nvme_values[7]==0x12345678);
    syle::hvdev::observe_mmio(trace,0,0x1c,4,false,1);
    assert(trace.nvme_values[4]==1 && trace.mmio_reads==1 && trace.mmio_writes==1);
    syle::hvdev::observe_mmio(trace,0,0x1c,4,true,0); /* A write is not a CSTS observation. */
    assert(trace.nvme_values[4]==1 && trace.last_write && trace.last_offset==0x1c);
    unsigned seen=trace.nvme_seen;
    syle::hvdev::observe_mmio(trace,2,0,8,false,0); /* MSI-X BAR is not NVMe BAR0. */
    syle::hvdev::observe_mmio(trace,0,0x1000,4,true,7);
    assert(trace.nvme_seen==seen && trace.last_value==7 && trace.last_offset==0x1000);
    static uint32_t table[64],pba[2],ordinary[1024];
    memset(table,0xcc,sizeof(table));
    struct pci_pt_dev *d=&pt.devs[0];
    *d=pci_pt_dev{};d->active=true;d->guest_dev=4;d->phys_msix_cap=0xa0;
    d->bars[0]=pci_pt_bar{};d->bars[0].size=4096;d->bars[0].host=0x90000000;d->bars[0].guest=0x80000000;d->bars[0].va=(volatile uint8_t *)ordinary;
    d->bars[2]=pci_pt_bar{};d->bars[2].size=sizeof(table);d->bars[2].host=0x91000000;d->bars[2].guest=0x80002000;d->bars[2].va=(volatile uint8_t *)table;
    d->bars[4]=pci_pt_bar{};d->bars[4].size=8;d->bars[4].host=0x92000000;d->bars[4].guest=0x80004000;d->bars[4].va=(volatile uint8_t *)pba;
    config[0xa0/4]=0x000f0011;config[0xa4/4]=2;config[0xa8/4]=4;
    pt.host_bsp_apic_id=3;pt.any_active=true;
    config[0xa4/4]=6;assert(!validate_msix(d));config[0xa4/4]=2;
    config[0xa8/4]=2;assert(!validate_msix(d));config[0xa8/4]=4;
    pt.irqs_used=PCI_PT_IRQS;assert(!validate_msix(d));
    pt.irqs_used=PCI_PT_IRQS-1;assert(validate_msix(d) && d->irq_count==1);prepare_msix(d);
    pt.irqs_used=0;
    assert(validate_msix(d) && d->irq_count==8);prepare_msix(d);
    for(unsigned i=0;i<16;i++) assert(table[4*i+3]==1);
    bool flush=false;
    assert(vcfg_write_dword(d,4,6,NULL,&flush) && maps==1 && flush);
    assert(vcfg_read_dword(d,0x34)==0x90);
    assert((vcfg_read_dword(d,0x90)>>16)==7);
    assert(vcfg_write_dword(d,0x90,0x80000000,NULL,&flush));
    put(0x80002000,0xfee0b000,8);put(0x80002008,0x61,4);put(0x8000200c,0,4);
    assert(get(0x80002000,8)==0xfee0b000);
    assert(table[0]==0xfee03000 && table[1]==0 && table[2]==0x50 && table[3]==0);
    uint8_t vector,dest;
    pci_pt_irq_mask=1;assert(pci_pt_take_irq(&vector,&dest) && vector==0x61 && dest==11);
    put(0x8000200c,1,4);pci_pt_irq_mask=1;
    assert(!pci_pt_take_irq(&vector,&dest));assert(get(0x80004000,8)==1);
    put(0x8000200c,0,4);assert(pci_pt_take_irq(&vector,&dest));
    put(0x80002010,0xfee02000,8);put(0x80002018,0x62,8);
    assert(table[6]==0x51 && table[7]==0);
    pci_pt_irq_mask=2;assert(pci_pt_take_irq(&vector,&dest) && vector==0x62 && dest==2);
    assert(vcfg_write_dword(d,0x90,0xc0000000,NULL,&flush));
    pci_pt_irq_mask=2;assert(!pci_pt_take_irq(&vector,&dest));
    assert(vcfg_write_dword(d,0x90,0x80000000,NULL,&flush));
    assert(pci_pt_take_irq(&vector,&dest) && vector==0x62);
    struct pci_pt_dev *other=&pt.devs[1];
    *other=pci_pt_dev{};other->active=true;other->irq_base=8;other->irq_count=1;other->guest_msi_en=true;
    other->guest_msi_addr_lo=0xfee01000;other->guest_msi_data=0x70;
    pci_pt_irq_mask=(1u<<8)|2;
    assert(pci_pt_take_irq(&vector,&dest) && vector==0x62);
    assert(pci_pt_take_irq(&vector,&dest) && vector==0x70 && dest==1);
    other->active=false;
    put(0x80002004,1,4);assert(table[3]==1); /* invalid high MSI address */
    pba[0]=0x101;assert(get(0x80004000,8)==1);put(0x80004000,0,8);assert(pba[0]==0x101);
    put(0x80002080,0xabcdef,4);assert(table[32]==0xcccccccc); /* hidden vector never writable */
    put(0x80000004,0x1234,4);assert(ordinary[1]==0x1234);
    uint64_t value=1;assert(!pci_pt_access(0x800020ff,8,false,true,&value));
    assert(!pci_pt_access(0x8000200c,2,false,true,&value));
    assert(vcfg_write_dword(d,4,0,NULL,&flush) && unmaps==1);
    assert(!pci_pt_address(0x80002000,false));
    assert(vcfg_write_dword(d,4,6,NULL,&flush));
    pci_pt_bar_write(d->bars,0,0x80002000); /* overlap removes prior EPT mapping */
    assert(update_all_bars(NULL,&flush) && unmaps==2 && !(config[1]&4));
    /* OVMF's 32 GiB allocation now receives a native EPT mapping. */
    d->bars[0].wide=true;d->bars[0].flags=4;
    unsigned before_maps=maps;
    assert(vcfg_write_dword(d,0x10,0x00118004,NULL,&flush));
    d->bars[1].high=true;
    assert(vcfg_write_dword(d,0x14,8,NULL,&flush));
    assert(d->bars[0].guest==UINT64_C(0x800118000));
    assert(bar_valid(d,0) && !trapped_bar(d,0) && maps==before_maps+1);
    assert(pci_pt_address(UINT64_C(0x800118000),false));
    put(UINT64_C(0x800118004),0x5678,4);
    assert(ordinary[1]==0x5678 && get(UINT64_C(0x800118004),4)==0x5678);
    d->bars[0].wide=false;assert(!bar_valid(d,0));d->bars[0].wide=true;
    d->bars[0].guest=PCI_MMIO64_END-4096;assert(bar_valid(d,0));
    d->bars[0].guest=PCI_MMIO64_END;assert(!bar_valid(d,0));
    d->bars[0].guest=UINT64_C(0x100000000);assert(!bar_valid(d,0));
    /* NVMe table and PBA holes are based on physical table size, including hidden vectors. */
    d->bars[0].guest=UINT64_C(0x800118000);d->bars[0].size=0x4000;
    d->msix_table=0x2000;d->msix_pba=0x3000;d->phys_msix_count=16;
    d->bars[0].mapped=0;
    assert(!trapped_bar(d,0)&&update_bars(d,NULL,&flush));
    assert(captured_holes[0].offset==0x2000 && captured_holes[0].size==256);
    assert(captured_holes[1].offset==0x3000 && captured_holes[1].size==8);
    d->phys_msix_cap=0;d->bars[0].size=0x400000;
    pt.large_ept=false;assert(trapped_bar(d,0));
    pt.large_ept=true;assert(!trapped_bar(d,0));
    puts("PCI BAR/MSI-X: probing, 64-bit pairs, shadow table, masks/PBA, routing, decode and overlap PASS");
}
