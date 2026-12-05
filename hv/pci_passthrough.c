#include "pci_passthrough.h"
#include "pci_discovery.h"
#include "pci_pt_model.h"
#include "pci_mmio_window.h"
#include "../hvpp/pci_pt_policy.h"
#include "../hvpp/vm/devices/pci_pt_mapping.h"
#include "../include/syle/host_dma.h"
#include "../include/syle/host_memory.h"
#include "../include/syle/host_block.h"
#include "../include/syle/host_log.h"
#include "../include/syle/host_interrupt.h"
#include <stddef.h>
extern bool fwb_kvm_environment(void);
#define PCI_PT_MAX_DEVS 16u
#define PCI_PT_IRQS 48u
#define PCI_PT_HOST_VEC0 0x50u
#define PCI_PT_MSIX_MAX 8u
struct pci_pt_dev {
    bool active, is_xhci;
    bool is_nvme;
    uint16_t host_command;
    uint64_t mmio_reads,mmio_writes,last_offset,last_value;
    unsigned last_bar,last_width;
    bool last_write;
    uint32_t nvme_seen,nvme_values[10];
    unsigned slot, guest_dev, irq_base, irq_count;
    uint8_t bus, dev, fn, phys_msi_cap, phys_msix_cap;
    bool phys_msi_64bit, guest_msi_en;
    uint16_t guest_cmd, guest_msi_data, guest_msix_control;
    uint32_t guest_msi_addr_lo, guest_msi_addr_hi;
    uint8_t guest_int_line;
    struct pci_pt_bar bars[6];
    uint32_t msix_table, msix_pba;
    unsigned phys_msix_count;
    struct pci_pt_msix_entry msix[PCI_PT_MSIX_MAX];
    uint64_t pending, delivered_irqs;
};
static struct {
    bool any_active;
    bool large_ept;
    uint32_t host_bsp_apic_id;
    unsigned irqs_used;
    struct pci_pt_dev devs[PCI_PT_MAX_DEVS];
} pt;
volatile uint64_t pci_pt_irq_mask;
volatile uint32_t pci_pt_irq_counts[PCI_PT_IRQS];
volatile uint32_t pci_pt_use_x2apic;
volatile uint32_t *pci_pt_lapic_eoi_va;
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

static uint8_t find_cap(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t cap_id) {
    uint16_t status = pci_r16(bus, dev, fn, 0x06u);
    if (!(status & 0x10u)) return 0;
    uint8_t ptr = (uint8_t)(pci_r32(bus, dev, fn, 0x34u) & 0xfcu);
    for (unsigned n = 0; ptr >= 0x40u && n < 48u; n++) {
        uint32_t hdr = pci_r32(bus, dev, fn, ptr);
        if ((hdr & 0xffu) == cap_id) return ptr;
        ptr = (uint8_t)((hdr >> 8) & 0xfcu);
    }
    return 0;
}

static void wake_to_d0(uint8_t bus, uint8_t dev, uint8_t fn) {
    uint8_t pm = find_cap(bus, dev, fn, 0x01u);
    if (!pm) return;
    uint16_t pmcsr = pci_r16(bus, dev, fn, (uint8_t)(pm + 4u));
    if ((pmcsr & 3u) != 0u) {
        pci_w16(bus, dev, fn, (uint8_t)(pm + 4u), (uint16_t)(pmcsr & ~3u));
        for (unsigned i = 0; i < 200000u; i++) __asm__ volatile("pause" ::: "memory");
    }
}

