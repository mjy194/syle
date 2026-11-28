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
#define VTD_MAX_UNITS 4u

struct vtd_unit {
    bool enabled;
    volatile uint8_t *regs;
    uint64_t reg_base;
    uint32_t iro;
};

static struct {
    unsigned count;
    struct vtd_unit units[VTD_MAX_UNITS];
} vtd;

static inline uint32_t vrd32(struct vtd_unit *u, uint32_t off) {
    return *(volatile uint32_t *)(u->regs + off);
}
static inline uint64_t vrd64(struct vtd_unit *u, uint32_t off) {
    uint64_t lo = *(volatile uint32_t *)(u->regs + off);
    uint64_t hi = *(volatile uint32_t *)(u->regs + off + 4u);
    return lo | (hi << 32);
}
static inline void vwr32(struct vtd_unit *u, uint32_t off, uint32_t v) {
    *(volatile uint32_t *)(u->regs + off) = v;
}
static inline void vwr64(struct vtd_unit *u, uint32_t off, uint64_t v) {
    *(volatile uint32_t *)(u->regs + off) = (uint32_t)v;
    *(volatile uint32_t *)(u->regs + off + 4u) = (uint32_t)(v >> 32);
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

static bool vtd_wait_gsts(struct vtd_unit *u, uint32_t mask, uint32_t want) {
    for (unsigned i = 0; i < 5000000u; i++) {
        if ((vrd32(u, VTD_GSTS) & mask) == want) return true;
        __asm__ volatile("pause" ::: "memory");
    }
    return false;
}

static bool vtd_inv_context_and_iotlb(struct vtd_unit *u) {
    vwr64(u, VTD_CCMD, (UINT64_C(1) << 63) | (UINT64_C(1) << 61));
    bool ok = false;
    for (unsigned i = 0; i < 5000000u; i++) {
        if (!(vrd64(u, VTD_CCMD) & (UINT64_C(1) << 63))) { ok = true; break; }
        __asm__ volatile("pause" ::: "memory");
    }
    if (!ok) return false;

    uint32_t iotlb_off = u->iro + 8u;
    vwr64(u, iotlb_off, (UINT64_C(1) << 63) | (UINT64_C(1) << 60) |
                        (UINT64_C(1) << 58) | (UINT64_C(1) << 57));
    for (unsigned i = 0; i < 5000000u; i++) {
        if (!(vrd64(u, iotlb_off) & (UINT64_C(1) << 63))) return true;
        __asm__ volatile("pause" ::: "memory");
    }
    return false;
}

/* Build both 4-level (pml4_pa) and 3-level (pdpt_pa) roots sharing the same
 * guest 4 GiB RAM page tables so dmar0 (39-bit or 48-bit) and dmar1 can share it. */
static bool build_slpt_shared(const struct firmware_memory *mem,
                              uint64_t *pml4_pa_out, uint64_t *pdpt_pa_out) {
    uint64_t *pml4 = 0, *pdpt = 0;
    uint64_t pml4_pa = alloc_zero_page(&pml4);
    uint64_t pdpt_pa = alloc_zero_page(&pdpt);
    if (!pml4_pa || !pdpt_pa) return false;
    pml4[0] = pdpt_pa | 3u;

    uint64_t *pds[8] = {0};
    for (unsigned i = 0; i < FWM_RAM_TABLES; i++) {
        uint64_t base_gpa = fwm_page_gpa(i * 512u);
        unsigned pdpt_idx = (unsigned)((base_gpa >> 30) & 511u);
        unsigned pd_idx = (unsigned)((base_gpa >> 21) & 511u);
        if (pdpt_idx >= 8u) return false;
        if (!pds[pdpt_idx]) {
            uint64_t pd_pa = alloc_zero_page(&pds[pdpt_idx]);
            if (!pd_pa) return false;
            pdpt[pdpt_idx] = pd_pa | 3u;
        }
        uint64_t *pt = 0;
        uint64_t pt_pa = alloc_zero_page(&pt);
        if (!pt_pa) return false;
        pds[pdpt_idx][pd_idx] = pt_pa | 3u;
        for (unsigned j = 0; j < 512u; j++) {
            pt[j] = mem->ram[i * 512u + j] | 3u; /* Read | Write */
        }
    }
    *pml4_pa_out = pml4_pa;
    *pdpt_pa_out = pdpt_pa;
    return true;
}

static bool init_one_unit(struct vtd_unit *u, uint64_t base,
                          const struct vtd_bdf *devs, const uint64_t *dev_bases, unsigned count,
                          uint64_t pml4_pa, uint64_t pdpt_pa) {
    volatile uint8_t *regs = (volatile uint8_t *)paging_map_mmio(base, 4096u);
    if (!regs) {
        log_text("VTD.MAP_FAIL base="); log_hex(base);
        return false;
    }
    u->regs = regs;
    u->reg_base = base;

    uint64_t cap = vrd64(u, VTD_CAP);
    uint64_t ecap = vrd64(u, VTD_ECAP);
    u->iro = (uint32_t)(((ecap >> 8) & 0x3ffu) * 16u);
    log_text("VTD.DRHD base="); log_hex(base);
    log_text(" cap="); log_hex(cap);
    log_text(" ecap="); log_hex(ecap);

    bool use_4level = (cap & (UINT64_C(1) << 10)) != 0;
    bool use_3level = (cap & (UINT64_C(1) << 9)) != 0;
    bool has_pt = (ecap & (UINT64_C(1) << 6)) != 0;
    if (!use_4level && !use_3level) {
        log_text("VTD.UNSUPPORTED_SAGAW\n");
        return false;
    }
    uint64_t aw_code = use_4level ? 2u : 1u;
    uint64_t slpt_pa = use_4level ? pml4_pa : pdpt_pa;

    uint64_t *root_tbl = 0, *ctx_target = 0, *ctx_pt = 0;
    uint64_t root_pa = alloc_zero_page(&root_tbl);
    uint64_t ctx_target_pa = alloc_zero_page(&ctx_target);
    uint64_t ctx_pt_pa = alloc_zero_page(&ctx_pt);
    if (!root_pa || !ctx_target_pa || !ctx_pt_pa) return false;

    for (unsigned d = 0; d < 256u; d++) {
        if (has_pt) {
            ctx_pt[d * 2u] = (UINT64_C(2) << 2) | 1u;
            ctx_pt[d * 2u + 1u] = (UINT64_C(2) << 8) | aw_code;
            ctx_target[d * 2u] = (UINT64_C(2) << 2) | 1u;
            ctx_target[d * 2u + 1u] = (UINT64_C(2) << 8) | aw_code;
        }
    }

    for (unsigned i = 0; i < count; i++) {
        if (dev_bases[i] != base || devs[i].bus != 0u) continue;
        unsigned devfn = ((unsigned)devs[i].dev << 3) | (unsigned)devs[i].fn;
        ctx_target[devfn * 2u] = (slpt_pa & ~UINT64_C(0xfff)) | 1u; /* P=1, T=0 */
        ctx_target[devfn * 2u + 1u] = (UINT64_C(1) << 8) | aw_code; /* DID=1, AW */
    }

    for (unsigned b = 0; b < 256u; b++) {
        uint64_t cpa = (b == 0u) ? ctx_target_pa : ctx_pt_pa;
        root_tbl[b * 2u] = (cpa & ~UINT64_C(0xfff)) | 1u;
        root_tbl[b * 2u + 1u] = 0;
    }

    __asm__ volatile("mfence; wbinvd; mfence" ::: "memory");

    uint32_t gsts = vrd32(u, VTD_GSTS);
    if (gsts & (1u << 31)) {
        vwr32(u, VTD_GCMD, (gsts & GSTS_ONE_SHOT_MASK) & ~(1u << 31));
        if (!vtd_wait_gsts(u, 1u << 31, 0)) return false;
        gsts = vrd32(u, VTD_GSTS);
    }
    if (gsts & (1u << 26)) {
        vwr32(u, VTD_GCMD, (gsts & GSTS_ONE_SHOT_MASK) & ~(1u << 26));
        if (!vtd_wait_gsts(u, 1u << 26, 0)) return false;
        gsts = vrd32(u, VTD_GSTS);
    }
    if (cap & (UINT64_C(1) << 4)) {
        vwr32(u, VTD_GCMD, (gsts & GSTS_ONE_SHOT_MASK) | (1u << 27));
        if (!vtd_wait_gsts(u, 1u << 27, 0)) return false;
    }

    vwr64(u, VTD_RTADDR, root_pa);
    gsts = vrd32(u, VTD_GSTS);
    vwr32(u, VTD_GCMD, (gsts & GSTS_ONE_SHOT_MASK) | (1u << 30));
    if (!vtd_wait_gsts(u, 1u << 30, 1u << 30)) return false;

    if (!vtd_inv_context_and_iotlb(u)) return false;

    gsts = vrd32(u, VTD_GSTS);
    vwr32(u, VTD_GCMD, (gsts & GSTS_ONE_SHOT_MASK) | (1u << 31));
    if (!vtd_wait_gsts(u, 1u << 31, 1u << 31)) return false;

    u->enabled = true;
    log_text("VTD.ENABLED base="); log_hex(base);
    log_text(" slpt="); log_hex(slpt_pa);
    return true;
}

bool vtd_init_for_devices(uint64_t acpi_rsdp, const struct vtd_bdf *devs,
                          unsigned count, const struct firmware_memory *mem) {
    if (vtd.count || !acpi_rsdp || !devs || !count || count > 16u || !mem || !mem->prepared || fwb_kvm_environment())
        return false;

    uint64_t dev_bases[16];
    uint64_t unique_bases[VTD_MAX_UNITS];
    unsigned unique_count = 0;

    for (unsigned i = 0; i < count; i++) {
        uint64_t b = find_drhd_base(acpi_rsdp, devs[i].bus, devs[i].dev, devs[i].fn);
        dev_bases[i] = b;
        if (!b) continue;
        bool seen = false;
        for (unsigned j = 0; j < unique_count; j++) {
            if (unique_bases[j] == b) { seen = true; break; }
        }
        if (!seen && unique_count < VTD_MAX_UNITS)
            unique_bases[unique_count++] = b;
    }
    if (!unique_count) {
        log_text("VTD.NO_DRHD\n");
        return false;
    }

    uint64_t pml4_pa = 0, pdpt_pa = 0;
    if (!build_slpt_shared(mem, &pml4_pa, &pdpt_pa)) {
        log_text("VTD.SLPT_ALLOC_FAIL\n");
        return false;
    }

    for (unsigned u = 0; u < unique_count; u++) {
        if (!init_one_unit(&vtd.units[vtd.count], unique_bases[u],
                           devs, dev_bases, count, pml4_pa, pdpt_pa)) {
            vtd_disable();
            return false;
        }
        vtd.count++;
    }
    return vtd.count > 0;
}

void vtd_disable(void) {
    for (unsigned i = 0; i < vtd.count; i++) {
        struct vtd_unit *u = &vtd.units[i];
        if (!u->enabled || !u->regs) continue;
        uint32_t gsts = vrd32(u, VTD_GSTS);
        vwr32(u, VTD_GCMD, (gsts & GSTS_ONE_SHOT_MASK) & ~(1u << 31));
        (void)vtd_wait_gsts(u, 1u << 31, 0);
        u->enabled = false;
    }
    vtd.count = 0;
}

bool vtd_active(void) { return vtd.count > 0; }

void vtd_log_status(void) {
    for (unsigned i = 0; i < vtd.count; i++) {
        struct vtd_unit *u = &vtd.units[i];
        if (!u->regs) continue;
        uint64_t cap = vrd64(u, VTD_CAP);
        uint32_t gsts = vrd32(u, VTD_GSTS);
        uint32_t fsts = vrd32(u, VTD_FSTS);
        uint32_t fro = (uint32_t)(((cap >> 24) & 0x3ffu) * 16u);
        uint64_t frcd_lo = vrd64(u, fro);
        uint64_t frcd_hi = vrd64(u, fro + 8u);
        log_text("VTD.STATUS base="); log_hex(u->reg_base);
        log_text(" gsts="); log_hex(gsts);
        log_text(" fsts="); log_hex(fsts);
        log_text(" frcd_lo="); log_hex(frcd_lo);
        log_text(" frcd_hi="); log_hex(frcd_hi);
        log_text("\n");
    }
}
