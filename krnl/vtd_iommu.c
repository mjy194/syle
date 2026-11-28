#include "vtd_iommu.h"
#include "memory.h"
#include "paging.h"
#include <stddef.h>

extern bool fwb_kvm_environment(void);
extern void log_text(const char *);
extern void log_hex(uint64_t);

#define VTD_VER     0x00u
#define VTD_CAP     0x08u
#define VTD_ECAP    0x10u
#define VTD_GCMD    0x18u
#define VTD_GSTS    0x1cu
#define VTD_RTADDR  0x20u
#define VTD_CCMD    0x28u
#define VTD_FSTS    0x34u

#define GSTS_ONE_SHOT_MASK 0x96ffffffu

static struct {
    bool enabled;
    volatile uint8_t *regs;
    uint64_t reg_base;
    uint32_t iro;
} vtd;

static inline uint32_t vrd32(uint32_t off) {
    return *(volatile uint32_t *)(vtd.regs + off);
}
static inline uint64_t vrd64(uint32_t off) {
    uint64_t lo = *(volatile uint32_t *)(vtd.regs + off);
    uint64_t hi = *(volatile uint32_t *)(vtd.regs + off + 4u);
    return lo | (hi << 32);
}
static inline void vwr32(uint32_t off, uint32_t v) {
    *(volatile uint32_t *)(vtd.regs + off) = v;
}
static inline void vwr64(uint32_t off, uint64_t v) {
    *(volatile uint32_t *)(vtd.regs + off) = (uint32_t)v;
    *(volatile uint32_t *)(vtd.regs + off + 4u) = (uint32_t)(v >> 32);
}

static uint16_t u16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static uint32_t u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t u64(const uint8_t *p) {
    return (uint64_t)u32(p) | ((uint64_t)u32(p + 4) << 32);
}
static bool eq4(const uint8_t *p, const char *s) {
    return p[0] == (uint8_t)s[0] && p[1] == (uint8_t)s[1] &&
           p[2] == (uint8_t)s[2] && p[3] == (uint8_t)s[3];
}

static const uint8_t *phys_view(uint64_t pa) {
    return (const uint8_t *)paging_phys_to_virt(pa);
}

static uint64_t alloc_zero_page(uint64_t **va_out) {
    uint64_t pa = pmm_alloc_page();
    if (!pa) return 0;
    uint64_t *va = (uint64_t *)paging_phys_to_virt(pa);
    if (!va) { (void)pmm_free_page(pa); return 0; }
    for (unsigned i = 0; i < 512u; i++) va[i] = 0;
    *va_out = va;
    return pa;
}

/* Locate the ACPI DMAR table via RSDP -> XSDT/RSDT and return the DRHD register
 * base governing (bus, dev, fn): explicit Device Scope match preferred, else
 * INCLUDE_PCI_ALL (flags & 1) DRHD on segment 0. */