static bool xhci_clean_reset(volatile uint8_t *base, uint32_t bar_size) {
    if (!base || bar_size < 0x20u) return false;
    uint8_t caplen = base[0];
    uint32_t hccparams1 = *(volatile uint32_t *)(base + 0x10u);
    uint32_t xecp = (hccparams1 >> 16) * 4u;
    for (unsigned n = 0; xecp && xecp + 8u <= bar_size && n < 64u; n++) {
        uint32_t v = *(volatile uint32_t *)(base + xecp);
        if ((v & 0xffu) == 1u) {
            if (v & (1u << 16)) {
                *(volatile uint32_t *)(base + xecp) = v | (1u << 24);
                for (unsigned i = 0; i < 2000000u; i++) {
                    if (!(*(volatile uint32_t *)(base + xecp) & (1u << 16))) break;
                    __asm__ volatile("pause" ::: "memory");
                }
            }
            if (*(volatile uint32_t *)(base + xecp) & (1u << 16)) return false;
            *(volatile uint32_t *)(base + xecp + 4u) = 0u;
            break;
        }
        uint32_t next = ((v >> 8) & 0xffu) * 4u;
        if (!next) break;
        xecp += next;
    }
    if (caplen >= 0x20u && caplen + 0x20u <= bar_size) {
        volatile uint32_t *usbcmd = (volatile uint32_t *)(base + caplen + 0x00u);
        volatile uint32_t *usbsts = (volatile uint32_t *)(base + caplen + 0x04u);
        *usbcmd = *usbcmd & ~1u;
        for (unsigned i = 0; i < 2000000u; i++) {
            if (*usbsts & 1u) break;
            __asm__ volatile("pause" ::: "memory");
        }
        if (!(*usbsts & 1u)) return false;
        *usbcmd = *usbcmd | 2u; /* HCRST */
        for (unsigned i = 0; i < 5000000u; i++) {
            if (!(*usbcmd & 2u) && !(*usbsts & (1u << 11))) break;
            __asm__ volatile("pause" ::: "memory");
        }
    }
    return caplen >= 0x20u && caplen + 0x20u <= bar_size &&
           !(*(volatile uint32_t *)(base + caplen) & 2u) &&
           !(*(volatile uint32_t *)(base + caplen + 4u) & (1u << 11));
}


