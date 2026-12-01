#include "pci_passthrough.h"
#include "vtd_iommu.h"
#include "paging.h"
#include "../efi/src/console.h"
#include "virtio_blk/xhci_bot.h"
#include "arch/x86_64/exceptions.h"
#include <stddef.h>
#include <stdint.h>

extern bool fwb_kvm_environment(void);
extern void log_text(const char *);
extern void log_hex(uint64_t);

#define PCI_PT_MAX_DEVS      4u
#define PCI_PT_HOST_VEC0     0x50u
#define PCI_PT_VMSI_CAP      0x80u
#define PCI_PT_OPREGION_GPA  UINT64_C(0xfeb00000)
#define PCI_PT_OPREGION_SIZE (64u * 1024u)

struct pci_pt_dev {
    bool active;
    bool is_xhci;
    bool is_igd;
    unsigned slot;
    unsigned bar0_ept_slot;
    unsigned bar2_ept_slot;
    unsigned guest_dev;
    uint8_t host_vector;
    uint8_t bus, dev, fn;

    uint64_t phys_bar0;
    uint32_t phys_bar0_size;
    uint64_t phys_bar2;
    uint32_t phys_bar2_size;
    uint32_t phys_opregion;
    uint32_t guest_opregion;

    volatile uint8_t *phys_bar_va;
    uint8_t phys_msi_cap;
    bool phys_msi_64bit;

    uint16_t guest_cmd;
    uint64_t guest_bar0;
    uint64_t mapped_bar0;
    bool bar0_lo_probe;
    uint64_t guest_bar2;
    uint64_t mapped_bar2;
    bool bar2_lo_probe;
    uint8_t guest_int_line;

    bool guest_msi_en;
    uint32_t guest_msi_addr_lo;
    uint32_t guest_msi_addr_hi;
    uint16_t guest_msi_data;
    uint64_t delivered_irqs;
};

static struct {
    bool any_active;
    bool igd_active;
    uint32_t host_bsp_apic_id;
    struct pci_pt_dev devs[PCI_PT_MAX_DEVS];
} pt;

/* Accessed from the minimal physical MSI ISR stubs on BSP IDT vectors 0x50..0x53. */
volatile uint32_t pci_pt_irq_mask;
volatile uint32_t pci_pt_irq_cnt0;
volatile uint32_t pci_pt_irq_cnt1;
volatile uint32_t pci_pt_irq_cnt2;
volatile uint32_t pci_pt_irq_cnt3;
volatile uint32_t pci_pt_use_x2apic;
volatile uint32_t *pci_pt_lapic_eoi_va;

#define DEFINE_IRQ_STUB(NAME, BIT, CNT) \
__attribute__((naked)) static void NAME(void) { \
    __asm__ volatile( \
        "push %%rax\n\t" \
        "push %%rcx\n\t" \
        "push %%rdx\n\t" \
        "lock orl $" #BIT ", pci_pt_irq_mask(%%rip)\n\t" \
        "incl " #CNT "(%%rip)\n\t" \
        "cmpl $0, pci_pt_use_x2apic(%%rip)\n\t" \
        "je 1f\n\t" \
        "movl $0x80b, %%ecx\n\t" \
        "xorl %%eax, %%eax\n\t" \
        "xorl %%edx, %%edx\n\t" \
        "wrmsr\n\t" \
        "jmp 2f\n\t" \
        "1:\n\t" \
        "movq pci_pt_lapic_eoi_va(%%rip), %%rax\n\t" \
        "testq %%rax, %%rax\n\t" \
        "jz 2f\n\t" \
        "movl $0, (%%rax)\n\t" \
        "2:\n\t" \
        "pop %%rdx\n\t" \
        "pop %%rcx\n\t" \
        "pop %%rax\n\t" \
        "iretq\n\t" \
        ::: "memory" \
    ); \
}

DEFINE_IRQ_STUB(pci_pt_irq_stub_0, 1, pci_pt_irq_cnt0)
DEFINE_IRQ_STUB(pci_pt_irq_stub_1, 2, pci_pt_irq_cnt1)
DEFINE_IRQ_STUB(pci_pt_irq_stub_2, 4, pci_pt_irq_cnt2)
DEFINE_IRQ_STUB(pci_pt_irq_stub_3, 8, pci_pt_irq_cnt3)

