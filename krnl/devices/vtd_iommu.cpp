#include "vtd_iommu.h"
#include "pci_dma_scope.h"
#include "platform_policy.h"
#include "memory.h"
#include "../acpi/acpi.hpp"
#include "../paging/paging.h"
#include "../../include/krnl/mem.hpp"
#include <stddef.h>

extern "C" void log_text(const char *);
extern "C" void log_hex(uint64_t);

#define VTD_VER     0x00u
#define VTD_CAP     0x08u
#define VTD_ECAP    0x10u
#define VTD_GCMD    0x18u
#define VTD_GSTS    0x1cu
#define VTD_RTADDR  0x20u
#define VTD_CCMD    0x28u
#define VTD_FSTS    0x34u

#define GSTS_TE  (1u << 31)
#define GSTS_RTP (1u << 30)
#define GSTS_AFL (1u << 28)
#define GSTS_WBF (1u << 27)
#define GSTS_QI  (1u << 26)
#define GSTS_IR  (1u << 25)
#define GSTS_CFI (1u << 23)
#define GSTS_FOREIGN (GSTS_AFL | GSTS_QI | GSTS_IR | GSTS_WBF)
#define GSTS_BUSY (GSTS_FOREIGN | GSTS_TE)
/* Bits that are carried through a global command, not one-shot requests. */
#define GCMD_KEEP (GSTS_TE | GSTS_AFL | GSTS_QI | GSTS_IR | GSTS_CFI)
#define VTD_MAX_UNITS 4u
/* Two roots, eight PDs, 4096 PTs, plus per-unit roots/default context and
 * at most sixteen selected buses per unit. Bound before allocating. */
#define VTD_MAX_PAGES (2u+8u+4096u+VTD_MAX_UNITS*(2u+16u))

enum vtd_root_state { ROOT_UNTOUCHED, ROOT_INSTALL_PENDING, ROOT_INSTALLED, ROOT_RESTORE_PENDING };
struct vtd_unit {
    bool enabled, translation_requested;
    enum vtd_root_state root_state;
    uint64_t previous_root, our_root;
    volatile uint8_t *regs;
    uint64_t reg_base;
    uint32_t iro;
    unsigned bdf_count;
    uint16_t bdfs[16];
};

static struct {
    unsigned count;
    struct vtd_unit units[VTD_MAX_UNITS];
    unsigned page_count;
    uint64_t pages[VTD_MAX_PAGES];
} vtd;

static inline uint32_t vrd32(const struct vtd_unit *u, uint32_t off) {
    return *(volatile uint32_t *)(u->regs + off);
}
static inline uint64_t vrd64(const struct vtd_unit *u, uint32_t off) {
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
    return reinterpret_cast<const uint8_t *>(krnl::mem::view(krnl::mem::hpa{pa}).get());
}

static uint64_t alloc_zero_page(uint64_t **va_out) {
    if (vtd.page_count == VTD_MAX_PAGES) return 0;
    auto owned = krnl::mem::alloc();
    uint64_t pa = owned ? owned.pa.val : 0u;
    if (!pa) return 0;
    /* Record before mapping: mapping failure must not lose allocation ownership. */
    vtd.pages[vtd.page_count++] = pa;
    uint64_t *va = reinterpret_cast<uint64_t *>(krnl::mem::view(krnl::mem::hpa{pa}).get());
    if (!va) return 0;
    for (unsigned i = 0; i < 512u; i++) va[i] = 0;
    *va_out = va;
    return pa;
}
static bool release_pages(void) {
    while (vtd.page_count) {
        unsigned last = vtd.page_count - 1;
        if (!krnl::mem::free(krnl::mem::hpa{vtd.pages[last]})) return false;
        vtd.pages[last] = 0;
        vtd.page_count = last;
    }
    return true;
}

static uint32_t config_read(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) noexcept {
    uint32_t address = 0x80000000u | ((uint32_t)bus << 16) | (dev << 11) | (fn << 8) | (off & 0xfcu);
    uint32_t value;
    __asm__ volatile("outl %0, %1" : : "a"(address), "Nd"((uint16_t)0xcf8));
    __asm__ volatile("inl %1, %0" : "=a"(value) : "Nd"((uint16_t)0xcfc));
    return value;
}