static uint64_t find_drhd_base(uint64_t rsdp_pa, uint8_t bus, uint8_t dev, uint8_t fn) {
    const uint8_t *rsdp = phys_view(rsdp_pa);
    if (!rsdp) return 0;
    uint64_t root_pa = u32(rsdp + 16);
    bool xsdt = false;
    if (rsdp[15] >= 2u) {
        uint64_t x = u64(rsdp + 24);
        if (x) { root_pa = x; xsdt = true; }
    }
    const uint8_t *root = phys_view(root_pa);
    if (!root || !eq4(root, xsdt ? "XSDT" : "RSDT")) return 0;
    uint32_t rlen = u32(root + 4);
    if (rlen < 36u || rlen > 65536u) return 0;
    unsigned width = xsdt ? 8u : 4u;

    const uint8_t *dmar = 0;
    uint32_t dmar_len = 0;
    for (uint32_t off = 36u; off + width <= rlen; off += width) {
        uint64_t ent = xsdt ? u64(root + off) : (uint64_t)u32(root + off);
        const uint8_t *t = phys_view(ent);
        if (!t) continue;
        if (eq4(t, "DMAR")) {
            dmar = t;
            dmar_len = u32(t + 4);
            break;
        }
    }
    if (!dmar || dmar_len < 48u || dmar_len > 65536u) return 0;

    uint64_t fallback_all = 0;
    for (uint32_t off = 48u; off + 4u <= dmar_len; ) {
        uint16_t type = u16(dmar + off);
        uint16_t slen = u16(dmar + off + 2u);
        if (slen < 4u || off + slen > dmar_len) break;
        if (type == 0u && slen >= 16u) { /* DRHD */
            uint8_t flags = dmar[off + 4u];
            uint16_t seg = u16(dmar + off + 6u);
            uint64_t base = u64(dmar + off + 8u);
            if (seg == 0u && base && !(base & 0xfffu)) {
                if (flags & 1u) {
                    if (!fallback_all) fallback_all = base;
                }
                /* Check Device Scope entries starting at offset 16 */
                for (uint32_t doff = 16u; doff + 8u <= slen; ) {
                    uint8_t dtype = dmar[off + doff];
                    uint8_t dlen = dmar[off + doff + 1u];
                    if (dlen < 6u || doff + dlen > slen) break;
                    uint8_t start_bus = dmar[off + doff + 5u];
                    if (dtype == 1u && dlen == 8u && start_bus == bus &&
                        dmar[off + doff + 6u] == dev && dmar[off + doff + 7u] == fn) {
                        return base;
                    }
                    doff += dlen;
                }
            }
        }
        off += slen;
    }
    return fallback_all;
}

static bool vtd_wait_gsts(uint32_t mask, uint32_t want) {
    for (unsigned i = 0; i < 5000000u; i++) {
        if ((vrd32(VTD_GSTS) & mask) == want) return true;
        __asm__ volatile("pause" ::: "memory");
    }
    return false;
}

static bool vtd_inv_context_and_iotlb(void) {
    /* Global Context-Cache Invalidation */
    vwr64(VTD_CCMD, (UINT64_C(1) << 63) | (UINT64_C(1) << 61));
    bool ok = false;
    for (unsigned i = 0; i < 5000000u; i++) {
        if (!(vrd64(VTD_CCMD) & (UINT64_C(1) << 63))) { ok = true; break; }
        __asm__ volatile("pause" ::: "memory");
    }
    if (!ok) return false;

    /* Global IOTLB Invalidation (IVT=1, IIRG=1 Global, DR=1, DW=1) */
    uint32_t iotlb_off = vtd.iro + 8u;
    vwr64(iotlb_off, (UINT64_C(1) << 63) | (UINT64_C(1) << 60) |
                     (UINT64_C(1) << 58) | (UINT64_C(1) << 57));
    for (unsigned i = 0; i < 5000000u; i++) {
        if (!(vrd64(iotlb_off) & (UINT64_C(1) << 63))) return true;
        __asm__ volatile("pause" ::: "memory");
    }
    return false;
}

/* Build a 3-level (39-bit) or 4-level (48-bit) VT-d Second-Level Page Table
 * covering mem->ram[] (4 GiB). */
static uint64_t build_slpt(const struct firmware_memory *mem, bool use_4level) {
    uint64_t *pml4 = 0, *pdpt = 0;
    uint64_t pml4_pa = 0;
    if (use_4level) {
        pml4_pa = alloc_zero_page(&pml4);
        if (!pml4_pa) return 0;
    }
    uint64_t pdpt_pa = alloc_zero_page(&pdpt);
    if (!pdpt_pa) return 0;
    if (use_4level) pml4[0] = pdpt_pa | 3u;

    uint64_t *pds[8] = {0};
    for (unsigned i = 0; i < FWM_RAM_TABLES; i++) {
        uint64_t base_gpa = fwm_page_gpa(i * 512u);
        unsigned pdpt_idx = (unsigned)((base_gpa >> 30) & 511u);
        unsigned pd_idx = (unsigned)((base_gpa >> 21) & 511u);
        if (pdpt_idx >= 8u) return 0;
        if (!pds[pdpt_idx]) {
            uint64_t pd_pa = alloc_zero_page(&pds[pdpt_idx]);
            if (!pd_pa) return 0;
            pdpt[pdpt_idx] = pd_pa | 3u;
        }
        uint64_t *pt = 0;
        uint64_t pt_pa = alloc_zero_page(&pt);
        if (!pt_pa) return 0;
        pds[pdpt_idx][pd_idx] = pt_pa | 3u;
        for (unsigned j = 0; j < 512u; j++) {
            pt[j] = mem->ram[i * 512u + j] | 3u; /* Read | Write */
        }
    }
    return use_4level ? pml4_pa : pdpt_pa;
}