static inline uint32_t pci_addr(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) {
    return 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) |
           ((uint32_t)fn << 8) | (off & 0xfcu);
}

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

static uint16_t pci_r16(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) {
    uint32_t v = pci_r32(bus, dev, fn, off & 0xfcu);
    return (uint16_t)(v >> ((off & 2u) * 8u));
}

static void pci_w16(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint16_t val) {
    uint8_t aligned = off & 0xfcu;
    uint32_t shift = (off & 2u) * 8u;
    uint32_t cur = pci_r32(bus, dev, fn, aligned);
    cur = (cur & ~(0xffffu << shift)) | ((uint32_t)val << shift);
    pci_w32(bus, dev, fn, aligned, cur);
}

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

static bool probe_bar(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t reg,
                      uint64_t *pa_out, uint32_t *size_out, uint32_t max_size) {
    uint32_t lo = pci_r32(bus, dev, fn, reg);
    if (lo & 1u) return false;
    uint32_t hi = (lo & 4u) ? pci_r32(bus, dev, fn, (uint8_t)(reg + 4u)) : 0u;
    uint64_t pa = ((uint64_t)hi << 32) | (lo & ~0xfu);
    if (!pa) return false;

    uint16_t orig_cmd = pci_r16(bus, dev, fn, 0x04u);
    pci_w16(bus, dev, fn, 0x04u, (uint16_t)(orig_cmd & ~0x0007u));
    pci_w32(bus, dev, fn, reg, 0xffffffffu);
    uint32_t mask_lo = pci_r32(bus, dev, fn, reg) & ~0xfu;
    pci_w32(bus, dev, fn, reg, lo);
    pci_w16(bus, dev, fn, 0x04u, (uint16_t)(orig_cmd | 0x0402u));
    uint32_t size = mask_lo ? (~mask_lo + 1u) : 0x10000u;
    if (size < 0x1000u || size > max_size) return false;
    *pa_out = pa;
    *size_out = size;
    return true;
}

