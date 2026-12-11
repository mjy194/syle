#include "../../hv/pci_passthrough.h"
#include "../../hv/pci_discovery.h"
#include "../../hv/pci_pt_model.h"
#include "../../hv/pci_mmio_window.h"
#include <new>
#include "../hv/hvdev.hpp"
#include "../vmm/devmgr.hpp"
#include "../vm/devices/pci_pt_mapping.h"
#include "../../include/syle/host_dma.h"
#include "../../include/syle/host_memory.h"
#include "../../include/syle/host_block.h"
#include "../../include/syle/host_log.h"
#include "../../include/syle/host_interrupt.h"
#include <stddef.h>
extern "C" bool fwb_kvm_environment(void);
#define PCI_PT_MAX_DEVS 16u
#define PCI_PT_IRQS 48u
#define PCI_PT_HOST_VEC0 0x50u
#define PCI_PT_MSIX_MAX 8u
struct pci_pt_dev {
    bool active, is_xhci;
    uint16_t host_command;
    syle::hvdev::mmio_obs obs;
    unsigned slot, guest_dev, irq_base, irq_count;
    uint8_t bus, dev, fn, phys_msi_cap, phys_msix_cap;
    bool phys_msi_64bit, guest_msi_en;
    uint16_t guest_cmd, guest_msi_data, guest_msix_control;
    uint32_t guest_msi_addr_lo, guest_msi_addr_hi;
    uint8_t guest_int_line;
    struct pci_pt_bar bars[6];
    uint32_t msix_table, msix_pba;
    unsigned phys_msix_count;
    struct syle_pci_pt_msix_entry msix[PCI_PT_MSIX_MAX];
    uint64_t pending, delivered_irqs;
};
static struct {
    bool any_active;
    bool large_ept;
    uint32_t host_bsp_apic_id;
    unsigned irqs_used;
    struct pci_pt_dev devs[PCI_PT_MAX_DEVS];
} pt;
struct pt_hvdev_slot {
    alignas(syle::hvdev) unsigned char storage[sizeof(syle::hvdev)];
    bool constructed;

    syle::hvdev &get() noexcept {
        if (!constructed) {
            new (storage) syle::hvdev();
            constructed = true;
        }
        return *__builtin_launder(reinterpret_cast<syle::hvdev *>(storage));
    }
};
static constinit pt_hvdev_slot pt_hw[PCI_PT_MAX_DEVS]{};
extern "C" {
volatile uint64_t pci_pt_irq_mask;
volatile uint32_t pci_pt_irq_counts[PCI_PT_IRQS];
volatile uint32_t pci_pt_use_x2apic;
volatile uint32_t *pci_pt_lapic_eoi_va;
}
#define DEFINE_IRQ_STUB(N) \
__attribute__((naked)) static void pci_pt_irq_stub_##N(void) { \
    __asm__ volatile( \
        "push %%rax; push %%rcx; push %%rdx\n\t" \
        "lock btsq $" #N ", pci_pt_irq_mask(%%rip)\n\t" \
        "incl pci_pt_irq_counts+4*" #N "(%%rip)\n\t" \
        "cmpl $0, pci_pt_use_x2apic(%%rip); je 1f\n\t" \
        "movl $0x80b, %%ecx; xorl %%eax, %%eax; xorl %%edx, %%edx; wrmsr; jmp 2f\n\t" \
        "1: movq pci_pt_lapic_eoi_va(%%rip), %%rax; testq %%rax, %%rax; jz 2f\n\t" \
        "movl $0, (%%rax)\n\t" \
        "2: pop %%rdx; pop %%rcx; pop %%rax; iretq" ::: "memory"); \
}
DEFINE_IRQ_STUB(0)
DEFINE_IRQ_STUB(1)
DEFINE_IRQ_STUB(2)
DEFINE_IRQ_STUB(3)
DEFINE_IRQ_STUB(4)
DEFINE_IRQ_STUB(5)
DEFINE_IRQ_STUB(6)
DEFINE_IRQ_STUB(7)
DEFINE_IRQ_STUB(8)
DEFINE_IRQ_STUB(9)
DEFINE_IRQ_STUB(10)
DEFINE_IRQ_STUB(11)
DEFINE_IRQ_STUB(12)
DEFINE_IRQ_STUB(13)
DEFINE_IRQ_STUB(14)
DEFINE_IRQ_STUB(15)
DEFINE_IRQ_STUB(16)
DEFINE_IRQ_STUB(17)
DEFINE_IRQ_STUB(18)
DEFINE_IRQ_STUB(19)
DEFINE_IRQ_STUB(20)
DEFINE_IRQ_STUB(21)
DEFINE_IRQ_STUB(22)
DEFINE_IRQ_STUB(23)
DEFINE_IRQ_STUB(24)
DEFINE_IRQ_STUB(25)
DEFINE_IRQ_STUB(26)
DEFINE_IRQ_STUB(27)
DEFINE_IRQ_STUB(28)
DEFINE_IRQ_STUB(29)
DEFINE_IRQ_STUB(30)
DEFINE_IRQ_STUB(31)
DEFINE_IRQ_STUB(32)
DEFINE_IRQ_STUB(33)
DEFINE_IRQ_STUB(34)
DEFINE_IRQ_STUB(35)
DEFINE_IRQ_STUB(36)
DEFINE_IRQ_STUB(37)
DEFINE_IRQ_STUB(38)
DEFINE_IRQ_STUB(39)
DEFINE_IRQ_STUB(40)
DEFINE_IRQ_STUB(41)
DEFINE_IRQ_STUB(42)
DEFINE_IRQ_STUB(43)
DEFINE_IRQ_STUB(44)
DEFINE_IRQ_STUB(45)
DEFINE_IRQ_STUB(46)
DEFINE_IRQ_STUB(47)
static void (*const irq_stubs[PCI_PT_IRQS])(void) = {
pci_pt_irq_stub_0,
pci_pt_irq_stub_1,
pci_pt_irq_stub_2,
pci_pt_irq_stub_3,
pci_pt_irq_stub_4,
pci_pt_irq_stub_5,
pci_pt_irq_stub_6,
pci_pt_irq_stub_7,
pci_pt_irq_stub_8,
pci_pt_irq_stub_9,
pci_pt_irq_stub_10,
pci_pt_irq_stub_11,
pci_pt_irq_stub_12,
pci_pt_irq_stub_13,
pci_pt_irq_stub_14,
pci_pt_irq_stub_15,
pci_pt_irq_stub_16,
pci_pt_irq_stub_17,
pci_pt_irq_stub_18,
pci_pt_irq_stub_19,
pci_pt_irq_stub_20,
pci_pt_irq_stub_21,
pci_pt_irq_stub_22,
pci_pt_irq_stub_23,
pci_pt_irq_stub_24,
pci_pt_irq_stub_25,
pci_pt_irq_stub_26,
pci_pt_irq_stub_27,
pci_pt_irq_stub_28,
pci_pt_irq_stub_29,
pci_pt_irq_stub_30,
pci_pt_irq_stub_31,
pci_pt_irq_stub_32,
pci_pt_irq_stub_33,
pci_pt_irq_stub_34,
pci_pt_irq_stub_35,
pci_pt_irq_stub_36,
pci_pt_irq_stub_37,
pci_pt_irq_stub_38,
pci_pt_irq_stub_39,
pci_pt_irq_stub_40,
pci_pt_irq_stub_41,
pci_pt_irq_stub_42,
pci_pt_irq_stub_43,
pci_pt_irq_stub_44,
pci_pt_irq_stub_45,
pci_pt_irq_stub_46,
pci_pt_irq_stub_47
};
static inline uint32_t pci_addr(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) {
    return 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) |
           ((uint32_t)fn << 8) | (off & 0xfcu);
}