static volatile uint32_t *msix_table(struct pci_pt_dev *d) {
    return (volatile uint32_t *)(d->bars[d->msix_table & 7].va + (d->msix_table & ~7u));
}
static void mask_interrupts(struct pci_pt_dev *d) {
    if (d->phys_msi_cap) {
        uint8_t off = d->phys_msi_cap + 2;
        pci_w16(d->bus,d->dev,d->fn,off,pci_r16(d->bus,d->dev,d->fn,off)&~1u);
    }
    if (d->phys_msix_cap) {
        uint8_t off = d->phys_msix_cap + 2;
        uint16_t ctl = pci_r16(d->bus,d->dev,d->fn,off);
        pci_w16(d->bus,d->dev,d->fn,off,(ctl | 0x4000u) & ~0x8000u);
    }
}
static bool msix_unmasked(const struct pci_pt_dev *d, unsigned i) {
    return (d->guest_msix_control & 0xc000u) == 0x8000u && !(d->msix[i].control & 1) &&
           pci_pt_message(d->msix[i].address_lo,d->msix[i].address_hi,d->msix[i].data);
}
static void sync_interrupts(struct pci_pt_dev *d) {
    if(d->phys_msi_cap) {
        uint8_t cap=d->phys_msi_cap;
        pci_w16(d->bus,d->dev,d->fn,cap+2,pci_r16(d->bus,d->dev,d->fn,cap+2)&~1u);
    }
    if(d->phys_msix_cap) {
        uint8_t cap=d->phys_msix_cap;
        /* Mask without disabling: preserve hardware pending interrupts. */
        pci_w16(d->bus,d->dev,d->fn,cap+2,pci_r16(d->bus,d->dev,d->fn,cap+2)|0x4000u);
    }
    uint32_t host_address = 0xfee00000u | (pt.host_bsp_apic_id << 12);
    if (d->phys_msix_cap) {
        volatile uint32_t *table = msix_table(d);
        for (unsigned i=0;i<d->irq_count;i++) {
            table[4*i+3] = 1;
            (void)table[4*i+3];
            table[4*i] = host_address;
            table[4*i+1] = 0;
            table[4*i+2] = PCI_PT_HOST_VEC0 + d->irq_base + i;
            __asm__ volatile("mfence" ::: "memory");
            table[4*i+3] = msix_unmasked(d,i) ? 0 : 1;
            (void)table[4*i+3];
        }
        uint16_t ctl = (d->phys_msix_count-1) | (d->guest_msix_control & 0xc000u);
        pci_w16(d->bus,d->dev,d->fn,d->phys_msix_cap+2,ctl);
    }
    if (d->phys_msi_cap && d->guest_msi_en && !(d->guest_msix_control & 0x8000) &&
        pci_pt_message(d->guest_msi_addr_lo,d->guest_msi_addr_hi,d->guest_msi_data)) {
        uint8_t cap = d->phys_msi_cap;
        pci_w32(d->bus,d->dev,d->fn,cap+4,host_address);
        if (d->phys_msi_64bit) pci_w32(d->bus,d->dev,d->fn,cap+8,0);
        pci_w16(d->bus,d->dev,d->fn,cap+(d->phys_msi_64bit?12:8),PCI_PT_HOST_VEC0+d->irq_base);
        uint16_t ctl = pci_r16(d->bus,d->dev,d->fn,cap+2);
        if(ctl&0x100) pci_w32(d->bus,d->dev,d->fn,cap+(d->phys_msi_64bit?16:12),0);
        pci_w16(d->bus,d->dev,d->fn,cap+2,(ctl & ~0x71u) | 1u);
    }
}
static bool probe_bars(struct pci_pt_dev *d) {
    unsigned present = 0;
    for (unsigned i=0;i<6;i++) {
        uint8_t reg = 0x10 + 4*i;
        uint32_t lo = pci_r32(d->bus,d->dev,d->fn,reg), hi = 0;
        bool wide = !(lo & 1) && (lo & 6) == 4;
        if (wide && i==5) return false;
        if (wide) hi = pci_r32(d->bus,d->dev,d->fn,reg+4);
        pci_w32(d->bus,d->dev,d->fn,reg,UINT32_MAX);
        if (wide) pci_w32(d->bus,d->dev,d->fn,reg+4,UINT32_MAX);
        uint32_t ml = pci_r32(d->bus,d->dev,d->fn,reg);
        uint32_t mh = wide ? pci_r32(d->bus,d->dev,d->fn,reg+4) : 0;
        pci_w32(d->bus,d->dev,d->fn,reg,lo);
        if (wide) pci_w32(d->bus,d->dev,d->fn,reg+4,hi);
        struct pci_pt_bar *b = &d->bars[i];
        if (!pci_pt_bar_decode(lo,hi,ml,mh,b)) return false;
        if (b->size) {
            present++;
            for(unsigned j=0;j<i;j++) {
                struct pci_pt_bar *other=&d->bars[j];
                if(other->size && !other->high && other->io==b->io &&
                   other->host<b->host+b->size && b->host<other->host+other->size) return false;
            }
            for(unsigned n=0;n<PCI_PT_MAX_DEVS;n++) if(pt.devs[n].active) {
                for(unsigned j=0;j<6;j++) {
                    const struct pci_pt_bar *o=&pt.devs[n].bars[j];
                    if(o->size && !o->high && o->io==b->io &&
                       o->host<b->host+b->size && b->host<o->host+o->size) return false;
                }
            }
            if (!b->io) {
                b->va = paging_map_mmio(b->host,b->size);
                if (!b->va) return false;
            }
        }
        if (wide) d->bars[++i].high = true;
    }
    return present != 0;
}
static bool validate_msix(struct pci_pt_dev *d) {
    uint8_t cap = d->phys_msix_cap;
    d->phys_msix_count = (pci_r16(d->bus,d->dev,d->fn,cap+2) & 0x7ff) + 1;
    d->msix_table = pci_r32(d->bus,d->dev,d->fn,cap+4);
    d->msix_pba = pci_r32(d->bus,d->dev,d->fn,cap+8);
    unsigned t = d->msix_table & 7, p = d->msix_pba & 7;
    uint64_t to = d->msix_table & ~7u, po = d->msix_pba & ~7u;
    uint64_t ts = d->phys_msix_count*16, ps = ((d->phys_msix_count+63)/64)*8;
    if (t>=6 || p>=6 || !d->bars[t].va || !d->bars[p].va ||
        !pci_pt_range(to,ts,0,d->bars[t].size) || !pci_pt_range(po,ps,0,d->bars[p].size) ||
        (t==p && to<po+ps && po<to+ts)) return false;
    d->irq_count = d->phys_msix_count;
    if (d->irq_count>PCI_PT_MSIX_MAX) d->irq_count=PCI_PT_MSIX_MAX;
    if (d->irq_count>PCI_PT_IRQS-pt.irqs_used) d->irq_count=PCI_PT_IRQS-pt.irqs_used;
    if (!d->irq_count) return false;
    return true;
}
static void prepare_msix(struct pci_pt_dev *d) {
    volatile uint32_t *table=msix_table(d);
    for (unsigned i=0;i<d->phys_msix_count;i++) table[4*i+3]=1;
    (void)table[4*(d->phys_msix_count-1)+3];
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
    *d=(struct pci_pt_dev){.slot=slot,.guest_dev=guest_dev,.bus=bus,.dev=dev,.fn=fn,
                          .is_xhci=is_xhci,.irq_base=pt.irqs_used,.irq_count=1};
    d->is_nvme=syle_pci_pt_is_nvme(pci_r32(bus,dev,fn,8)>>8);
    d->phys_msi_cap=find_cap(bus,dev,fn,5);
    d->phys_msix_cap=find_cap(bus,dev,fn,0x11);
    if ((!d->phys_msi_cap && !d->phys_msix_cap) || pt.irqs_used==PCI_PT_IRQS ||
        d->phys_msi_cap>0xe8 || d->phys_msix_cap>0xf4) return false;
    if(d->phys_msi_cap) d->phys_msi_64bit=!!(pci_r16(bus,dev,fn,d->phys_msi_cap+2)&0x80);
    uint16_t command=pci_r16(bus,dev,fn,4);
    uint16_t msi=d->phys_msi_cap?pci_r16(bus,dev,fn,d->phys_msi_cap+2):0;
    uint16_t msix=d->phys_msix_cap?pci_r16(bus,dev,fn,d->phys_msix_cap+2):0;
    uint8_t pm=find_cap(bus,dev,fn,1);
    uint16_t power=pm?pci_r16(bus,dev,fn,pm+4):0;
    wake_to_d0(bus,dev,fn);
    mask_interrupts(d);
    pci_w16(bus,dev,fn,4,(command|0x400u)&~7u);
    if (!probe_bars(d) || (d->phys_msix_cap && !validate_msix(d))) goto restore;
    /* Host access to MSI-X and trapped MMIO remains decoded; guest decode
     * and bus mastering are separate virtual command-register decisions. */
    pci_w16(bus,dev,fn,4,0x402);
    if (is_xhci) {
        if(!d->bars[0].va || d->bars[0].size<0x20u)goto restore;
        if(!xhci_clean_reset(d->bars[0].va,d->bars[0].size)){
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
    if(d->phys_msi_cap)pci_w16(bus,dev,fn,d->phys_msi_cap+2,msi);
    if(d->phys_msix_cap)pci_w16(bus,dev,fn,d->phys_msix_cap+2,msix);
    pci_w16(bus,dev,fn,4,command);
    /* PME status is W1C; preserve a pending event when restoring controls. */
    if(pm)pci_w16(bus,dev,fn,pm+4,power&~0x8000u);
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

static bool is_boot_controller(const struct discovery_context *c, const struct syle_pci_device *v) {
    return c->has_boot_controller && (v->bdf >> 8) == c->boot_controller.bus &&
           ((v->bdf >> 3) & 31u) == c->boot_controller.device && (v->bdf & 7u) == c->boot_controller.function;
}

static void discover_device(const struct syle_pci_device *v, bool host_boot, void *opaque) {
    struct discovery_context *c = opaque;
    const uint8_t bus = v->bdf >> 8, dev = (v->bdf >> 3) & 31u, fn = v->bdf & 7u;
    const uint32_t cls = v->class_revision >> 8;
    const struct syle_pci_pt_candidate candidate = {
        .bus = bus, .dev = dev, .fn = fn,
        .header_type = v->header_type, .class_code = cls,
        .is_host_boot_controller = host_boot, .has_msi_or_msix = v->msi || v->msix,
        .dma_supported = true, /* Check support only after pure admission, before probing. */
    };
    enum syle_pci_pt_owner owner = syle_pci_pt_classify_device(&candidate, c->count, PCI_PT_MAX_DEVS,
                                                               pt.irqs_used, PCI_PT_IRQS);
    if (owner == SYLE_PCI_OWNER_GUEST && !host_dma_device_supported(c->acpi_rsdp, bus, dev, fn))
        owner = SYLE_PCI_OWNER_NO_DMA;
    const char *reason = syle_pci_pt_owner_reason(owner);
    if (owner == SYLE_PCI_OWNER_GUEST) {
        const unsigned n = c->count;
        if (probe_one_device(n, syle_pci_pt_guest_slot(n), bus, dev, fn, syle_pci_pt_is_xhci(cls))) {
            c->bdfs[c->count++] = (struct host_dma_device){bus, dev, fn};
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
    for (unsigned pass = 0; pass < 2; ++pass) {
        for (unsigned i = 0; i < inventory->count; ++i) {
            const struct syle_pci_device *v = &inventory->devices[i];
            if (v->flags & (SYLE_PCI_BAD_CAPS | SYLE_PCI_AMBIGUOUS_PARENT))
                continue;
            const bool host_boot = is_boot_controller(c, v);
            if (syle_pci_pt_scan_pass(v->class_revision >> 8, host_boot) == pass)
                visit(v, host_boot, c);
        }
    }
}

bool pci_pt_init(uint64_t acpi_rsdp, struct firmware_memory *mem, uint32_t host_bsp_apic_id) {
    if (pt.any_active || host_dma_active() || fwb_kvm_environment() || !acpi_rsdp || !mem || !mem->prepared || mem->quarantined) return false;
    pt.large_ept=!!(rdmsr(0x48c)&(UINT64_C(1)<<16));

    /* Physical MSI currently uses the 8-bit destination format. */
    if (host_bsp_apic_id >= 255u) return false;
    pt.host_bsp_apic_id = host_bsp_apic_id;
    pt.any_active = false;
    pt.irqs_used = 0;
    for (unsigned i = 0; i < PCI_PT_MAX_DEVS; i++) pt.devs[i] = (struct pci_pt_dev){0};

    struct discovery_context discovery = {.mem = mem, .acpi_rsdp = acpi_rsdp};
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
    if (!host_dma_enable(acpi_rsdp, discovery.bdfs, count, ranges, sizeof ranges / sizeof ranges[0])) {
        log_text("PCI_PT.SKIP VT-d init failed\n");
        (void)pci_pt_shutdown();
        return false;
    }

    uint64_t apic_base=rdmsr(0x1b);
    pci_pt_use_x2apic=!!(apic_base & (1u<<10));
    if (!pci_pt_use_x2apic) {
        volatile uint8_t *va=paging_map_mmio(apic_base & ~UINT64_C(0xfff),4096);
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
        if (pt.devs[i].active && pt.devs[i].is_nvme)
            return true;
    }
    return false;
}
static struct pci_pt_dev *find_by_guest_dev(unsigned guest_dev) {
    for(unsigned i=0;i<PCI_PT_MAX_DEVS;i++)
        if(pt.devs[i].active && pt.devs[i].guest_dev==guest_dev) return &pt.devs[i];
    return NULL;
}
static struct syle_pci_pt_bar_view bar_view(const struct pci_pt_bar *b) {
    return (struct syle_pci_pt_bar_view){b->host,b->size,b->guest,b->io,b->wide,b->high};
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
    const struct pci_pt_dev *d = ctx;
    return pci_r32(d->bus, d->dev, d->fn, reg);
}
static uint32_t vcfg_bar_read_cb(void *ctx, unsigned index) {
    const struct pci_pt_dev *d = ctx;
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
    else if(d->phys_msi_cap && reg>=SYLE_PCI_PT_VMSI_CAP && reg<=SYLE_PCI_PT_VMSI_CAP+12) {
        if(reg==SYLE_PCI_PT_VMSI_CAP) {
            bool was_msix=!!(d->guest_msix_control&0x8000), was_msi=d->guest_msi_en;
            d->guest_msi_en=!!(val&0x10000);
            if(was_msi!=d->guest_msi_en || (d->guest_msi_en && was_msix)) {
                d->pending=0;
                __atomic_fetch_and(&pci_pt_irq_mask,~(((UINT64_C(1)<<d->irq_count)-1)<<d->irq_base),__ATOMIC_ACQ_REL);
            }
            if(d->guest_msi_en) d->guest_msix_control &= ~0x8000u;
        }
        if(reg==SYLE_PCI_PT_VMSI_CAP+4) d->guest_msi_addr_lo=val;
        if(reg==SYLE_PCI_PT_VMSI_CAP+8) d->guest_msi_addr_hi=val;
        if(reg==SYLE_PCI_PT_VMSI_CAP+12) d->guest_msi_data=val;
        sync_interrupts(d);
    } else if(d->phys_msix_cap && reg==SYLE_PCI_PT_VMSIX_CAP) {
        bool was_msix=!!(d->guest_msix_control&0x8000);
        d->guest_msix_control=(val>>16)&0xc000;
        if(was_msix != !!(d->guest_msix_control&0x8000)) {
            d->pending=0;
            __atomic_fetch_and(&pci_pt_irq_mask,~(((UINT64_C(1)<<d->irq_count)-1)<<d->irq_base),__ATOMIC_ACQ_REL);
        }
        if(d->guest_msix_control&0x8000) d->guest_msi_en=false;
        sync_interrupts(d);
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
static bool msix_access(struct pci_pt_dev *d,unsigned bar,uint64_t offset,unsigned width,
                        bool write,uint64_t *value,bool *handled) {
    *handled=false;
    if(!d->phys_msix_cap) return true;
    uint64_t start=d->msix_table&~7u,length=d->phys_msix_count*16;
    if(bar==(d->msix_table&7) && offset<start+length && offset+width>start) {
        *handled=true;
        if((width!=4 && width!=8) || !pci_pt_range(offset,width,start,length)) return false;
        unsigned index=(offset-start)/16,word=((offset-start)%16)/4;
        if(word+width/4>4) return false;
        if(index>=d->irq_count) { if(!write) *value=0;return true; }
        struct pci_pt_msix_entry *shadow=&d->msix[index];
        uint32_t entry[4]={shadow->address_lo,shadow->address_hi,shadow->data,shadow->control};
        if(write) {
            for(unsigned i=0;i<width/4;i++) entry[word+i]=(uint32_t)(*value>>(32*i));
            *shadow=(struct pci_pt_msix_entry){entry[0],entry[1],entry[2],entry[3]&1};
            sync_interrupts(d);
        } else {
            *value=entry[word];
            if(width==8) *value|=(uint64_t)entry[word+1]<<32;
        }
        return true;
    }
    start=d->msix_pba&~7u;length=((d->phys_msix_count+63)/64)*8;
    if(bar==(d->msix_pba&7) && offset<start+length && offset+width>start) {
        *handled=true;
        if((width!=4 && width!=8) || !pci_pt_range(offset,width,start,length)) return false;
        if(!write) {
            uint64_t bits=mmio_read(d->bars[bar].va+start,8)|d->pending|
                (__atomic_load_n(&pci_pt_irq_mask,__ATOMIC_ACQUIRE)>>d->irq_base);
            bits &= (UINT64_C(1)<<d->irq_count)-1;
            unsigned shift=(offset-start)*8;
            *value=shift>=64?0:bits>>shift;
        }
        return true; /* PBA is read-only. */
    }
    return true;
}
/* Observe only completed guest accesses. Never read device registers just
 * for diagnostics: some devices have read-to-clear or FIFO semantics. */
static const uint32_t nvme_offsets[]={0,4,8,0x14,0x1c,0x24,0x28,0x2c,0x30,0x34};
static void observe_mmio(struct pci_pt_dev *d,unsigned bar,uint64_t offset,
                         unsigned width,bool write,uint64_t value) {
    if(write)d->mmio_writes++;else d->mmio_reads++;
    d->last_bar=bar;d->last_offset=offset;d->last_width=width;
    d->last_write=write;d->last_value=value;
    if(!d->is_nvme || bar || (width!=4 && width!=8))return;
    for(unsigned i=0;i<sizeof nvme_offsets/sizeof nvme_offsets[0];i++) {
        uint32_t reg=nvme_offsets[i];
        if(reg<offset || reg+4>offset+width)continue;
        /* CC and queue configuration are writes; CAP/VS/CSTS are reads. */
        if(write!=(reg>=0x14 && reg!=0x1c))continue;
        d->nvme_seen|=1u<<i;
        d->nvme_values[i]=(uint32_t)(value>>((reg-offset)*8));
    }
}
bool pci_pt_access(uint64_t address,unsigned width,bool io,bool write,uint64_t *value) {
    if(!value || (width!=1 && width!=2 && width!=4 && width!=8) ||
       (address&(width-1)) || (io && width==8)) return false;
    lock_pt();
    struct pci_pt_dev *d;unsigned index;
    struct pci_pt_bar *b=find_bar(address,io,&d,&index);
    bool ok=false;
    if(!b || !pci_pt_range(address,width,b->guest,b->size)) goto out;
    uint64_t offset=address-b->guest;
    if(io) {
        uint16_t port=b->host+offset;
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
        if(ok)observe_mmio(d,index,offset,width,write,*value);
    }
out:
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
        d->pending |= (pending&bits)>>d->irq_base;
        for(unsigned j=0;j<d->irq_count;j++) {
            if(!(d->pending&(UINT64_C(1)<<j))) continue;
            uint32_t lo,data;
            if(d->guest_msix_control&0x8000) {
                if(!msix_unmasked(d,j)) continue;
                lo=d->msix[j].address_lo;data=d->msix[j].data;
            } else {
                if(j || !d->guest_msi_en || !pci_pt_message(d->guest_msi_addr_lo,d->guest_msi_addr_hi,d->guest_msi_data)) continue;
                lo=d->guest_msi_addr_lo;data=d->guest_msi_data;
            }
            d->pending &= ~(UINT64_C(1)<<j);
            if(guest_vec) *guest_vec=data&255;
            if(guest_dest) *guest_dest=(lo>>12)&255;
            d->delivered_irqs++;
            unlock_pt();return true;
        }
    }
    unlock_pt();return false;
}
void pci_pt_log_status(void) {
    for(unsigned i=0;i<PCI_PT_MAX_DEVS;i++) if(pt.devs[i].active) {
        log_text("PCI_PT.STATUS slot=");log_hex(i);
        log_text(" delivered=");log_hex(pt.devs[i].delivered_irqs);
        log_text(" vectors=");log_hex(pt.devs[i].irq_count);log_text("\n");
        const struct pci_pt_dev *d=&pt.devs[i];
        uint64_t received=0,unmasked=0;
        for(unsigned j=0;j<d->irq_count;j++){
            received+=__atomic_load_n(&pci_pt_irq_counts[d->irq_base+j],__ATOMIC_RELAXED);
            if(msix_unmasked(d,j))unmasked|=UINT64_C(1)<<j;
        }
        log_text("PCI_PT.PROGRESS bdf=");log_hex((d->bus<<8)|(d->dev<<3)|d->fn);
        log_text(" guest_command=");log_hex(d->guest_cmd);
        log_text(" host_command_written=");log_hex(d->host_command);
        log_text(" msi_enabled=");log_hex(d->guest_msi_en);
        log_text(" msix_control=");log_hex(d->guest_msix_control);
        log_text(" msix_valid_unmasked=");log_hex(unmasked);
        log_text(" host_received=");log_hex(received);
        log_text(" pending=");log_hex(d->pending);
        uint64_t native_bars=0;
        for(unsigned j=0;j<6;j++)if(d->bars[j].mapped)native_bars|=1u<<j;
        log_text(" native_bar_mask=");log_hex(native_bars);
        log_text(" trapped_reads=");log_hex(d->mmio_reads);log_text(" trapped_writes=");log_hex(d->mmio_writes);
        log_text(" last_bar=");log_hex(d->last_bar);log_text(" last_offset=");log_hex(d->last_offset);
        log_text(" last_width=");log_hex(d->last_width);log_text(" last_write=");log_hex(d->last_write);
        log_text(" last_value=");log_hex(d->last_value);
        if(d->is_nvme)for(unsigned j=0;j<sizeof nvme_offsets/sizeof nvme_offsets[0];j++){
            if(!(d->nvme_seen&(1u<<j)))continue;
            log_text("PCI_PT.NVME_OBSERVED bdf=");log_hex((d->bus<<8)|(d->dev<<3)|d->fn);
            log_text(" offset=");log_hex(nvme_offsets[j]);log_text(" value=");log_hex(d->nvme_values[j]);
        }
    }
    host_dma_log_status();
}
bool pci_pt_quiesce_restart(void) {
    for(unsigned i=0;i<PCI_PT_MAX_DEVS;i++) {
        struct pci_pt_dev *d=&pt.devs[i];
        if(!d->active) continue;
        mask_interrupts(d);
        pci_w16(d->bus,d->dev,d->fn,4,0x402);
        if(pci_r16(d->bus,d->dev,d->fn,4)&4) return false;
        uint8_t cap=find_cap(d->bus,d->dev,d->fn,0x10);
        if(cap) {
            unsigned poll=0;
            while(pci_r16(d->bus,d->dev,d->fn,cap+10)&0x20) {
                if(++poll==5000000) return false;
                __asm__ volatile("pause");
            }
        }
        d->guest_cmd &= ~4u;
        d->guest_msi_en=false;d->guest_msix_control=0;d->pending=0;
        d->guest_msi_addr_lo=d->guest_msi_addr_hi=d->guest_msi_data=0;
        for(unsigned j=0;j<6;j++) d->bars[j].probe=false;
        for(unsigned j=0;j<d->irq_count;j++) d->msix[j]=(struct pci_pt_msix_entry){.control=1};
    }
    __atomic_store_n(&pci_pt_irq_mask,0,__ATOMIC_RELEASE);
    return true;
}
bool pci_pt_shutdown(void) {
    /* Also used during partial initialization. Never disable DMA remapping
     * while one of our devices can still bus-master into guest memory. */
    if(!pci_pt_quiesce_restart()) return false;
    if(!host_dma_disable()) return false;
    for(unsigned i=0;i<PCI_PT_MAX_DEVS;i++) pt.devs[i].active=false;
    pt.any_active=false;pt.irqs_used=0;
    return true;
}