bool vtd_init_for_devices(uint64_t acpi_rsdp, const struct vtd_bdf *devs,
                          unsigned count, const struct firmware_memory *mem) {
    if (vtd.enabled || !acpi_rsdp || !devs || !count || !mem || !mem->prepared || fwb_kvm_environment())
        return false;

    uint64_t base = find_drhd_base(acpi_rsdp, devs[0].bus, devs[0].dev, devs[0].fn);
    if (!base) {
        log_text("VTD.NO_DRHD\n");
        return false;
    }
    volatile uint8_t *regs = (volatile uint8_t *)paging_map_mmio(base, 4096u);
    if (!regs) {
        log_text("VTD.MAP_FAIL base="); log_hex(base);
        return false;
    }
    vtd.regs = regs;
    vtd.reg_base = base;

    uint64_t cap = vrd64(VTD_CAP);
    uint64_t ecap = vrd64(VTD_ECAP);
    vtd.iro = (uint32_t)(((ecap >> 8) & 0x3ffu) * 16u);
    log_text("VTD.DRHD base="); log_hex(base);
    log_text(" cap="); log_hex(cap);
    log_text(" ecap="); log_hex(ecap);

    /* Support 4-level (48-bit, SAGAW bit 10) or 3-level (39-bit, SAGAW bit 9),
     * plus Pass-Through (ECAP bit 6) for all non-passthrough devices. */
    bool use_4level = (cap & (UINT64_C(1) << 10)) != 0;
    bool use_3level = (cap & (UINT64_C(1) << 9)) != 0;
    if ((!use_4level && !use_3level) || !(ecap & (UINT64_C(1) << 6))) {
        log_text("VTD.UNSUPPORTED_CAPS\n");
        return false;
    }
    uint64_t aw_code = use_4level ? 2u : 1u;

    uint64_t slpt_pa = build_slpt(mem, use_4level);
    if (!slpt_pa) {
        log_text("VTD.SLPT_ALLOC_FAIL\n");
        return false;
    }

    uint64_t *root_tbl = 0, *ctx_target = 0, *ctx_pt = 0;
    uint64_t root_pa = alloc_zero_page(&root_tbl);
    uint64_t ctx_target_pa = alloc_zero_page(&ctx_target);
    uint64_t ctx_pt_pa = alloc_zero_page(&ctx_pt);
    if (!root_pa || !ctx_target_pa || !ctx_pt_pa) return false;

    /* Pass-through context table for all non-target buses and non-target devfns. */
    for (unsigned d = 0; d < 256u; d++) {
        ctx_pt[d * 2u] = (UINT64_C(2) << 2) | 1u;           /* P=1, T=2 (Pass-Through) */
        ctx_pt[d * 2u + 1u] = (UINT64_C(2) << 8) | aw_code; /* DID=2, AW */
        ctx_target[d * 2u] = (UINT64_C(2) << 2) | 1u;
        ctx_target[d * 2u + 1u] = (UINT64_C(2) << 8) | aw_code;
    }

    /* Target devices (bus 0:dev.fn) use SLPT mapping guest 4 GiB RAM. */
    for (unsigned i = 0; i < count; i++) {
        if (devs[i].bus != 0u) continue;
        unsigned devfn = ((unsigned)devs[i].dev << 3) | (unsigned)devs[i].fn;
        ctx_target[devfn * 2u] = (slpt_pa & ~UINT64_C(0xfff)) | 1u; /* P=1, T=0 */
        ctx_target[devfn * 2u + 1u] = (UINT64_C(1) << 8) | aw_code; /* DID=1, AW */
    }

    for (unsigned b = 0; b < 256u; b++) {
        uint64_t cpa = (b == 0u) ? ctx_target_pa : ctx_pt_pa;
        root_tbl[b * 2u] = (cpa & ~UINT64_C(0xfff)) | 1u;
        root_tbl[b * 2u + 1u] = 0;
    }

    /* Flush all VT-d tables to DRAM for non-coherent IOMMU units (ECAP.C==0). */
    __asm__ volatile("mfence; wbinvd; mfence" ::: "memory");

    /* If firmware left DMA translation or Queued Invalidation active, disable them. */
    uint32_t gsts = vrd32(VTD_GSTS);
    if (gsts & (1u << 31)) {
        vwr32(VTD_GCMD, (gsts & GSTS_ONE_SHOT_MASK) & ~(1u << 31));
        if (!vtd_wait_gsts(1u << 31, 0)) return false;
        gsts = vrd32(VTD_GSTS);
    }
    if (gsts & (1u << 26)) {
        vwr32(VTD_GCMD, (gsts & GSTS_ONE_SHOT_MASK) & ~(1u << 26));
        if (!vtd_wait_gsts(1u << 26, 0)) return false;
        gsts = vrd32(VTD_GSTS);
    }
    if (cap & (UINT64_C(1) << 4)) { /* RWBF */
        vwr32(VTD_GCMD, (gsts & GSTS_ONE_SHOT_MASK) | (1u << 27));
        if (!vtd_wait_gsts(1u << 27, 0)) return false;
    }

    /* Set Root Table Pointer (Legacy mode) */
    vwr64(VTD_RTADDR, root_pa);
    gsts = vrd32(VTD_GSTS);
    vwr32(VTD_GCMD, (gsts & GSTS_ONE_SHOT_MASK) | (1u << 30));
    if (!vtd_wait_gsts(1u << 30, 1u << 30)) return false;

    if (!vtd_inv_context_and_iotlb()) return false;

    /* Enable DMA Remapping (TE=1) */
    gsts = vrd32(VTD_GSTS);
    vwr32(VTD_GCMD, (gsts & GSTS_ONE_SHOT_MASK) | (1u << 31));
    if (!vtd_wait_gsts(1u << 31, 1u << 31)) return false;

    vtd.enabled = true;
    log_text("VTD.ENABLED slpt="); log_hex(slpt_pa);
    return true;
}

void vtd_disable(void) {
    if (!vtd.enabled || !vtd.regs) return;
    uint32_t gsts = vrd32(VTD_GSTS);
    vwr32(VTD_GCMD, (gsts & GSTS_ONE_SHOT_MASK) & ~(1u << 31));
    (void)vtd_wait_gsts(1u << 31, 0);
    vtd.enabled = false;
}

bool vtd_active(void) { return vtd.enabled; }

void vtd_log_status(void) {
    if (!vtd.regs) return;
    uint64_t cap = vrd64(VTD_CAP);
    uint32_t gsts = vrd32(VTD_GSTS);
    uint32_t fsts = vrd32(VTD_FSTS);
    uint32_t fro = (uint32_t)(((cap >> 24) & 0x3ffu) * 16u);
    uint64_t frcd_lo = vrd64(fro);
    uint64_t frcd_hi = vrd64(fro + 8u);
    log_text("VTD.STATUS gsts="); log_hex(gsts);
    log_text(" fsts="); log_hex(fsts);
    log_text(" frcd_lo="); log_hex(frcd_lo);
    log_text(" frcd_hi="); log_hex(frcd_hi);
    log_text("\n");
}