#ifndef PCI_PT_TEST
static uint32_t pci_r32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) {
    uint32_t v;
    __asm__ volatile("outl %0, %1" : : "a"(pci_addr(bus, dev, fn, off)), "Nd"((uint16_t)0xcf8));
    __asm__ volatile("inl %1, %0" : "=a"(v) : "Nd"((uint16_t)0xcfc));
    return v;
}

static void pci_w32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t v) {
    __asm__ volatile("outl %0, %1" : : "a"(pci_addr(bus, dev, fn, off)), "Nd"((uint16_t)0xcf8));
    __asm__ volatile("outl %0, %1" : : "a"(v), "Nd"((uint16_t)0xcfc));
}

#endif
static uint16_t pci_r16(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) {
    uint32_t v = pci_r32(bus, dev, fn, off & 0xfcu);
    return (uint16_t)(v >> ((off & 2u) * 8u));
}

#ifndef PCI_PT_TEST
static void pci_w16(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint16_t val) {
    __asm__ volatile("outl %0, %1" : : "a"(pci_addr(bus, dev, fn, off)), "Nd"((uint16_t)0xcf8));
    __asm__ volatile("outw %0, %1" : : "a"(val), "Nd"((uint16_t)(0xcfc + (off & 2u))));
}

#endif
static uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

static uint32_t cfg_read32(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) noexcept {
    (void)ctx;
    return pci_r32(bus, dev, fn, off);
}
static void cfg_write32(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t value) noexcept {
    (void)ctx;
    pci_w32(bus, dev, fn, off, value);
}
static void cfg_write16(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint16_t value) noexcept {
    (void)ctx;
    pci_w16(bus, dev, fn, off, value);
}
static const syle::pci_cfg_ops hv_cfg_ops = {nullptr, cfg_read32, cfg_write32, cfg_write16};
static struct {
    uint64_t acpi_rsdp;
    const struct host_dma_device *bdfs;
    unsigned count;
    const struct host_dma_range *ranges;
    unsigned range_count;
    struct {
        uint64_t gpa;
        uint64_t size;
    } bound_ranges[2];
    unsigned bound_range_count;
    bool enabled;
    unsigned bound_count;
} pt_iommu;
static bool pt_iommu_has_bdf(const decltype(pt_iommu) &c, uint16_t bdf) noexcept {
    if (!c.bdfs || !c.count)
        return false;
    for (unsigned i = 0; i < c.count; ++i) {
        const uint16_t packed = static_cast<uint16_t>(
            (static_cast<uint16_t>(c.bdfs[i].bus) << 8) |
            (static_cast<uint16_t>(c.bdfs[i].dev) << 3) | c.bdfs[i].fn);
        if (packed == bdf)
            return true;
    }
    return false;
}
static bool pt_iommu_map_dma(void *ctx, uint16_t bdf, uint64_t gpa, uint64_t hpa, uint64_t size, unsigned perms) noexcept {
    auto *c = static_cast<decltype(&pt_iommu)>(ctx);
    if (!c || !size || (gpa & 0xfffu) || (hpa & 0xfffu) || (size & 0xfffu) || !perms)
        return false;
    if (c->bdfs && !pt_iommu_has_bdf(*c, bdf))
        return false;
    if (!c->enabled) {
        if (!c->bdfs || !c->ranges || !c->count || !c->range_count)
            return false;
        if (!host_dma_enable(c->acpi_rsdp, c->bdfs, c->count, c->ranges, c->range_count))
            return false;
        c->enabled = true;
    }
    ++c->bound_count;
    return true;
}
static bool pt_iommu_unmap_dma(void *ctx, uint16_t, uint64_t gpa, uint64_t size) noexcept {
    auto *c = static_cast<decltype(&pt_iommu)>(ctx);
    if (!c || !size || (gpa & 0xfffu) || (size & 0xfffu))
        return false;
    if (c->bound_count > 0)
        --c->bound_count;
    if (c->bound_count == 0 && c->enabled) {
        if (!host_dma_disable()) {
            c->bound_count = 1;
            return false;
        }
        c->enabled = false;
    }
    return true;
}
static bool pt_iommu_flush_iotlb(void *, uint16_t bdf) noexcept {
    return host_dma_flush_iotlb(bdf);
}
static syle::hvdev &hvdev_for(struct pci_pt_dev *d) noexcept {
    syle::hvdev &hw = pt_hw[d->slot < PCI_PT_MAX_DEVS ? d->slot : 0u].get();
    const syle::pci_bdf bdf{0u, d->bus, d->dev, d->fn};
    if (!hw.attached() || hw.bdf().packed() != bdf.packed() || hw.msi_cap() != d->phys_msi_cap || hw.msix_cap() != d->phys_msix_cap)
        (void)hw.attach(bdf, hv_cfg_ops, d->phys_msi_cap, d->phys_msix_cap);
    return hw;
}