static uint64_t find_drhd_base(uint64_t rsdp_pa, uint8_t bus, uint8_t dev, uint8_t fn) {
    if (rsdp_pa == 0u)
        return krnl::acpi::find_drhd(0u, bus, dev, fn, config_read);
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

    /* Firmware may continue DMA into RMRR memory. Until that memory is
     * represented in the guest domain, keep affected functions on host. */
    for (uint32_t off = 48u; off + 4u <= dmar_len; ) {
        uint16_t type = u16(dmar + off), len = u16(dmar + off + 2u);
        if (len < 4u || off + len > dmar_len) return 0;
        if (type == 1u && len >= 24u && u16(dmar + off + 6u) == 0u) {
            for (uint32_t p = 24u; p + 6u <= len; ) {
                uint8_t n = dmar[off + p + 1u];
                if (n < 8u || p + n > len) return 0;
                if (pci_scope_matches(config_read, dmar + off + p, bus, dev, fn)) return 0;
                p += n;
            }
        }
        off += len;
    }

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
                    if ((dtype == 1u || dtype == 2u) &&
                        pci_scope_matches(config_read, dmar + off + doff, bus, dev, fn)) return base;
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

static bool vtd_bdf_matches(const struct vtd_unit *u, uint16_t bdf) {
    if (bdf == 0xffffu) return true;
    for (unsigned i=0;i<u->bdf_count;i++)
        if (u->bdfs[i] == bdf) return true;
    return false;
}

static bool vtd_has_no_hardware_state(const struct vtd_unit *u) {
    /* The root is untouched either before publication or after verified
     * restore/invalidation. Anything partially installed or stopping is live. */
    return u->root_state==ROOT_UNTOUCHED && !u->translation_requested && !u->enabled;
}

static bool vtd_translation_ready(const struct vtd_unit *u) {
    return u->regs && u->enabled && u->translation_requested && u->root_state==ROOT_INSTALLED &&
           (vrd32(u,VTD_GSTS)&GSTS_BUSY)==GSTS_TE && vrd64(u,VTD_RTADDR)==u->our_root;
}

static bool vtd_inv_idle(struct vtd_unit *u) {
    const uint64_t busy = UINT64_C(1) << 63;
    return !(vrd64(u, VTD_CCMD) & busy) && !(vrd64(u, u->iro+8u) & busy);
}

static bool vtd_inv_context_and_iotlb(struct vtd_unit *u) {
    const uint32_t wanted = u->enabled ? GSTS_TE : 0u;
    const uint64_t wanted_root = u->root_state==ROOT_RESTORE_PENDING ? u->previous_root : u->our_root;
    if ((vrd32(u,VTD_GSTS)&GSTS_BUSY) != wanted || vrd64(u,VTD_RTADDR)!=wanted_root ||
        !vtd_inv_idle(u)) return false;
    vwr64(u, VTD_CCMD, (UINT64_C(1) << 63) | (UINT64_C(1) << 61));
    bool ok = false;
    for (unsigned i = 0; i < 5000000u; i++) {
        if (!(vrd64(u, VTD_CCMD) & (UINT64_C(1) << 63))) { ok = true; break; }
        __asm__ volatile("pause" ::: "memory");
    }
    if (!ok || (vrd32(u,VTD_GSTS)&GSTS_BUSY)!=wanted ||
        vrd64(u,VTD_RTADDR)!=wanted_root) return false;

    uint32_t iotlb_off = u->iro + 8u;
    vwr64(u, iotlb_off, (UINT64_C(1) << 63) | (UINT64_C(1) << 60) |
                        (UINT64_C(1) << 58) | (UINT64_C(1) << 57));
    for (unsigned i = 0; i < 5000000u; i++) {
        if (!(vrd64(u, iotlb_off) & (UINT64_C(1) << 63)))
            return (vrd32(u,VTD_GSTS)&GSTS_BUSY)==wanted && vrd64(u,VTD_RTADDR)==wanted_root;
        __asm__ volatile("pause" ::: "memory");
    }
    return false;
}

static bool dma_ranges_valid(const struct host_dma_range *ranges,size_t count){
    const uint64_t limit=UINT64_C(8)<<30;
    uint64_t end=0;
    if(!ranges||!count||count>4096u)return false;
    for(size_t r=0;r<count;r++){
        const struct host_dma_range *v=&ranges[r];
        if(!v->pages||!v->page_count||(v->page_count&511u)||
           (v->iova&((UINT64_C(1)<<21)-1))||v->iova<end||v->iova>=limit||
           v->page_count>(limit-v->iova)/4096u)return false;
        end=v->iova+v->page_count*4096u;
        for(size_t p=0;p<v->page_count;p++)
            if(!v->pages[p]||(v->pages[p]&~UINT64_C(0x000ffffffffff000)))return false;
    }
    return true;
}
/* Build 4-level and 3-level roots over the same explicit DMA ranges. */
static bool build_slpt_shared(const struct host_dma_range *ranges, size_t range_count,
                              uint64_t *pml4_pa_out, uint64_t *pdpt_pa_out) {
    if(!dma_ranges_valid(ranges,range_count))return false;
    uint64_t *pml4 = 0, *pdpt = 0;
    uint64_t pml4_pa = alloc_zero_page(&pml4);
    uint64_t pdpt_pa = alloc_zero_page(&pdpt);
    if (!pml4_pa || !pdpt_pa) return false;
    pml4[0] = pdpt_pa | 3u;

    uint64_t *pds[8] = {0};
    for (size_t r = 0; r < range_count; r++) {
      for (size_t page = 0; page < ranges[r].page_count; page += 512u) {
        uint64_t base_gpa = ranges[r].iova + page * 4096u;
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
            pt[j] = ranges[r].pages[page + j] | 3u; /* Read | Write */
        }
    }
    }
    *pml4_pa_out = pml4_pa;
    *pdpt_pa_out = pdpt_pa;
    return true;
}