static void xhci_clean_reset(volatile uint8_t *base, uint32_t bar_size) {
    if (!base) return;
    uint8_t caplen = base[0];
    uint32_t hccparams1 = *(volatile uint32_t *)(base + 0x10u);
    uint32_t xecp = (hccparams1 >> 16) * 4u;
    for (unsigned n = 0; xecp && xecp + 4u <= bar_size && n < 64u; n++) {
        uint32_t v = *(volatile uint32_t *)(base + xecp);
        if ((v & 0xffu) == 1u) {
            if (v & (1u << 16)) {
                *(volatile uint32_t *)(base + xecp) = v | (1u << 24);
                for (unsigned i = 0; i < 2000000u; i++) {
                    if (!(*(volatile uint32_t *)(base + xecp) & (1u << 16))) break;
                    __asm__ volatile("pause" ::: "memory");
                }
            }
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
        *usbcmd = *usbcmd | 2u; /* HCRST */
        for (unsigned i = 0; i < 5000000u; i++) {
            if (!(*usbcmd & 2u) && !(*usbsts & (1u << 11))) break;
            __asm__ volatile("pause" ::: "memory");
        }
    }
}

static void program_phys_msi(struct pci_pt_dev *d, bool enable) {
    if (!d || !d->phys_msi_cap) return;
    uint16_t ctl = pci_r16(d->bus, d->dev, d->fn, (uint8_t)(d->phys_msi_cap + 2u));
    pci_w16(d->bus, d->dev, d->fn, (uint8_t)(d->phys_msi_cap + 2u), (uint16_t)(ctl & ~1u));
    if (!enable) return;

    uint32_t host_addr_lo = 0xfee00000u | ((pt.host_bsp_apic_id & 0xffu) << 12);
    pci_w32(d->bus, d->dev, d->fn, (uint8_t)(d->phys_msi_cap + 4u), host_addr_lo);
    if (d->phys_msi_64bit) {
        pci_w32(d->bus, d->dev, d->fn, (uint8_t)(d->phys_msi_cap + 8u), 0u);
        pci_w16(d->bus, d->dev, d->fn, (uint8_t)(d->phys_msi_cap + 12u), (uint16_t)d->host_vector);
    } else {
        pci_w16(d->bus, d->dev, d->fn, (uint8_t)(d->phys_msi_cap + 8u), (uint16_t)d->host_vector);
    }
    uint16_t cmd = pci_r16(d->bus, d->dev, d->fn, 0x04u);
    pci_w16(d->bus, d->dev, d->fn, 0x04u, (uint16_t)(cmd | 0x0406u));
    ctl = (uint16_t)((ctl & ~0x71u) | 0x01u);
    pci_w16(d->bus, d->dev, d->fn, (uint8_t)(d->phys_msi_cap + 2u), ctl);
}

static bool probe_one_device(unsigned slot, unsigned guest_dev, uint8_t host_vec,
                             uint8_t bus, uint8_t dev, uint8_t fn,
                             uint32_t expect_class_mask, uint32_t expect_class_val,
                             bool is_xhci, bool is_igd, struct firmware_memory *mem) {
    uint32_t id = pci_r32(bus, dev, fn, 0);
    if ((id & 0xffffu) == 0xffffu) return false;
    uint32_t cls = pci_r32(bus, dev, fn, 0x08u) >> 8;
    if ((cls & expect_class_mask) != expect_class_val) return false;

    wake_to_d0(bus, dev, fn);

    uint64_t bar0_pa = 0, bar2_pa = 0;
    uint32_t bar0_size = 0, bar2_size = 0;
    uint32_t max_bar0 = is_igd ? (32u * 1024u * 1024u) : (2u * 1024u * 1024u);
    if (!probe_bar(bus, dev, fn, 0x10u, &bar0_pa, &bar0_size, max_bar0)) return false;

    if (is_igd) {
        if (!probe_bar(bus, dev, fn, 0x18u, &bar2_pa, &bar2_size, 512u * 1024u * 1024u))
            return false;
    }

    uint8_t msi_cap = find_cap(bus, dev, fn, 0x05u);
    if (!msi_cap) return false;
    uint16_t msi_ctl = pci_r16(bus, dev, fn, (uint8_t)(msi_cap + 2u));

    volatile uint8_t *va = 0;
    if (is_xhci) {
        va = (volatile uint8_t *)paging_map_mmio(bar0_pa, bar0_size);
        xhci_clean_reset(va, bar0_size);
    }

    uint32_t phys_opregion = 0, guest_opregion = 0;
    if (is_igd) {
        phys_opregion = pci_r32(bus, dev, fn, 0xfcu);
        uint32_t bdsm = pci_r32(bus, dev, fn, 0x5cu);
        uint32_t bgsm = pci_r32(bus, dev, fn, 0xb4u);
        if (phys_opregion && phys_opregion != 0xffffffffu) {
            uint64_t op_page = (uint64_t)(phys_opregion & ~0xfffu);
            if (fwm_map_mmio_bar(mem, 6u, PCI_PT_OPREGION_GPA, op_page, PCI_PT_OPREGION_SIZE)) {
                guest_opregion = (uint32_t)PCI_PT_OPREGION_GPA | (phys_opregion & 0xfffu);
            }
        }
        log_text("PCI_PT.IGD opregion="); log_hex(phys_opregion);
        log_text(" guest_op="); log_hex(guest_opregion);
        log_text(" bdsm="); log_hex(bdsm);
        log_text(" bgsm="); log_hex(bgsm);
        log_text("\n");
    }

    struct pci_pt_dev *d = &pt.devs[slot];
    *d = (struct pci_pt_dev){
        .active = true,
        .is_xhci = is_xhci,
        .is_igd = is_igd,
        .slot = slot,
        .bar0_ept_slot = slot,
        .bar2_ept_slot = is_igd ? 4u : 0u,
        .guest_dev = guest_dev,
        .host_vector = host_vec,
        .bus = bus,
        .dev = dev,
        .fn = fn,
        .phys_bar0 = bar0_pa,
        .phys_bar0_size = bar0_size,
        .phys_bar2 = bar2_pa,
        .phys_bar2_size = bar2_size,
        .phys_opregion = phys_opregion,
        .guest_opregion = guest_opregion,
        .phys_bar_va = va,
        .phys_msi_cap = msi_cap,
        .phys_msi_64bit = (msi_ctl & (1u << 7)) != 0,
    };
    program_phys_msi(d, false);

    log_text("PCI_PT.DEV slot="); log_hex(slot);
    log_text(" guest_dev="); log_hex(guest_dev);
    log_text(" id="); log_hex(id);
    log_text(" bar0="); log_hex(bar0_pa);
    log_text(" size0="); log_hex(bar0_size);
    if (is_igd) {
        log_text(" bar2="); log_hex(bar2_pa);
        log_text(" size2="); log_hex(bar2_size);
    }
    log_text("\n");
    return true;
}

bool pci_pt_init(uint64_t acpi_rsdp, struct firmware_memory *mem, uint32_t host_bsp_apic_id) {
    if (fwb_kvm_environment() || !acpi_rsdp || !mem || !mem->prepared) return false;

    /* Physical MSI currently uses the 8-bit destination format. */
    if (host_bsp_apic_id >= 255u) return false;
    pt.host_bsp_apic_id = host_bsp_apic_id;
    pt.any_active = false;
    pt.igd_active = false;
    for (unsigned i = 0; i < PCI_PT_MAX_DEVS; i++) pt.devs[i] = (struct pci_pt_dev){0};

    uint8_t boot_bus = 0xffu, boot_dev = 0xffu, boot_fn = 0xffu;
    bool has_boot_xhci = syle_xhci_bound_bdf(&boot_bus, &boot_dev, &boot_fn);

    struct vtd_bdf bdfs[PCI_PT_MAX_DEVS];
    unsigned count = 0;

    /* Slot 0 -> Guest 00:04.0: Host 00:14.0 (PCH USB 3.2 xHCI), skip if used by boot disk */
    if ((!has_boot_xhci || boot_bus != 0u || boot_dev != 0x14u || boot_fn != 0u) &&
        probe_one_device(0u, 4u, PCI_PT_HOST_VEC0 + 0u, 0u, 0x14u, 0u, 0xffffffu, 0x0c0330u, true, false, mem)) {
        bdfs[count++] = (struct vtd_bdf){0u, 0x14u, 0u};
    }

    /* Slot 1 -> Guest 00:05.0: Host 00:1f.6 (Intel I219-LM Ethernet, class 0x0200xx) */
    if (probe_one_device(1u, 5u, PCI_PT_HOST_VEC0 + 1u, 0u, 0x1fu, 6u, 0xffff00u, 0x020000u, false, false, mem)) {
        bdfs[count++] = (struct vtd_bdf){0u, 0x1fu, 6u};
    }

    /* Slot 2 -> Guest 00:06.0: Host 00:14.3 (Intel CNVi Wi-Fi 6E AX211, class 0x0280xx) */
    if (probe_one_device(2u, 6u, PCI_PT_HOST_VEC0 + 2u, 0u, 0x14u, 3u, 0xffff00u, 0x028000u, false, false, mem)) {
        bdfs[count++] = (struct vtd_bdf){0u, 0x14u, 3u};
    }

    /* Slot 3 -> Guest 00:02.0: Host 00:02.0 (Intel Arc Graphics iGPU, class 0x0300xx) */
    struct syle_framebuffer console;
    console_snapshot(&console);
    /* Syle continues to present guest RAMFB on its boot display, including
     * the powered-off menu. Keep that controller and its DMA domain on host. */
    if (console.valid && (!console.pci_owner || console.pci_owner == 1u + (2u << 3))) {
        log_text("PCI_PT.IGD reserved for host console; GOP PCI owner=");
        log_hex(console.pci_owner); log_text("\n");
    } else if (probe_one_device(3u, 2u, PCI_PT_HOST_VEC0 + 3u, 0u, 0x02u, 0u, 0xffff00u, 0x030000u, false, true, mem)) {
        bdfs[count++] = (struct vtd_bdf){0u, 0x02u, 0u};
        pt.igd_active = true;
    }

    if (!count) {
        log_text("PCI_PT.SKIP no eligible host PCIe devices\n");
        return false;
    }

    if (!vtd_init_for_devices(acpi_rsdp, bdfs, count, mem)) {
        log_text("PCI_PT.SKIP VT-d init failed\n");
        for (unsigned i = 0; i < PCI_PT_MAX_DEVS; i++) pt.devs[i].active = false;
        pt.igd_active = false;
        return false;
    }

    /* Prepare host BSP LAPIC EOI target & install IDT vectors 0x50..0x53. */
    uint64_t apic_base = rdmsr(0x1bu);
    pci_pt_use_x2apic = (apic_base & (1u << 10)) ? 1u : 0u;
    if (!pci_pt_use_x2apic) {
        uint64_t lapic_pa = apic_base & ~UINT64_C(0xfff);
        volatile uint8_t *va = (volatile uint8_t *)paging_map_mmio(lapic_pa, 4096u);
        pci_pt_lapic_eoi_va = va ? (volatile uint32_t *)(va + 0xb0u) : 0;
    }
    pci_pt_irq_mask = 0;
    pci_pt_irq_cnt0 = 0;
    pci_pt_irq_cnt1 = 0;
    pci_pt_irq_cnt2 = 0;
    pci_pt_irq_cnt3 = 0;
    exceptions_set_irq(PCI_PT_HOST_VEC0 + 0u, pci_pt_irq_stub_0);
    exceptions_set_irq(PCI_PT_HOST_VEC0 + 1u, pci_pt_irq_stub_1);
    exceptions_set_irq(PCI_PT_HOST_VEC0 + 2u, pci_pt_irq_stub_2);
    exceptions_set_irq(PCI_PT_HOST_VEC0 + 3u, pci_pt_irq_stub_3);

    pt.any_active = true;
    log_text("PCI_PT.READY count="); log_hex(count);
    log_text(" host_apic="); log_hex(host_bsp_apic_id);
    log_text("\n");
    return true;
}

bool pci_pt_active(void) { return pt.any_active; }

static struct pci_pt_dev *find_by_guest_dev(unsigned guest_dev) {
    for (unsigned i = 0; i < PCI_PT_MAX_DEVS; i++) {
        if (pt.devs[i].active && pt.devs[i].guest_dev == guest_dev)
            return &pt.devs[i];
    }
    return 0;
}

/* Read-only virtual PCH ISA bridge at 00:1f.0 so Intel igdkmdn64.sys detects Meteor Lake PCH. */
static uint32_t vpch_read_dword(unsigned reg) {
    if (reg == 0x00u) return pci_r32(0u, 0x1fu, 0u, 0x00u);
    if (reg == 0x08u) return pci_r32(0u, 0x1fu, 0u, 0x08u);
    if (reg == 0x0cu) return 0x00000000u; /* Single-function header type 0 */
    if (reg == 0x2cu) return pci_r32(0u, 0x1fu, 0u, 0x2cu);
    return 0u;
}

static uint32_t vcfg_read_dword(struct pci_pt_dev *d, unsigned reg) {
    if (reg == 0x00u) return pci_r32(d->bus, d->dev, d->fn, 0x00u);
    if (reg == 0x04u) {
        uint16_t st = pci_r16(d->bus, d->dev, d->fn, 0x06u);
        st = (uint16_t)((st | 0x0010u) & ~0x0008u);
        return ((uint32_t)st << 16) | d->guest_cmd;
    }
    if (reg == 0x08u) return pci_r32(d->bus, d->dev, d->fn, 0x08u);
    if (reg == 0x0cu) {
        uint32_t v = pci_r32(d->bus, d->dev, d->fn, 0x0cu);
        return (v & ~0x00ff0000u);
    }
    if (reg == 0x10u) {
        if (d->bar0_lo_probe) return (~(d->phys_bar0_size - 1u)) & ~0xfu;
        return ((uint32_t)d->guest_bar0 & ~0xfu);
    }
    if (reg == 0x14u) return 0u;
    if (reg == 0x18u && d->is_igd) {
        if (d->bar2_lo_probe) return ((~(d->phys_bar2_size - 1u)) & ~0xfu) | 0x08u; /* 32-bit prefetchable */
        return ((uint32_t)d->guest_bar2 & ~0xfu) | 0x08u;
    }
    if (reg >= 0x18u && reg <= 0x24u) return 0u;
    if (reg == 0x2cu) return pci_r32(d->bus, d->dev, d->fn, 0x2cu);
    if (reg == 0x30u) return 0u;
    if (reg == 0x34u) return PCI_PT_VMSI_CAP;
    if (reg == 0x3cu) return (uint32_t)d->guest_int_line; /* IntPin = 0 (MSI only) */

    if (reg == PCI_PT_VMSI_CAP) {
        uint16_t ctl = (uint16_t)((1u << 7) | (d->guest_msi_en ? 1u : 0u));
        return ((uint32_t)ctl << 16) | 0x0005u;
    }
    if (reg == PCI_PT_VMSI_CAP + 4u) return d->guest_msi_addr_lo;
    if (reg == PCI_PT_VMSI_CAP + 8u) return d->guest_msi_addr_hi;
    if (reg == PCI_PT_VMSI_CAP + 12u) return (uint32_t)d->guest_msi_data;

    if (d->is_igd && reg == 0xfcu) return d->guest_opregion;

    if (reg >= 0x40u && reg < 0x100u) return pci_r32(d->bus, d->dev, d->fn, (uint8_t)reg);
    return 0u;
}

static void maybe_map_bars(struct pci_pt_dev *d, struct firmware_memory *mem, bool *need_invept) {
    if (!(d->guest_cmd & 2u)) return;
    if (d->guest_bar0 && d->guest_bar0 != d->mapped_bar0 &&
        d->guest_bar0 >= UINT64_C(0x80000000) &&
        d->guest_bar0 + d->phys_bar0_size <= UINT64_C(0xfec00000)) {
        bool ok = (d->phys_bar0_size >= 0x200000u)
            ? fwm_map_mmio_bar_large(mem, d->bar0_ept_slot, d->guest_bar0, d->phys_bar0, d->phys_bar0_size, false)
            : fwm_map_mmio_bar(mem, d->bar0_ept_slot, d->guest_bar0, d->phys_bar0, d->phys_bar0_size);
        if (ok) {
            d->mapped_bar0 = d->guest_bar0;
            if (need_invept) *need_invept = true;
            log_text("PCI_PT.BAR0_MAPPED slot="); log_hex(d->slot);
            log_text(" gpa="); log_hex(d->guest_bar0);
            log_text(" hpa="); log_hex(d->phys_bar0);
            log_text("\n");
        }
    }
    if (d->is_igd && d->guest_bar2 && d->guest_bar2 != d->mapped_bar2 &&
        d->guest_bar2 >= UINT64_C(0x80000000) &&
        d->guest_bar2 + d->phys_bar2_size <= UINT64_C(0xfec00000)) {
        if (fwm_map_mmio_bar_large(mem, d->bar2_ept_slot, d->guest_bar2, d->phys_bar2, d->phys_bar2_size, true)) {
            d->mapped_bar2 = d->guest_bar2;
            if (need_invept) *need_invept = true;
            log_text("PCI_PT.BAR2_MAPPED slot="); log_hex(d->slot);
            log_text(" gpa="); log_hex(d->guest_bar2);
            log_text(" hpa="); log_hex(d->phys_bar2);
            log_text("\n");
        }
    }
}

static void vcfg_write_dword(struct pci_pt_dev *d, unsigned reg, uint32_t val,
                             struct firmware_memory *mem, bool *need_invept) {
    if (reg == 0x04u) {
        d->guest_cmd = (uint16_t)(val & 0x0407u);
        uint16_t phys_cmd = (uint16_t)((d->guest_cmd & 0x0006u) | 0x0400u);
        /* Keep MEM enabled on physical 00:02.0 so host GOP never faults while guest probes. */
        if (d->is_igd) phys_cmd |= 0x0002u;
        pci_w16(d->bus, d->dev, d->fn, 0x04u, phys_cmd);
        maybe_map_bars(d, mem, need_invept);
        return;
    }
    if (reg == 0x10u) {
        if ((val & ~0xfu) == ~0xfu) {
            d->bar0_lo_probe = true;
        } else {
            d->bar0_lo_probe = false;
            uint32_t mask = ~(d->phys_bar0_size - 1u);
            d->guest_bar0 = (uint64_t)(val & mask);
            maybe_map_bars(d, mem, need_invept);
        }
        return;
    }
    if (reg == 0x18u && d->is_igd) {
        if ((val & ~0xfu) == ~0xfu) {
            d->bar2_lo_probe = true;
        } else {
            d->bar2_lo_probe = false;
            uint32_t mask = ~(d->phys_bar2_size - 1u);
            d->guest_bar2 = (uint64_t)(val & mask);
            maybe_map_bars(d, mem, need_invept);
        }
        return;
    }
    if (reg == 0x3cu) {
        d->guest_int_line = (uint8_t)(val & 0xffu);
        return;
    }
    if (reg == PCI_PT_VMSI_CAP) {
        uint16_t ctl = (uint16_t)(val >> 16);
        bool en = (ctl & 1u) != 0;
        d->guest_msi_en = en;
        program_phys_msi(d, en);
        if (en) {
            log_text("PCI_PT.MSI_ENABLED slot="); log_hex(d->slot);
            log_text(" guest_addr="); log_hex(d->guest_msi_addr_lo);
            log_text(" guest_data="); log_hex(d->guest_msi_data);
            log_text("\n");
        }
        return;
    }
    if (reg == PCI_PT_VMSI_CAP + 4u) {
        d->guest_msi_addr_lo = val;
        if (d->guest_msi_en) program_phys_msi(d, true);
        return;
    }
    if (reg == PCI_PT_VMSI_CAP + 8u) {
        d->guest_msi_addr_hi = val;
        return;
    }
    if (reg == PCI_PT_VMSI_CAP + 12u) {
        d->guest_msi_data = (uint16_t)(val & 0xffffu);
        if (d->guest_msi_en) program_phys_msi(d, true);
        return;
    }
    if (d->is_xhci && reg >= 0xd0u && reg <= 0xdcu) {
        pci_w32(d->bus, d->dev, d->fn, (uint8_t)reg, val);
    }
}

bool pci_pt_config(unsigned guest_dev, uint64_t *rax, unsigned off, unsigned width, bool write,
                   struct firmware_memory *mem, bool *need_invept) {
    if (need_invept) *need_invept = false;
    if (!rax || (width != 1u && width != 2u && width != 4u)) return false;
    if (off >= 256u || (off & (width - 1u)) != 0) return false;

    unsigned reg = off & ~3u;
    unsigned shift = (off & 3u) * 8u;
    uint32_t mask = (width == 4u) ? 0xffffffffu : (width == 2u) ? 0xffffu : 0xffu;

    /* Virtual Intel PCH ISA bridge at 00:1f.0 when IGD passthrough is active. */
    if (guest_dev == 0x1fu && pt.igd_active) {
        if (!write) {
            uint32_t dv = vpch_read_dword(reg);
            uint32_t v = (dv >> shift) & mask;
            if (width == 4u) *rax = (uint64_t)v;
            else *rax = (*rax & ~(uint64_t)mask) | (uint64_t)v;
        }
        return true;
    }

    struct pci_pt_dev *d = find_by_guest_dev(guest_dev);
    if (!d) {
        if (!write) {
            uint64_t ones = (width == 4u) ? 0xffffffffULL : (width == 2u) ? 0xffffULL : 0xffULL;
            if (width == 4u) *rax = ones;
            else *rax = (*rax & ~ones) | ones;
        }
        return true;
    }

    if (!write) {
        uint32_t dv = vcfg_read_dword(d, reg);
        uint32_t v = (dv >> shift) & mask;
        if (width == 4u) *rax = (uint64_t)v;
        else *rax = (*rax & ~(uint64_t)mask) | (uint64_t)v;
    } else {
        uint32_t cur = vcfg_read_dword(d, reg);
        uint32_t wval = ((uint32_t)(*rax) & mask) << shift;
        uint32_t merged = (cur & ~(mask << shift)) | wval;
        vcfg_write_dword(d, reg, merged, mem, need_invept);
    }
    return true;
}

bool pci_pt_take_irq(uint8_t *guest_vec, uint8_t *guest_dest) {
    if (!pt.any_active) return false;
    uint32_t mask = __atomic_load_n(&pci_pt_irq_mask, __ATOMIC_ACQUIRE);
    if (!mask) return false;
    for (unsigned i = 0; i < PCI_PT_MAX_DEVS; i++) {
        uint32_t bit = 1u << i;
        if (!(mask & bit)) continue;
        if (!(__atomic_fetch_and(&pci_pt_irq_mask, ~bit, __ATOMIC_ACQ_REL) & bit))
            continue;
        struct pci_pt_dev *d = &pt.devs[i];
        if (!d->active || !d->guest_msi_en) continue;
        uint8_t vec = (uint8_t)(d->guest_msi_data & 0xffu);
        if (vec < 0x10u) continue;
        uint8_t dest_field = (uint8_t)((d->guest_msi_addr_lo >> 12) & 0xffu);
        uint8_t dest = dest_field;
        if (d->guest_msi_addr_lo & 4u) {
            if (dest_field & 1u) dest = 0u;
            else if (dest_field & 2u) dest = 1u;
            else if (dest_field & 4u) dest = 2u;
            else if (dest_field & 8u) dest = 3u;
            else dest = 0u;
        }
        if (guest_vec) *guest_vec = vec;
        if (guest_dest) *guest_dest = dest;
        d->delivered_irqs++;
        return true;
    }
    return false;
}

void pci_pt_log_status(void) {
    if (!pt.any_active) return;
    uint32_t cnts[4] = {pci_pt_irq_cnt0, pci_pt_irq_cnt1, pci_pt_irq_cnt2, pci_pt_irq_cnt3};
    for (unsigned i = 0; i < PCI_PT_MAX_DEVS; i++) {
        struct pci_pt_dev *d = &pt.devs[i];
        if (!d->active) continue;
        uint16_t pcmd = pci_r16(d->bus, d->dev, d->fn, 0x04u);
        uint16_t mctl = pci_r16(d->bus, d->dev, d->fn, (uint8_t)(d->phys_msi_cap + 2u));
        log_text("PCI_PT.STATUS slot="); log_hex(i);
        log_text(" irqs="); log_hex(cnts[i]);
        log_text(" delivered="); log_hex(d->delivered_irqs);
        log_text(" pcmd="); log_hex(pcmd);
        log_text(" mctl="); log_hex(mctl);
        log_text(" gmsi="); log_hex(d->guest_msi_en ? d->guest_msi_data : 0u);
        log_text("\n");
    }
    vtd_log_status();
}

bool pci_pt_quiesce_restart(void) {
    for (unsigned i=0;i<PCI_PT_MAX_DEVS;i++) {
        struct pci_pt_dev *d=&pt.devs[i];
        if (!d->active) continue;
        program_phys_msi(d,false);
        uint16_t cmd=pci_r16(d->bus,d->dev,d->fn,4);
        pci_w16(d->bus,d->dev,d->fn,4,(cmd | 0x400u) & ~4u);
        if (pci_r16(d->bus,d->dev,d->fn,4) & 4u) return false;
        uint8_t cap=find_cap(d->bus,d->dev,d->fn,0x10);
        if (cap) {
            unsigned poll=0;
            while (pci_r16(d->bus,d->dev,d->fn,cap+10u) & 0x20u) {
                if (++poll==5000000u) return false;
                __asm__ volatile("pause");
            }
        }
        d->guest_cmd &= ~4u;
        d->guest_msi_en=false;
        d->guest_msi_addr_lo=d->guest_msi_addr_hi=d->guest_msi_data=0;
        d->bar0_lo_probe=d->bar2_lo_probe=false;
    }
    pci_pt_irq_mask=0;
    return true;
}
void pci_pt_shutdown(void) {
    if (!pt.any_active) return;
    for (unsigned i = 0; i < PCI_PT_MAX_DEVS; i++) {
        if (pt.devs[i].active) {
            program_phys_msi(&pt.devs[i], false);
            pt.devs[i].active = false;
        }
    }
    vtd_disable();
    pt.any_active = false;
    pt.igd_active = false;
}