static syle_pci_pt_irq_state irq_state_of(pci_pt_dev *d) {
    syle_pci_pt_irq_state s{};
    s.has_msi = d->phys_msi_cap != 0;
    s.has_msix = d->phys_msix_cap != 0;
    s.guest_msi_en = d->guest_msi_en;
    s.guest_msi_data = d->guest_msi_data;
    s.guest_msix_control = d->guest_msix_control;
    s.guest_msi_addr_lo = d->guest_msi_addr_lo;
    s.guest_msi_addr_hi = d->guest_msi_addr_hi;
    s.msix_table = d->msix_table;
    s.msix_pba = d->msix_pba;
    s.phys_msix_count = d->phys_msix_count;
    s.irq_count = d->irq_count;
    s.pending = d->pending;
    s.msix = d->msix;
    return s;
}
static void irq_state_store(struct pci_pt_dev *d, const struct syle_pci_pt_irq_state *s) {
    d->guest_msi_en = s->guest_msi_en;
    d->guest_msi_data = s->guest_msi_data;
    d->guest_msix_control = s->guest_msix_control;
    d->guest_msi_addr_lo = s->guest_msi_addr_lo;
    d->guest_msi_addr_hi = s->guest_msi_addr_hi;
    d->pending = s->pending;
}
static volatile uint32_t *msix_table(struct pci_pt_dev *d) {
    return (volatile uint32_t *)(d->bars[d->msix_table & 7].va + (d->msix_table & ~7u));
}
static void mask_interrupts(struct pci_pt_dev *d) {
    hvdev_for(d).mask_interrupts();
}
static void sync_interrupts(struct pci_pt_dev *d) {
    const struct syle_pci_pt_irq_state s = irq_state_of(d);
    hvdev_for(d).sync_interrupts(d->phys_msi_64bit, d->phys_msix_count,
                                 d->phys_msix_cap ? msix_table(d) : nullptr,
                                 pt.host_bsp_apic_id, PCI_PT_HOST_VEC0 + d->irq_base,
                                 d->irq_count, syle_pci_pt_msix_unmasked_mask(&s),
                                 d->guest_msix_control, syle_pci_pt_msi_active(&s));
}
static bool existing_bar_overlap_cb(void *ctx, bool io, uint64_t host, uint64_t size) noexcept {
    (void)ctx;
    for (unsigned n = 0; n < PCI_PT_MAX_DEVS; n++) if (pt.devs[n].active) {
        for (unsigned j = 0; j < 6; j++) {
            const struct pci_pt_bar *o = &pt.devs[n].bars[j];
            if (o->size && !o->high && o->io == io &&
                o->host < host + size && host < o->host + o->size)
                return true;
        }
    }
    return false;
}
static bool probe_bars(struct pci_pt_dev *d) {
    syle::hvdev::probed_bar probed[6]{};
    if (hvdev_for(d).probe_bars(probed, existing_bar_overlap_cb, nullptr) != syle::hv_status::ok)
        return false;
    for (unsigned i = 0; i < 6; i++) {
        d->bars[i] = pci_pt_bar{};
        d->bars[i].host = probed[i].host;
        d->bars[i].size = probed[i].size;
        d->bars[i].flags = probed[i].flags;
        d->bars[i].io = probed[i].io;
        d->bars[i].wide = probed[i].wide;
        d->bars[i].high = probed[i].high;
        if (d->bars[i].size && !d->bars[i].high && !d->bars[i].io) {
            d->bars[i].va = static_cast<volatile uint8_t *>(paging_map_mmio(d->bars[i].host, d->bars[i].size));
            if (!d->bars[i].va)
                return false;
        }
    }
    return true;
}
static bool validate_msix(struct pci_pt_dev *d) {
    const uint8_t cap = d->phys_msix_cap;
    const uint16_t ctrl = pci_r16(d->bus, d->dev, d->fn, cap + 2u);
    const uint32_t table = pci_r32(d->bus, d->dev, d->fn, cap + 4u);
    const uint32_t pba = pci_r32(d->bus, d->dev, d->fn, cap + 8u);
    uint64_t sizes[6];
    bool has_va[6];
    for (unsigned i = 0; i < 6; ++i) {
        sizes[i] = d->bars[i].size;
        has_va[i] = d->bars[i].va != NULL;
    }
    syle::hvdev::msix_layout result{};
    const unsigned remaining = pt.irqs_used < PCI_PT_IRQS ? PCI_PT_IRQS - pt.irqs_used : 0;
    if (!syle::hvdev::validate_msix(ctrl, table, pba, sizes, has_va, PCI_PT_MSIX_MAX, remaining, result))
        return false;
    d->phys_msix_count = result.phys_count;
    d->msix_table = result.table_reg;
    d->msix_pba = result.pba_reg;
    d->irq_count = result.irq_count;
    return true;
}
static void prepare_msix(struct pci_pt_dev *d) {
    syle::hvdev::prepare_msix(msix_table(d), d->phys_msix_count);
    for (unsigned i=0;i<d->irq_count;i++) d->msix[i].control=1;
}
/* A failed reset cannot be rolled back by restoring PCI config registers.
 * Retain its identity across slot reuse and later initialization attempts. */