/* Read-only preflight after platform authorization, before any domain
 * allocation, programming, or teardown. Missing nested hardware fails here. */
static volatile uint8_t *probe_regs;
static uint64_t probe_base;
static bool probe_unit(uint64_t base, struct vtd_unit *u, uint64_t *cap_out) {
    if (!base || (base & 0xfffu) || base >= (UINT64_C(1) << 52) ||
        (probe_regs && base != probe_base)) return false;
    /* One explicitly selected BDF, with immutable firmware scope. Retain
     * one mapping so repeated capability gates do not create high aliases. */
    if (!probe_regs) {
        probe_regs = reinterpret_cast<volatile uint8_t *>(krnl::mem::pgt::mmio(base, 4096u, krnl::mem::pgt::cache::uc).get());
        if (!probe_regs) return false;
        probe_base = base;
    }
    u->regs = probe_regs;
    const uint32_t version = vrd32(u,VTD_VER);
    const uint64_t cap = vrd64(u,VTD_CAP), ecap = vrd64(u,VTD_ECAP);
    const uint32_t iro = (uint32_t)(((ecap >> 8) & 0x3ffu) * 16u);
    if (version == UINT32_MAX || !(version & 0xf0u) || cap == UINT64_MAX || ecap == UINT64_MAX ||
        !(cap & ((UINT64_C(1) << 10) | (UINT64_C(1) << 9))) ||
        !(ecap & (UINT64_C(1) << 6)) || iro < 0x40u || iro > 4096u-16u)
        return false;
    u->reg_base = base;
    u->iro = iro;
    if (cap_out) *cap_out = cap;
    return true;
}

static bool init_one_unit(struct vtd_unit *u, uint64_t base,
                          const struct host_dma_device *devs, const uint64_t *dev_bases, unsigned count,
                          uint64_t pml4_pa, uint64_t pdpt_pa) {
    uint64_t cap;
    if (!probe_unit(base,u,&cap) || (vrd32(u,VTD_GSTS) & GSTS_BUSY)) return false;
    log_text("VTD.DRHD base="); log_hex(base);
    log_text(" cap="); log_hex(cap);
    log_text(" ecap="); log_hex(vrd64(u,VTD_ECAP));

    const bool use_4level = (cap & (UINT64_C(1) << 10)) != 0;
    uint64_t aw_code = use_4level ? 2u : 1u;
    uint64_t slpt_pa = use_4level ? pml4_pa : pdpt_pa;

    /* Unassigned devices must retain host DMA access. */
    uint64_t *root_tbl = 0, *ctx_pt = 0;
    uint64_t root_pa = alloc_zero_page(&root_tbl);
    uint64_t ctx_pt_pa = alloc_zero_page(&ctx_pt);
    if (!root_pa || !ctx_pt_pa) return false;
    for (unsigned d = 0; d < 256u; d++) {
        ctx_pt[d * 2u] = (UINT64_C(2) << 2) | 1u;
        ctx_pt[d * 2u + 1u] = (UINT64_C(2) << 8) | aw_code;
    }
    for (unsigned b = 0; b < 256u; b++) {
        bool selected = false;
        for (unsigned i = 0; i < count; i++)
            if (dev_bases[i] == base && devs[i].bus == b) selected = true;
        uint64_t *ctx = ctx_pt;
        uint64_t cpa = ctx_pt_pa;
        if (selected) {
            cpa = alloc_zero_page(&ctx);
            if (!cpa) return false;
            for (unsigned j = 0; j < 512; j++) ctx[j] = ctx_pt[j];
            for (unsigned i = 0; i < count; i++) {
                if (dev_bases[i] != base || devs[i].bus != b) continue;
                unsigned devfn = ((unsigned)devs[i].dev << 3) | devs[i].fn;
                uint16_t packed = (uint16_t)(((uint16_t)devs[i].bus << 8) | devfn);
                bool recorded = false;
                for (unsigned k = 0; k < u->bdf_count; k++) {
                    if (u->bdfs[k] == packed) { recorded = true; break; }
                }
                if (!recorded && u->bdf_count < 16u)
                    u->bdfs[u->bdf_count++] = packed;
                ctx[devfn * 2u] = (slpt_pa & ~UINT64_C(0xfff)) | 1u;
                ctx[devfn * 2u + 1u] = (UINT64_C(1) << 8) | aw_code;
            }
        }
        root_tbl[b * 2u] = (cpa & ~UINT64_C(0xfff)) | 1u;
    }

    __asm__ volatile("mfence; wbinvd; mfence" ::: "memory");

    /* The allocation interval was read-only with respect to the unit.
     * Refuse any existing owners again at the first possible register write. */
    uint32_t gsts = vrd32(u, VTD_GSTS);
    if ((gsts & GSTS_BUSY) || !vtd_inv_idle(u)) return false;
    if (cap & (UINT64_C(1) << 4)) {
        gsts = vrd32(u, VTD_GSTS);
        if (gsts & GSTS_BUSY) return false;
        vwr32(u, VTD_GCMD, (gsts & GCMD_KEEP) | GSTS_WBF);
        if (!vtd_wait_gsts(u, GSTS_WBF, 0)) return false;
    }

    u->previous_root = vrd64(u, VTD_RTADDR);
    gsts = vrd32(u, VTD_GSTS);
    if (gsts & GSTS_BUSY) return false;
    u->our_root = root_pa;
    u->root_state = ROOT_INSTALL_PENDING;
    vwr64(u, VTD_RTADDR, root_pa);
    vwr32(u, VTD_GCMD, (gsts & GCMD_KEEP) | GSTS_RTP);
    if (!vtd_wait_gsts(u, GSTS_RTP, GSTS_RTP)) return false;
    u->root_state = ROOT_INSTALLED;

    if (!vtd_inv_context_and_iotlb(u)) return false;

    gsts = vrd32(u, VTD_GSTS);
    if ((gsts & GSTS_BUSY) || vrd64(u,VTD_RTADDR) != u->our_root) return false;
    /* A timed-out enable request is ours to stop; an observed TES alone is not. */
    u->translation_requested = true;
    vwr32(u, VTD_GCMD, (gsts & GCMD_KEEP) | GSTS_TE);
    if (!vtd_wait_gsts(u, GSTS_TE, GSTS_TE)) return false;

    u->enabled = true;
    log_text("VTD.ENABLED base="); log_hex(base);
    log_text(" slpt="); log_hex(slpt_pa);
    return true;
}