static uint16_t reset_failed_bdfs[SYLE_PCI_MAX_DEVICES];
static unsigned reset_failed_count;
static bool probe_one_device(unsigned slot, unsigned guest_dev,
                             uint8_t bus,uint8_t dev,uint8_t fn,bool is_xhci) {
    uint16_t bdf=((unsigned)bus<<8)|(dev<<3)|fn;
    for(unsigned i=0;i<reset_failed_count;i++)
        if(reset_failed_bdfs[i]==bdf)return false;
    if(reset_failed_count==SYLE_PCI_MAX_DEVICES)return false;
    struct pci_pt_dev *d=&pt.devs[slot];
    *d=pci_pt_dev{};
    d->slot=slot;d->guest_dev=guest_dev;d->bus=bus;d->dev=dev;d->fn=fn;
    d->is_xhci=is_xhci;d->irq_base=pt.irqs_used;d->irq_count=1;
    d->obs.is_nvme=syle::devmgr::is_nvme(pci_r32(bus,dev,fn,8)>>8);
    syle::hvdev &hw = pt_hw[slot].get();
    if (hw.attach({0u, bus, dev, fn}, hv_cfg_ops) != syle::hv_status::ok)
        return false;
    d->phys_msi_cap = hw.msi_cap();
    d->phys_msix_cap = hw.msix_cap();
    if ((!d->phys_msi_cap && !d->phys_msix_cap) || pt.irqs_used==PCI_PT_IRQS ||
        d->phys_msi_cap>0xe8 || d->phys_msix_cap>0xf4) return false;
    if(d->phys_msi_cap) d->phys_msi_64bit=!!(pci_r16(bus,dev,fn,d->phys_msi_cap+2)&0x80);
    syle::hvdev::saved_cfg saved{};
    hw.save_cfg(saved);
    hw.wake_to_d0();
    mask_interrupts(d);
    pci_w16(bus,dev,fn,4,(saved.command|0x400u)&~7u);
    if (!probe_bars(d) || (d->phys_msix_cap && !validate_msix(d))) goto restore;
    /* Host access to MSI-X and trapped MMIO remains decoded; guest decode
     * and bus mastering are separate virtual command-register decisions. */
    pci_w16(bus,dev,fn,4,0x402);
    if (is_xhci) {
        if(!d->bars[0].va || d->bars[0].size<0x20u)goto restore;
        if(!syle::hvdev::xhci_clean_reset(d->bars[0].va,d->bars[0].size)){
            mask_interrupts(d);
            pci_w16(bus,dev,fn,4,0x400);
            reset_failed_bdfs[reset_failed_count++]=bdf;
            log_text("PCI_PT.RESET_FAILED quarantined_bdf=");log_hex(bdf);log_text("\n");
            return false;
        }
    }
    if (d->phys_msix_cap) prepare_msix(d);
    d->active=true;
    pt.irqs_used+=d->irq_count;
    sync_interrupts(d);
    log_text("PCI_PT.DEV slot=");log_hex(slot);
    log_text(" guest_dev=");log_hex(guest_dev);
    log_text(" vectors=");log_hex(d->irq_count);log_text("\n");
    return true;
restore:
    hw.restore_cfg(saved);
    return false;
}
static struct syle_pci_inventory host_pci_inventory;

struct discovery_context {
    uint64_t acpi_rsdp;
    struct firmware_memory *mem;
    struct host_dma_device bdfs[PCI_PT_MAX_DEVS];
    unsigned count;
    bool has_boot_controller;
    struct host_block_controller boot_controller;
};

struct discover_pass_ctx {
    const struct syle_pci_inventory *inventory;
    struct discovery_context *discovery;
    void (*visit)(const struct syle_pci_device *, bool, void *);
};

static void discover_pass_visit(unsigned index, bool host_boot, void *opaque) {
    auto *p = static_cast<discover_pass_ctx *>(opaque);
    p->visit(&p->inventory->devices[index], host_boot, p->discovery);
}

static void discover_device(const struct syle_pci_device *v, bool host_boot, void *opaque) {
    auto *c = static_cast<discovery_context *>(opaque);
    const uint8_t bus = v->bdf >> 8, dev = (v->bdf >> 3) & 31u, fn = v->bdf & 7u;
    const uint32_t cls = v->class_revision >> 8;
    const syle::devmgr::pci_candidate candidate = {
        .bus = bus, .dev = dev, .fn = fn,
        .header_type = v->header_type, .class_code = cls,
        .is_host_boot_controller = host_boot, .has_msi_or_msix = v->msi || v->msix,
        .dma_supported = true, /* Check support only after pure admission, before probing. */
    };
    syle::devmgr::pci_owner owner = syle::devmgr::classify_device(candidate, c->count, PCI_PT_MAX_DEVS,
                                                                  pt.irqs_used, PCI_PT_IRQS);
    if (owner == syle::devmgr::pci_owner::guest && !host_dma_device_supported(c->acpi_rsdp, bus, dev, fn))
        owner = syle::devmgr::pci_owner::no_dma;
    const char *reason = syle::devmgr::owner_reason(owner);
    if (owner == syle::devmgr::pci_owner::guest) {
        const unsigned n = c->count;
        if (probe_one_device(n, syle::devmgr::guest_slot(n), bus, dev, fn, syle::devmgr::is_xhci(cls))) {
            c->bdfs[c->count++] = host_dma_device{bus, dev, fn};
        } else {
            reason = "backend-probe-failed";
        }
    }
    log_text("PCI_PT.POLICY bdf="); log_hex(v->bdf);
    log_text(" class="); log_hex(cls);
    log_text(" owner="); log_text(reason); log_text("\n");
}

static void discover_inventory(const struct syle_pci_inventory *inventory, struct discovery_context *c,
                               void (*visit)(const struct syle_pci_device *, bool, void *)) {
    syle::devmgr::pci_inv_entry entries[SYLE_PCI_MAX_DEVICES];
    const unsigned count = inventory->count < SYLE_PCI_MAX_DEVICES ? inventory->count : SYLE_PCI_MAX_DEVICES;
    for (unsigned i = 0; i < count; ++i) {
        entries[i] = syle::devmgr::pci_inv_entry{
            inventory->devices[i].bdf,
            inventory->devices[i].class_revision,
            inventory->devices[i].flags,
        };
    }
    struct discover_pass_ctx ctx = {inventory, c, visit};
    syle::devmgr::run_discovery_passes(entries, count, SYLE_PCI_BAD_CAPS | SYLE_PCI_AMBIGUOUS_PARENT,
                                     c->has_boot_controller, c->boot_controller.bus,
                                     c->boot_controller.device, c->boot_controller.function,
                                     discover_pass_visit, &ctx);
}