bool host_dma_device_supported(uint64_t rsdp, uint8_t bus, uint8_t dev, uint8_t fn) {
    if ((!rsdp && !krnl::acpi::ready()) || !krnl_platform_vtd_authorized(bus,dev,fn)) return false;
    const uint32_t bdf = ((uint32_t)bus<<8)|((uint32_t)dev<<3)|fn;
    const uint32_t id = config_read(bus,dev,fn,0);
    if ((id&0xffffu)==0xffffu || !(id&0xffffu)) return false;
    struct vtd_unit unit{};
    if (!probe_unit(find_drhd_base(rsdp,bus,dev,fn),&unit,0)) return false;
    for (unsigned i=0;i<vtd.count;i++){
        const struct vtd_unit *own=&vtd.units[i];
        if (own->reg_base==unit.reg_base && vtd_bdf_matches(own,(uint16_t)bdf))
            return vtd_translation_ready(own);
    }
    return !vtd.count && !vtd.page_count && !(vrd32(&unit,VTD_GSTS)&GSTS_BUSY);
}

bool host_dma_enable(uint64_t acpi_rsdp, const struct host_dma_device *devs,
                          unsigned count, const struct host_dma_range *ranges, size_t range_count) {
    if (vtd.count || vtd.page_count || (!acpi_rsdp && !krnl::acpi::ready()) || !devs || !count || count > 16u || !dma_ranges_valid(ranges, range_count))
        return false;

    uint64_t dev_bases[16];
    uint64_t unique_bases[VTD_MAX_UNITS];
    unsigned unique_count = 0;

    for (unsigned i = 0; i < count; i++) {
        if (!host_dma_device_supported(acpi_rsdp,devs[i].bus,devs[i].dev,devs[i].fn)) return false;
        uint64_t b = find_drhd_base(acpi_rsdp, devs[i].bus, devs[i].dev, devs[i].fn);
        dev_bases[i] = b;
        if (!b) return false;
        bool seen = false;
        for (unsigned j = 0; j < unique_count; j++) {
            if (unique_bases[j] == b) { seen = true; break; }
        }
        if (!seen) {
            if (unique_count == VTD_MAX_UNITS) return false;
            unique_bases[unique_count++] = b;
        }
    }
    if (!unique_count) {
        log_text("VTD.NO_DRHD\n");
        return false;
    }

    uint64_t pml4_pa = 0, pdpt_pa = 0;
    if (!build_slpt_shared(ranges, range_count, &pml4_pa, &pdpt_pa)) {
        log_text("VTD.SLPT_ALLOC_FAIL\n");
        return false;
    }

    for (unsigned u = 0; u < unique_count; u++) {
        struct vtd_unit *unit = &vtd.units[vtd.count++];
        *unit = {};
        if (!init_one_unit(unit, unique_bases[u],
                           devs, dev_bases, count, pml4_pa, pdpt_pa)) {
            /* Caller must quiesce devices before retryable teardown. */
            return false;
        }
    }
    return vtd.count > 0;
}

/* Unwind only writes this invocation actually issued. A late preflight
 * rejection has no owned hardware state. An unfinished root transition or
 * unexpected owner holds the software pages for a retry instead of freeing. */
static bool drop_owned_unit(struct vtd_unit *u) {
    if (u->root_state == ROOT_UNTOUCHED) return vtd_has_no_hardware_state(u);
    if (!u->regs) return false;
    const uint64_t expected = u->root_state == ROOT_RESTORE_PENDING ?
                              u->previous_root : u->our_root;
    uint32_t gsts = vrd32(u,VTD_GSTS);
    if ((gsts & GSTS_FOREIGN) || vrd64(u,VTD_RTADDR) != expected) return false;
    if (u->translation_requested) {
        vwr32(u,VTD_GCMD,(gsts & GCMD_KEEP) & ~GSTS_TE);
        if (!vtd_wait_gsts(u,GSTS_TE,0)) return false;
        u->translation_requested = false;
        u->enabled = false;
    } else if (gsts & GSTS_TE) return false;

    if (u->root_state == ROOT_INSTALL_PENDING) {
        if (!vtd_wait_gsts(u,GSTS_RTP,GSTS_RTP)) return false;
        u->root_state = ROOT_INSTALLED;
    }
    if (u->root_state == ROOT_INSTALLED) {
        if (!vtd_inv_idle(u) || vrd64(u,VTD_RTADDR) != u->our_root) return false;
        gsts = vrd32(u,VTD_GSTS);
        if (gsts & GSTS_BUSY) return false;
        u->root_state = ROOT_RESTORE_PENDING;
        vwr64(u,VTD_RTADDR,u->previous_root);
        vwr32(u,VTD_GCMD,(gsts & GCMD_KEEP) | GSTS_RTP);
    }
    if (!vtd_wait_gsts(u,GSTS_RTP,GSTS_RTP) ||
        (vrd32(u,VTD_GSTS) & GSTS_BUSY) || vrd64(u,VTD_RTADDR) != u->previous_root ||
        !vtd_inv_context_and_iotlb(u))
        return false;
    u->root_state = ROOT_UNTOUCHED;
    return true;
}

bool host_dma_disable(void) {
    bool stopped = true;
    for (unsigned i = 0; i < vtd.count; i++)
        if (!drop_owned_unit(&vtd.units[i])) stopped = false;
    if (!stopped) return false;
    if (!release_pages()) return false;
    vtd.count = 0;
    return true;
}

bool host_dma_active(void) { return vtd.count > 0 || vtd.page_count > 0; }

void host_dma_log_status(void) {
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

bool host_dma_flush_iotlb(uint16_t bdf) {
    for (unsigned i=0;i<vtd.count;i++){
        struct vtd_unit *u = &vtd.units[i];
        if (!vtd_bdf_matches(u,bdf)) continue;
        if (vtd_has_no_hardware_state(u)) continue;
        if (!vtd_translation_ready(u) || !vtd_inv_context_and_iotlb(u))
            return false;
    }
    return true;
}

namespace krnl::mem::dma {

    bool supported(bdf dev) noexcept {
        return host_dma_device_supported(0u, dev.bus, dev.dev, dev.fn);
    }

    bool active() noexcept {
        return host_dma_active();
    }

    bool dom::open(const bdf *devs, uint32_t dev_cnt, const range *ranges, size_t range_cnt) noexcept {
        if (_open || !devs || dev_cnt == 0u || dev_cnt > 16u || !ranges || range_cnt == 0u || range_cnt > 16u)
            return false;
        host_dma_device c_devs[16]{};
        for (uint32_t i = 0u; i < dev_cnt; ++i)
            c_devs[i] = {devs[i].bus, devs[i].dev, devs[i].fn};
        host_dma_range c_ranges[16]{};
        for (size_t i = 0u; i < range_cnt; ++i)
            c_ranges[i] = {ranges[i].iova, ranges[i].pages, ranges[i].cnt};
        if (!host_dma_enable(0u, c_devs, dev_cnt, c_ranges, range_cnt))
            return false;
        _open = true;
        return true;
    }

    bool dom::flush(uint16_t packed_bdf) noexcept {
        return _open && host_dma_flush_iotlb(packed_bdf);
    }

    bool dom::close() noexcept {
        if (!_open)
            return true;
        if (!host_dma_disable())
            return false;
        _open = false;
        return true;
    }

}  // namespace krnl::mem::dma