bool pci_pt_init(uint64_t acpi_rsdp, struct firmware_memory *mem, uint32_t host_bsp_apic_id) {
    if (pt.any_active || host_dma_active() || fwb_kvm_environment() || !acpi_rsdp || !mem || !mem->prepared || mem->quarantined) return false;
    pt.large_ept=!!(rdmsr(0x48c)&(UINT64_C(1)<<16));

    /* Physical MSI currently uses the 8-bit destination format. */
    if (host_bsp_apic_id >= 255u) return false;
    pt.host_bsp_apic_id = host_bsp_apic_id;
    pt.any_active = false;
    pt.irqs_used = 0;
    for (unsigned i = 0; i < PCI_PT_MAX_DEVS; i++) pt.devs[i] = pci_pt_dev{};

    discovery_context discovery{};
    discovery.acpi_rsdp = acpi_rsdp;
    discovery.mem = mem;
    discovery.has_boot_controller = host_block_boot_controller(&discovery.boot_controller);
    /* Complete the read-only snapshot before any reset/BAR probing. */
    pci_inventory_build(pci_r32, &host_pci_inventory);
    log_text("PCI.SCAN count="); log_hex(host_pci_inventory.count);
    log_text(" total="); log_hex(host_pci_inventory.total); log_text("\n");
    for (unsigned i = 0; i < host_pci_inventory.count; i++) {
        const struct syle_pci_device *v = &host_pci_inventory.devices[i];
        log_text("PCI.DEVICE bdf="); log_hex(v->bdf);
        log_text(" id="); log_hex(v->id);
        log_text(" class_revision="); log_hex(v->class_revision);
        log_text(" parent="); log_hex((v->flags & SYLE_PCI_PARENT_VALID) ? v->parent_bdf : 0xffffu);
        log_text(" caps_flags="); log_hex(v->flags);
        log_text(" msi="); log_hex(v->msi);
        log_text(" msix="); log_hex(v->msix); log_text("\n");
    }
    if (host_pci_inventory.flags & SYLE_PCI_TRUNCATED) {
        log_text("PCI_PT.SKIP incomplete PCI inventory\n");
        return false;
    }
    discover_inventory(&host_pci_inventory, &discovery, discover_device);
    unsigned count = discovery.count;

    if (!count) {
        log_text("PCI_PT.SKIP no eligible host PCIe devices\n");
        return false;
    }

    const struct host_dma_range ranges[] = {
        {0, mem->ram, FWM_RAM_SIZE / 4096u},
#if FWM_HIGH_GIB
        {FWL_TOP, mem->ram + FWM_RAM_SIZE / 4096u, FWM_HIGH_BYTES / 4096u},
#endif
    };
    pt.any_active = true; /* Retain partial setup until teardown succeeds. */
    static_assert(sizeof ranges / sizeof ranges[0] <= sizeof pt_iommu.bound_ranges / sizeof pt_iommu.bound_ranges[0],
                  "pt_iommu.bound_ranges capacity exceeded");
    const unsigned range_count = static_cast<unsigned>(sizeof ranges / sizeof ranges[0]);
    pt_iommu.acpi_rsdp = acpi_rsdp;
    pt_iommu.bdfs = discovery.bdfs;
    pt_iommu.count = count;
    pt_iommu.ranges = ranges;
    pt_iommu.range_count = range_count;
    pt_iommu.bound_range_count = range_count;
    for (unsigned r = 0; r < range_count; ++r) {
        pt_iommu.bound_ranges[r].gpa = ranges[r].iova;
        pt_iommu.bound_ranges[r].size = ranges[r].page_count * UINT64_C(4096);
    }
    pt_iommu.enabled = false;
    pt_iommu.bound_count = 0;
    const syle::iommu_ops iommu_ops{&pt_iommu, pt_iommu_map_dma, pt_iommu_unmap_dma, pt_iommu_flush_iotlb};
    for (unsigned i = 0; i < PCI_PT_MAX_DEVS; i++) {
        struct pci_pt_dev *d = &pt.devs[i];
        if (!d->active)
            continue;
        for (unsigned r = 0; r < range_count; ++r) {
            if (hvdev_for(d).bind_iommu(iommu_ops, ranges[r].iova, ranges[r].pages[0],
                                        ranges[r].page_count * UINT64_C(4096), 3u) != syle::hv_status::ok) {
                pt_iommu.bdfs = nullptr;
                pt_iommu.ranges = nullptr;
                pt_iommu.count = 0;
                pt_iommu.range_count = 0;
                log_text("PCI_PT.SKIP VT-d init failed\n");
                (void)pci_pt_shutdown();
                return false;
            }
        }
    }
    pt_iommu.bdfs = nullptr;
    pt_iommu.ranges = nullptr;
    pt_iommu.count = 0;
    pt_iommu.range_count = 0;

    uint64_t apic_base=rdmsr(0x1b);
    pci_pt_use_x2apic=!!(apic_base & (1u<<10));
    if (!pci_pt_use_x2apic) {
        auto *va=static_cast<volatile uint8_t *>(paging_map_mmio(apic_base & ~UINT64_C(0xfff),4096));
        if (!va) { pci_pt_shutdown(); return false; }
        pci_pt_lapic_eoi_va=(volatile uint32_t *)(va+0xb0);
    }
    pci_pt_irq_mask=0;
    for(unsigned i=0;i<PCI_PT_IRQS;i++) {
        pci_pt_irq_counts[i]=0;
        exceptions_set_irq(PCI_PT_HOST_VEC0+i,irq_stubs[i]);
    }
    pt.any_active=true;
    log_text("PCI_PT.READY count=");log_hex(count);
    log_text(" vectors=");log_hex(pt.irqs_used);log_text("\n");
    return true;
}
bool pci_pt_active(void) { return pt.any_active; }
bool pci_pt_has_nvme(void) {
    if (!pt.any_active)
        return false;
    for (unsigned i = 0; i < PCI_PT_MAX_DEVS; ++i) {
        if (pt.devs[i].active && pt.devs[i].obs.is_nvme)
            return true;
    }
    return false;
}
static struct pci_pt_dev *find_by_guest_dev(unsigned guest_dev) {
    for(unsigned i=0;i<PCI_PT_MAX_DEVS;i++)
        if(pt.devs[i].active && pt.devs[i].guest_dev==guest_dev) return &pt.devs[i];
    return NULL;
}
static syle_pci_pt_bar_view bar_view(const pci_pt_bar *b) {
    return syle_pci_pt_bar_view{b->host,b->size,b->guest,b->io,b->wide,b->high};
}
static bool bar_mmio64_cb(uint64_t base,uint64_t size) {
    return pci_mmio64_range(base,size);
}
static bool bar_valid(const struct pci_pt_dev *d,unsigned index) {
    const struct pci_pt_bar *b=&d->bars[index];
    const struct syle_pci_pt_bar_view candidate=bar_view(b);
    if(!syle_pci_pt_bar_range_valid(&candidate,bar_mmio64_cb)) return false;
    for(unsigned i=0;i<PCI_PT_MAX_DEVS;i++) {
        const struct pci_pt_dev *other=&pt.devs[i];
        if(!other->active) continue;
        for(unsigned j=0;j<6;j++) {
            if(&other->bars[j]==b) continue;
            const struct syle_pci_pt_bar_view existing=bar_view(&other->bars[j]);
            if(syle_pci_pt_bars_overlap(&candidate,&existing)) return false;
        }
    }
    return true;
}
static bool trapped_bar(const struct pci_pt_dev *d,unsigned i) {
    const struct syle_pci_pt_bar_view bar=bar_view(&d->bars[i]);
    return syle_pci_pt_bar_trapped(&bar,i,d->phys_msix_cap!=0,d->msix_table,d->msix_pba,pt.large_ept);
}
static bool update_bars(struct pci_pt_dev *d,struct firmware_memory *mem,bool *flush) {
    for(unsigned i=0;i<6;i++) {
        struct pci_pt_bar *b=&d->bars[i];
        if(!b->size || b->high || b->io) continue;
        uint64_t target=(d->guest_cmd&2) && bar_valid(d,i) && !trapped_bar(d,i) ? b->guest : 0;
        if(target==b->mapped) continue;
        if(b->mapped) {
            if(!fwm_unmap_mmio_bar(mem,d->slot*6+i)) return false;
            b->mapped=0;
            if(flush) *flush=true;
        }
        if(target) {
            struct syle_pci_pt_mmio_hole layout[2];
            syle_pci_pt_msix_holes(i,d->phys_msix_cap!=0,d->msix_table,d->msix_pba,d->phys_msix_count,layout);
            const struct fwm_mmio_hole holes[2]={{layout[0].offset,layout[0].size},
                                               {layout[1].offset,layout[1].size}};
            bool ok=b->size>0x200000?
                fwm_map_mmio_bar_large(mem,d->slot*6+i,target,b->host,b->size,false):
                fwm_map_mmio_bar_filtered(mem,d->slot*6+i,target,b->host,b->size,holes);
            if(!ok)return false;
            b->mapped=target;
            if(flush) *flush=true;
            log_text("PCI_PT.NATIVE bdf=");log_hex((d->bus<<8)|(d->dev<<3)|d->fn);
            log_text(" bar=");log_hex(i);log_text(" gpa=");log_hex(target);
            log_text(" size=");log_hex(b->size);
            for(unsigned j=0;j<2;j++)if(holes[j].size){
                log_text(" trap_offset=");log_hex(holes[j].offset&~UINT64_C(4095));
                log_text(" trap_end=");log_hex((holes[j].offset+holes[j].size+4095)&~UINT64_C(4095));
            }
        }
    }
    return true;
}
static void sync_command(struct pci_pt_dev *d) {
    bool ready=true;
    for(unsigned i=0;i<6;i++)
        if(d->bars[i].size && !d->bars[i].high && !bar_valid(d,i)) ready=false;
    uint16_t command=syle_pci_pt_host_command(d->guest_cmd,ready);
    pci_w16(d->bus,d->dev,d->fn,4,command);
    d->host_command=command;
}
static bool update_all_bars(struct firmware_memory *mem,bool *flush) {
    for(unsigned i=0;i<PCI_PT_MAX_DEVS;i++) if(pt.devs[i].active) {
        if(!update_bars(&pt.devs[i],mem,flush)) return false;
        sync_command(&pt.devs[i]);
    }
    return true;
}
static uint32_t vcfg_phys_read_cb(void *ctx, unsigned reg) {
    const auto *d = static_cast<const pci_pt_dev *>(ctx);
    return pci_r32(d->bus, d->dev, d->fn, static_cast<uint8_t>(reg));
}
static uint32_t vcfg_bar_read_cb(void *ctx, unsigned index) {
    const auto *d = static_cast<const pci_pt_dev *>(ctx);
    return pci_pt_bar_read(d->bars, index);
}
static uint32_t vcfg_read_dword(struct pci_pt_dev *d, unsigned reg) {
    const struct syle_pci_pt_vcfg_view view = {
        .guest_cmd = d->guest_cmd,
        .guest_int_line = d->guest_int_line,
        .has_msi = d->phys_msi_cap != 0,
        .has_msix = d->phys_msix_cap != 0,
        .guest_msi_en = d->guest_msi_en,
        .guest_msi_addr_lo = d->guest_msi_addr_lo,
        .guest_msi_addr_hi = d->guest_msi_addr_hi,
        .guest_msi_data = d->guest_msi_data,
        .irq_count = d->irq_count,
        .guest_msix_control = d->guest_msix_control,
        .msix_table = d->msix_table,
        .msix_pba = d->msix_pba,
    };
    return syle_pci_pt_vcfg_read_dword(&view, reg, d, vcfg_phys_read_cb, vcfg_bar_read_cb);
}
static bool vcfg_write_dword(struct pci_pt_dev *d,unsigned reg,uint32_t val,
                             struct firmware_memory *mem,bool *flush) {
    if(reg==4) {
        d->guest_cmd=val&0x407;
        if(!update_all_bars(mem,flush)) return false;
    } else if(reg>=0x10 && reg<=0x24) {
        unsigned index=(reg-0x10)/4;
        pci_pt_bar_write(d->bars,index,val);
        if(d->bars[index].high && index) --index;
        const struct pci_pt_bar *b=&d->bars[index];
        if(val!=UINT32_MAX && b->size) {
            log_text("PCI_PT.BAR bdf=");log_hex((d->bus<<8)|(d->dev<<3)|d->fn);
            log_text(" index=");log_hex(index);log_text(" guest=");log_hex(b->guest);
            log_text(" size=");log_hex(b->size);log_text(" valid=");log_hex(bar_valid(d,index));
            log_text(" trapped=");log_hex(trapped_bar(d,index));log_text("\n");
        }
        if(!update_all_bars(mem,flush)) return false;
    } else if(reg==0x3c) d->guest_int_line=val;
    else {
        struct syle_pci_pt_irq_state s = irq_state_of(d);
        bool clear_host_pending = false;
        if (syle_pci_pt_vcfg_write_irq(&s, reg, val, &clear_host_pending)) {
            irq_state_store(d, &s);
            if (clear_host_pending) {
                __atomic_fetch_and(&pci_pt_irq_mask,
                                   ~(((UINT64_C(1) << d->irq_count) - 1u) << d->irq_base),
                                   __ATOMIC_ACQ_REL);
            }
            sync_interrupts(d);
        }
    }
    return true;
}
static unsigned pci_pt_lock;
static void lock_pt(void) {
    while(__atomic_exchange_n(&pci_pt_lock,1,__ATOMIC_ACQUIRE)) __asm__ volatile("pause");
}
static void unlock_pt(void) { __atomic_store_n(&pci_pt_lock,0,__ATOMIC_RELEASE); }
bool pci_pt_config(unsigned guest_dev,uint64_t *rax,unsigned off,unsigned width,bool write,
                   struct firmware_memory *mem,bool *need_invept) {
    if(need_invept) *need_invept=false;
    if (!rax || !syle_pci_pt_cfg_access_valid(off, width))
        return false;
    lock_pt();
    struct pci_pt_dev *d=find_by_guest_dev(guest_dev);
    unsigned reg=off&~3u;
    uint32_t current=d?vcfg_read_dword(d,reg):UINT32_MAX;
    bool ok=true;
    if(!write) {
        syle_pci_pt_cfg_apply_read(current, off, width, rax);
    } else if(d) {
        uint32_t merged = syle_pci_pt_cfg_merge_write(current, off, width, *rax);
        ok=vcfg_write_dword(d,reg,merged,mem,need_invept);
    }
    unlock_pt();
    return ok;
}
static struct pci_pt_bar *find_bar(uint64_t address,bool io,struct pci_pt_dev **device,unsigned *index) {
    if(!pt.any_active) return NULL;
    for(unsigned i=0;i<PCI_PT_MAX_DEVS;i++) {
        struct pci_pt_dev *d=&pt.devs[i];
        if(!d->active || !(d->guest_cmd&(io?1:2))) continue;
        for(unsigned j=0;j<6;j++) {
            struct pci_pt_bar *b=&d->bars[j];
            if(!b->size || b->high || b->io!=io || !bar_valid(d,j)) continue;
            if(pci_pt_range(address,1,b->guest,b->size)) {
                *device=d;*index=j;return b;
            }
        }
    }
    return NULL;
}
bool pci_pt_address(uint64_t address,bool io) {
    struct pci_pt_dev *d;unsigned index;
    lock_pt();bool found=find_bar(address,io,&d,&index)!=NULL;unlock_pt();return found;
}
static uint64_t mmio_read(volatile uint8_t *p,unsigned width) {
    if(width==1) return *p;
    if(width==2) return *(volatile uint16_t *)p;
    if(width==4) return *(volatile uint32_t *)p;
    return *(volatile uint64_t *)p;
}
static void mmio_write(volatile uint8_t *p,unsigned width,uint64_t value) {
    if(width==1) *p=value;
    else if(width==2) *(volatile uint16_t *)p=value;
    else if(width==4) *(volatile uint32_t *)p=value;
    else *(volatile uint64_t *)p=value;
}
static uint64_t read_hw_pba_cb(void *ctx, unsigned bar, uint64_t pba_offset) {
    auto *d = static_cast<pci_pt_dev *>(ctx);
    return mmio_read(d->bars[bar].va + pba_offset, 8);
}
static bool msix_access(struct pci_pt_dev *d,unsigned bar,uint64_t offset,unsigned width,
                        bool write,uint64_t *value,bool *handled) {
    struct syle_pci_pt_irq_state s = irq_state_of(d);
    const uint64_t host_bits = __atomic_load_n(&pci_pt_irq_mask, __ATOMIC_ACQUIRE) >> d->irq_base;
    bool sync_needed = false;
    const bool ok = syle_pci_pt_msix_mmio_access(&s, bar, offset, width, write, value,
                                                  d, read_hw_pba_cb, host_bits, handled, &sync_needed);
    if (sync_needed)
        sync_interrupts(d);
    return ok;
}
bool pci_pt_access(uint64_t address,unsigned width,bool io,bool write,uint64_t *value) {
    if(!value || (width!=1 && width!=2 && width!=4 && width!=8) ||
       (address&(width-1)) || (io && width==8)) return false;
    lock_pt();
    struct pci_pt_dev *d;unsigned index;
    struct pci_pt_bar *b=find_bar(address,io,&d,&index);
    bool ok=false;
    if(b && pci_pt_range(address,width,b->guest,b->size)) {
        uint64_t offset=address-b->guest;
        if(io) {
            uint16_t port=static_cast<uint16_t>(b->host+offset);
            if(write) {
                if(width==1) __asm__ volatile("outb %0,%1"::"a"((uint8_t)*value),"Nd"(port));
                else if(width==2) __asm__ volatile("outw %0,%1"::"a"((uint16_t)*value),"Nd"(port));
                else __asm__ volatile("outl %0,%1"::"a"((uint32_t)*value),"Nd"(port));
            } else {
                if(width==1) {uint8_t v;__asm__ volatile("inb %1,%0":"=a"(v):"Nd"(port));*value=v;}
                else if(width==2) {uint16_t v;__asm__ volatile("inw %1,%0":"=a"(v):"Nd"(port));*value=v;}
                else {uint32_t v;__asm__ volatile("inl %1,%0":"=a"(v):"Nd"(port));*value=v;}
            }
            ok=true;
        } else {
            bool handled;
            ok=msix_access(d,index,offset,width,write,value,&handled);
            if(ok && !handled) {
                if(write) mmio_write(b->va+offset,width,*value);
                else *value=mmio_read(b->va+offset,width);
            }
            if(ok)syle::hvdev::observe_mmio(d->obs,index,offset,width,write,*value);
        }
    }
    unlock_pt();return ok;
}
bool pci_pt_take_irq(uint8_t *guest_vec,uint8_t *guest_dest) {
    if(!pt.any_active) return false;
    lock_pt();
    for(unsigned i=0;i<PCI_PT_MAX_DEVS;i++) {
        struct pci_pt_dev *d=&pt.devs[i];
        if(!d->active) continue;
        uint64_t bits=((UINT64_C(1)<<d->irq_count)-1)<<d->irq_base;
        uint64_t pending=__atomic_fetch_and(&pci_pt_irq_mask,~bits,__ATOMIC_ACQ_REL);
        struct syle_pci_pt_irq_state s = irq_state_of(d);
        const bool took = syle_pci_pt_take_pending_irq(&s, (pending & bits) >> d->irq_base,
                                                       guest_vec, guest_dest);
        irq_state_store(d, &s);
        if (took) {
            d->delivered_irqs++;
            unlock_pt();return true;
        }
    }
    unlock_pt();return false;
}
void pci_pt_log_status(void) {
    for (unsigned i = 0; i < PCI_PT_MAX_DEVS; i++) if (pt.devs[i].active) {
        struct pci_pt_dev *d = &pt.devs[i];
        uint64_t received = 0;
        for (unsigned j = 0; j < d->irq_count; j++)
            received += __atomic_load_n(&pci_pt_irq_counts[d->irq_base + j], __ATOMIC_RELAXED);
        uint64_t native_bars = 0;
        for (unsigned j = 0; j < 6; j++) if (d->bars[j].mapped) native_bars |= 1u << j;
        const struct syle_pci_pt_irq_state s = irq_state_of(d);
        const syle::hvdev::status_snapshot snap = {
            .slot = i,
            .bdf = (uint16_t)((d->bus << 8) | (d->dev << 3) | d->fn),
            .irq_count = d->irq_count,
            .guest_cmd = d->guest_cmd,
            .host_command = d->host_command,
            .guest_msi_en = d->guest_msi_en,
            .guest_msix_control = d->guest_msix_control,
            .msix_valid_unmasked = syle_pci_pt_msix_unmasked_mask(&s),
            .host_received = received,
            .pending = d->pending,
            .delivered_irqs = d->delivered_irqs,
            .native_bar_mask = native_bars,
            .obs = &d->obs,
        };
        syle::hvdev::format_device_status(snap, log_text, log_hex);
    }
    host_dma_log_status();
}
bool pci_pt_quiesce_restart(void) {
    for(unsigned i=0;i<PCI_PT_MAX_DEVS;i++) {
        struct pci_pt_dev *d=&pt.devs[i];
        if(!d->active) continue;
        if (hvdev_for(d).quiesce(5000000u) != syle::hv_status::ok)
            return false;
        d->guest_cmd &= ~4u;
        d->guest_msi_en=false;d->guest_msix_control=0;d->pending=0;
        d->guest_msi_addr_lo=d->guest_msi_addr_hi=d->guest_msi_data=0;
        for(unsigned j=0;j<6;j++) d->bars[j].probe=false;
        for(unsigned j=0;j<d->irq_count;j++) d->msix[j]=syle_pci_pt_msix_entry{0,0,0,1};
    }
    __atomic_store_n(&pci_pt_irq_mask,0,__ATOMIC_RELEASE);
    return true;
}
bool pci_pt_shutdown(void) {
    /* Also used during partial initialization. Never disable DMA remapping
     * while one of our devices can still bus-master into guest memory. */
    if(!pci_pt_quiesce_restart()) return false;
#ifdef __cplusplus
    for (unsigned i = 0; i < PCI_PT_MAX_DEVS; i++) {
        struct pci_pt_dev *d = &pt.devs[i];
        if (!d->active)
            continue;
        syle::hvdev &hw = hvdev_for(d);
        for (unsigned r = pt_iommu.bound_range_count; r > 0 && hw.iommu_bound(); --r) {
            const auto st = hw.unbind_iommu(pt_iommu.bound_ranges[r - 1].gpa, pt_iommu.bound_ranges[r - 1].size);
            if (st != syle::hv_status::ok && st != syle::hv_status::invalid_arg)
                return false;
        }
        if (hw.iommu_bound())
            return false;
    }
    if ((pt_iommu.enabled || host_dma_active()) && !host_dma_disable())
        return false;
    pt_iommu.enabled = false;
    pt_iommu.bound_count = 0;
    pt_iommu.bound_range_count = 0;
#else
    /* Extracted and compiled as C11 by krnl/tests/host_dma_lifecycle.sh. */
    if(!host_dma_disable()) return false;
#endif
    for(unsigned i=0;i<PCI_PT_MAX_DEVS;i++) pt.devs[i].active=false;
    pt.any_active=false;pt.irqs_used=0;
    return true;
}
