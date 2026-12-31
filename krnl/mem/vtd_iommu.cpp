#include "../../include/krnl/mem.hpp"
#include "../../include/krnl/diag.hpp"
#include "../acpi/acpi.hpp"
#include "../sync/pci_cfg.hpp"
#include <cstddef>
#include <cstdint>

#ifndef SYLE_PLATFORM_BLOCK_TRANSPORT
#define SYLE_PLATFORM_BLOCK_TRANSPORT 0u
#endif
#ifndef SYLE_PLATFORM_BLOCK_BDF
#define SYLE_PLATFORM_BLOCK_BDF 0x10000u
#endif
#ifndef SYLE_PLATFORM_IOMMU_BDF
#define SYLE_PLATFORM_IOMMU_BDF 0x10000u
#endif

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
#define VTD_MAX_DOMAINS 8u
#define VTD_MAX_AUTH_BDFS 32u
#define VTD_MAX_UNIT_BUSES 16u
#define VTD_MAX_UNIT_PAGES (2u + VTD_MAX_UNIT_BUSES)
#define VTD_MAX_SLPT_PAGES (2u + 8u + 4096u)
#define VTD_PASSTHROUGH_DID 2u
#define VTD_FIRST_DOMAIN_DID 3u

enum vtd_root_state { ROOT_UNTOUCHED, ROOT_INSTALL_PENDING, ROOT_INSTALLED, ROOT_RESTORE_PENDING };

struct vtd_bus_ctx {
    bool used;
    uint8_t bus;
    uint64_t pa;
    uint64_t *va;
    uint16_t dev_refs;
};

struct vtd_unit {
    bool enabled, translation_requested;
    enum vtd_root_state root_state;
    uint64_t previous_root, our_root;
    volatile uint8_t *regs;
    uint64_t reg_base;
    uint32_t iro;
    unsigned bdf_count;
    uint16_t bdfs[16];
    uint64_t cap;
    uint64_t aw_code;
    bool use_4level;
    uint64_t *root_tbl;
    uint64_t ctx_pt_pa;
    uint64_t *ctx_pt;
    struct vtd_bus_ctx buses[VTD_MAX_UNIT_BUSES];
    unsigned active_domains;
    unsigned page_count;
    uint64_t pages[VTD_MAX_UNIT_PAGES];
};

struct vtd_domain {
    bool active;
    bool closing;
    uint16_t did;
    uint64_t pml4_pa;
    uint64_t pdpt_pa;
    unsigned bdf_count;
    uint16_t bdfs[16];
    uint8_t bdf_units[16];
    unsigned unit_count;
    uint8_t unit_indices[VTD_MAX_UNITS];
    unsigned slpt_page_count;
    uint64_t slpt_pages[VTD_MAX_SLPT_PAGES];
};

struct vtd_drhd_mapping {
    uint64_t base;
    volatile uint8_t *regs;
};

struct vtd_page_bucket {
    uint64_t *pages;
    unsigned *count;
    unsigned cap;
};

static constinit krnl::sync::irq_spinlock<krnl::sync::lock_rank::vtd> g_vtd_lock{};

static struct {
    unsigned count;
    struct vtd_unit units[VTD_MAX_UNITS];
    struct vtd_domain domains[VTD_MAX_DOMAINS];
    struct vtd_drhd_mapping mappings[VTD_MAX_UNITS];
    unsigned mapping_count;
    uint16_t auth_bdfs[VTD_MAX_AUTH_BDFS];
    unsigned auth_count;
    uint16_t legacy_slot;
    bool legacy_open;
    struct vtd_page_bucket alloc_bucket;
} vtd;

#ifdef SYLE_VTD_HOST_TEST
using vtd_test_cfg_rd_fn = uint32_t (*)(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) noexcept;
using vtd_test_reg_wr32_fn = void (*)(uint64_t base, uint32_t off, uint32_t val) noexcept;
using vtd_test_reg_wr64_fn = void (*)(uint64_t base, uint32_t off, uint64_t val) noexcept;
static vtd_test_cfg_rd_fn g_vtd_test_cfg_rd{};
static vtd_test_reg_wr32_fn g_vtd_test_wr32{};
static vtd_test_reg_wr64_fn g_vtd_test_wr64{};
#endif

static bool vtd_platform_authorized_locked(unsigned bus, unsigned dev, unsigned fn) noexcept {
    if (bus > 255u || dev > 31u || fn > 7u)
        return false;
    const uint16_t packed = static_cast<uint16_t>((bus << 8u) | (dev << 3u) | fn);
    if constexpr (SYLE_PLATFORM_BLOCK_TRANSPORT != 0u && SYLE_PLATFORM_BLOCK_BDF <= 0xffffu) {
        if (packed == static_cast<uint16_t>(SYLE_PLATFORM_BLOCK_BDF))
            return false;
    }
    if (krnl::acpi::ready() &&
        krnl::acpi::has_rmrr(0u, static_cast<uint8_t>(bus), static_cast<uint8_t>(dev), static_cast<uint8_t>(fn)))
        return false;
    for (unsigned i = 0u; i < vtd.auth_count; ++i) {
        if (vtd.auth_bdfs[i] == packed)
            return true;
    }
    if constexpr (SYLE_PLATFORM_IOMMU_BDF <= 0xffffu) {
        if (packed == static_cast<uint16_t>(SYLE_PLATFORM_IOMMU_BDF))
            return true;
    }
    return false;
}

static inline bool vtd_platform_authorized(unsigned bus, unsigned dev, unsigned fn) noexcept {
    krnl::sync::irq_lock_guard guard(g_vtd_lock);
    return vtd_platform_authorized_locked(bus, dev, fn);
}

static inline uint32_t vrd32(const struct vtd_unit *u, uint32_t off) {
    return *reinterpret_cast<const volatile uint32_t *>(u->regs + off);
}
static inline uint64_t vrd64(const struct vtd_unit *u, uint32_t off) {
    uint64_t lo = *reinterpret_cast<const volatile uint32_t *>(u->regs + off);
    uint64_t hi = *reinterpret_cast<const volatile uint32_t *>(u->regs + off + 4u);
    return lo | (hi << 32);
}
static inline void vwr32(struct vtd_unit *u, uint32_t off, uint32_t v) {
    *reinterpret_cast<volatile uint32_t *>(u->regs + off) = v;
#ifdef SYLE_VTD_HOST_TEST
    if (g_vtd_test_wr32)
        g_vtd_test_wr32(u->reg_base, off, v);
#endif
}
static inline void vwr64(struct vtd_unit *u, uint32_t off, uint64_t v) {
    *reinterpret_cast<volatile uint32_t *>(u->regs + off) = static_cast<uint32_t>(v);
    *reinterpret_cast<volatile uint32_t *>(u->regs + off + 4u) = static_cast<uint32_t>(v >> 32);
#ifdef SYLE_VTD_HOST_TEST
    if (g_vtd_test_wr64)
        g_vtd_test_wr64(u->reg_base, off, v);
#endif
}

static void vtd_flush_cpu_caches() noexcept {
#if SYLE_KRNL_BAREMETAL
    __asm__ volatile("mfence; wbinvd; mfence" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

static uint64_t alloc_zero_page(uint64_t **va_out) {
    if (!vtd.alloc_bucket.pages || !vtd.alloc_bucket.count || *vtd.alloc_bucket.count >= vtd.alloc_bucket.cap)
        return 0;
    auto owned = krnl::mem::alloc();
    uint64_t pa = owned ? owned.pa.val : 0u;
    if (!pa)
        return 0;
    /* Record before mapping: mapping failure must not lose allocation ownership. */
    vtd.alloc_bucket.pages[(*vtd.alloc_bucket.count)++] = pa;
    uint64_t *va = reinterpret_cast<uint64_t *>(krnl::mem::view(krnl::mem::hpa{pa}).get());
    if (!va)
        return 0;
    for (unsigned i = 0; i < 512u; i++)
        va[i] = 0;
    *va_out = va;
    return pa;
}

static bool release_page_list(uint64_t *pages, unsigned *count) noexcept {
    while (*count) {
        unsigned last = *count - 1u;
        if (!krnl::mem::free(krnl::mem::hpa{pages[last]}))
            return false;
        pages[last] = 0;
        *count = last;
    }
    return true;
}

static uint32_t config_read(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) noexcept {
#ifdef SYLE_VTD_HOST_TEST
    if (g_vtd_test_cfg_rd)
        return g_vtd_test_cfg_rd(bus, dev, fn, off);
#endif
    return krnl::sync::pci_legacy_rd32(bus, dev, fn, off);
}

static uint64_t find_drhd_base(uint8_t bus, uint8_t dev, uint8_t fn) noexcept {
    return krnl::acpi::find_drhd(0u, bus, dev, fn, config_read);
}

static bool vtd_wait_gsts(struct vtd_unit *u, uint32_t mask, uint32_t want) {
    for (unsigned i = 0; i < 5000000u; i++) {
        if ((vrd32(u, VTD_GSTS) & mask) == want)
            return true;
        krnl::sync::cpu_relax();
    }
    return false;
}

[[maybe_unused]] static bool vtd_bdf_matches(const struct vtd_unit *u, uint16_t bdf) {
    if (bdf == 0xffffu)
        return true;
    for (unsigned i = 0; i < u->bdf_count; i++)
        if (u->bdfs[i] == bdf)
            return true;
    return false;
}

static bool vtd_has_no_hardware_state(const struct vtd_unit *u) {
    /* The root is untouched either before publication or after verified
     * restore/invalidation. Anything partially installed or stopping is live. */
    return u->root_state == ROOT_UNTOUCHED && !u->translation_requested && !u->enabled;
}

static bool vtd_translation_ready(const struct vtd_unit *u) {
    return u->regs && u->enabled && u->translation_requested && u->root_state == ROOT_INSTALLED &&
           (vrd32(u, VTD_GSTS) & GSTS_BUSY) == GSTS_TE && vrd64(u, VTD_RTADDR) == u->our_root;
}

static bool vtd_inv_idle(struct vtd_unit *u) {
    const uint64_t busy = UINT64_C(1) << 63;
    return !(vrd64(u, VTD_CCMD) & busy) && !(vrd64(u, u->iro + 8u) & busy);
}

static bool vtd_inv_context_and_iotlb_did(struct vtd_unit *u, uint16_t did) {
    const uint32_t wanted = u->enabled ? GSTS_TE : 0u;
    const uint64_t wanted_root = u->root_state == ROOT_RESTORE_PENDING ? u->previous_root : u->our_root;
    if ((vrd32(u, VTD_GSTS) & GSTS_BUSY) != wanted || vrd64(u, VTD_RTADDR) != wanted_root || !vtd_inv_idle(u))
        return false;
    const uint64_t ccmd = (did == 0u) ? ((UINT64_C(1) << 63) | (UINT64_C(1) << 61))
                                      : ((UINT64_C(1) << 63) | (UINT64_C(2) << 61) | static_cast<uint64_t>(did));
    vwr64(u, VTD_CCMD, ccmd);
    bool ok = false;
    for (unsigned i = 0; i < 5000000u; i++) {
        if (!(vrd64(u, VTD_CCMD) & (UINT64_C(1) << 63))) {
            ok = true;
            break;
        }
        krnl::sync::cpu_relax();
    }
    if (!ok || (vrd32(u, VTD_GSTS) & GSTS_BUSY) != wanted || vrd64(u, VTD_RTADDR) != wanted_root)
        return false;

    const uint32_t iotlb_off = u->iro + 8u;
    const uint64_t iotlb_cmd =
        (did == 0u) ? ((UINT64_C(1) << 63) | (UINT64_C(1) << 60) | (UINT64_C(1) << 58) | (UINT64_C(1) << 57))
                    : ((UINT64_C(1) << 63) | (UINT64_C(2) << 60) | (UINT64_C(1) << 58) | (UINT64_C(1) << 57) |
                       (static_cast<uint64_t>(did) << 32));
    vwr64(u, iotlb_off, iotlb_cmd);
    for (unsigned i = 0; i < 5000000u; i++) {
        if (!(vrd64(u, iotlb_off) & (UINT64_C(1) << 63)))
            return (vrd32(u, VTD_GSTS) & GSTS_BUSY) == wanted && vrd64(u, VTD_RTADDR) == wanted_root;
        krnl::sync::cpu_relax();
    }
    return false;
}

static bool vtd_inv_context_and_iotlb(struct vtd_unit *u) {
    return vtd_inv_context_and_iotlb_did(u, 0u);
}

static bool dma_ranges_valid(const krnl::mem::dma::range *ranges, size_t count) {
    const uint64_t limit=UINT64_C(8)<<30;
    uint64_t end=0;
    if(!ranges||!count||count>4096u)return false;
    for(size_t r=0;r<count;r++){
        const krnl::mem::dma::range *v=&ranges[r];
        if((!v->pages && !v->page_at)||!v->cnt||(v->cnt&511u)||
           (v->iova&((UINT64_C(1)<<21)-1))||v->iova<end||v->iova>=limit||
           v->cnt>(limit-v->iova)/4096u)return false;
        end=v->iova+v->cnt*4096u;
        for(size_t p=0;p<v->cnt;p++){
            uint64_t pa = 0;
            if(!v->resolve(p, pa) || !pa || (pa & ~UINT64_C(0x000ffffffffff000))) return false;
        }
    }
    return true;
}
/* Build 4-level and 3-level roots over the same explicit DMA ranges. */
static bool build_slpt_shared(const krnl::mem::dma::range *ranges, size_t range_count,
                              uint64_t *pml4_pa_out, uint64_t *pdpt_pa_out) {
    if(!dma_ranges_valid(ranges,range_count))return false;
    uint64_t *pml4 = 0, *pdpt = 0;
    uint64_t pml4_pa = alloc_zero_page(&pml4);
    uint64_t pdpt_pa = alloc_zero_page(&pdpt);
    if (!pml4_pa || !pdpt_pa) return false;
    pml4[0] = pdpt_pa | 3u;

    uint64_t *pds[8] = {0};
    for (size_t r = 0; r < range_count; r++) {
      for (size_t page = 0; page < ranges[r].cnt; page += 512u) {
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
            uint64_t pa = 0;
            if (!ranges[r].resolve(page + j, pa))
                return false;
            pt[j] = pa | 3u; /* Read | Write */
        }
    }
    }
    *pml4_pa_out = pml4_pa;
    *pdpt_pa_out = pdpt_pa;
    return true;
}

static volatile uint8_t *map_drhd_regs_locked(uint64_t base) noexcept {
    for (unsigned i = 0u; i < vtd.mapping_count; ++i) {
        if (vtd.mappings[i].base == base)
            return vtd.mappings[i].regs;
    }
    if (vtd.mapping_count >= VTD_MAX_UNITS)
        return nullptr;
    auto *regs = reinterpret_cast<volatile uint8_t *>(
        krnl::mem::pgt::mmio(base, 4096u, krnl::mem::pgt::cache::uc).get());
    if (!regs)
        return nullptr;
    vtd.mappings[vtd.mapping_count++] = {base, regs};
    return regs;
}

/* Read-only preflight after platform authorization, before any domain
 * allocation, programming, or teardown. Missing nested hardware fails here. */
static bool probe_unit(uint64_t base, struct vtd_unit *u, uint64_t *cap_out) {
    if (!base || (base & 0xfffu) || base >= (UINT64_C(1) << 52))
        return false;
    volatile uint8_t *regs = map_drhd_regs_locked(base);
    if (!regs)
        return false;
    u->regs = regs;
    const uint32_t version = vrd32(u, VTD_VER);
    const uint64_t cap = vrd64(u, VTD_CAP), ecap = vrd64(u, VTD_ECAP);
    const uint32_t iro = static_cast<uint32_t>(((ecap >> 8) & 0x3ffu) * 16u);
    if (version == UINT32_MAX || !(version & 0xf0u) || cap == UINT64_MAX || ecap == UINT64_MAX ||
        !(cap & ((UINT64_C(1) << 10) | (UINT64_C(1) << 9))) || !(ecap & (UINT64_C(1) << 6)) || iro < 0x40u ||
        iro > 4096u - 16u)
        return false;
    u->reg_base = base;
    u->iro = iro;
    u->cap = cap;
    u->use_4level = (cap & (UINT64_C(1) << 10)) != 0;
    u->aw_code = u->use_4level ? 2u : 1u;
    if (cap_out)
        *cap_out = cap;
    return true;
}

static bool bdf_in_active_domain_locked(uint16_t packed) noexcept {
    for (unsigned d = 0u; d < VTD_MAX_DOMAINS; ++d) {
        if (!vtd.domains[d].active)
            continue;
        for (unsigned i = 0u; i < vtd.domains[d].bdf_count; ++i) {
            if (vtd.domains[d].bdfs[i] == packed)
                return true;
        }
    }
    return false;
}

static int find_unit_index_locked(uint64_t base) noexcept {
    for (unsigned i = 0u; i < vtd.count; ++i) {
        if (vtd.units[i].reg_base == base)
            return static_cast<int>(i);
    }
    return -1;
}

static struct vtd_bus_ctx *get_or_alloc_bus_ctx_locked(struct vtd_unit *u, uint8_t bus) noexcept {
    for (unsigned i = 0u; i < VTD_MAX_UNIT_BUSES; ++i) {
        if (u->buses[i].used && u->buses[i].bus == bus)
            return &u->buses[i];
    }
    for (unsigned i = 0u; i < VTD_MAX_UNIT_BUSES; ++i) {
        if (u->buses[i].used)
            continue;
        vtd.alloc_bucket = {u->pages, &u->page_count, VTD_MAX_UNIT_PAGES};
        uint64_t *ctx = nullptr;
        const uint64_t cpa = alloc_zero_page(&ctx);
        vtd.alloc_bucket = {};
        if (!cpa || !ctx)
            return nullptr;
        for (unsigned j = 0u; j < 512u; ++j)
            ctx[j] = u->ctx_pt[j];
        u->buses[i] = {true, bus, cpa, ctx, 0u};
        u->root_tbl[static_cast<unsigned>(bus) * 2u] = (cpa & ~UINT64_C(0xfff)) | 1u;
        return &u->buses[i];
    }
    return nullptr;
}

static bool attach_bdf_to_unit_locked(struct vtd_unit *u, uint16_t packed, uint16_t did,
                                      uint64_t slpt_pa) noexcept {
    const uint8_t bus = static_cast<uint8_t>(packed >> 8u);
    const unsigned devfn = packed & 0xffu;
    struct vtd_bus_ctx *bctx = get_or_alloc_bus_ctx_locked(u, bus);
    if (!bctx)
        return false;
    bool recorded = false;
    for (unsigned k = 0u; k < u->bdf_count; ++k) {
        if (u->bdfs[k] == packed) {
            recorded = true;
            break;
        }
    }
    if (!recorded) {
        if (u->bdf_count >= 16u)
            return false;
        u->bdfs[u->bdf_count++] = packed;
    }
    bctx->va[devfn * 2u] = (slpt_pa & ~UINT64_C(0xfff)) | 1u;
    bctx->va[devfn * 2u + 1u] = (static_cast<uint64_t>(did) << 8u) | u->aw_code;
    ++bctx->dev_refs;
    return true;
}

static void detach_bdf_from_unit_locked(struct vtd_unit *u, uint16_t packed) noexcept {
    const uint8_t bus = static_cast<uint8_t>(packed >> 8u);
    const unsigned devfn = packed & 0xffu;
    for (unsigned i = 0u; i < VTD_MAX_UNIT_BUSES; ++i) {
        if (u->buses[i].used && u->buses[i].bus == bus) {
            u->buses[i].va[devfn * 2u] = (UINT64_C(2) << 2) | 1u;
            u->buses[i].va[devfn * 2u + 1u] = (static_cast<uint64_t>(VTD_PASSTHROUGH_DID) << 8u) | u->aw_code;
            if (u->buses[i].dev_refs > 0u)
                --u->buses[i].dev_refs;
            break;
        }
    }
    for (unsigned k = 0u; k < u->bdf_count; ++k) {
        if (u->bdfs[k] == packed) {
            u->bdfs[k] = u->bdfs[u->bdf_count - 1u];
            u->bdfs[u->bdf_count - 1u] = 0u;
            --u->bdf_count;
            break;
        }
    }
}

static bool init_unit_hardware_locked(struct vtd_unit *u, uint64_t base) noexcept {
    uint64_t cap = 0u;
    if (!probe_unit(base, u, &cap) || (vrd32(u, VTD_GSTS) & GSTS_BUSY))
        return false;
    krnl::diag::log::text("VTD.DRHD base=");
    krnl::diag::log::hex(base);
    krnl::diag::log::text(" cap=");
    krnl::diag::log::hex(cap);
    krnl::diag::log::text(" ecap=");
    krnl::diag::log::hex(vrd64(u, VTD_ECAP));

    vtd.alloc_bucket = {u->pages, &u->page_count, VTD_MAX_UNIT_PAGES};
    uint64_t *root_tbl = nullptr;
    uint64_t *ctx_pt = nullptr;
    const uint64_t root_pa = alloc_zero_page(&root_tbl);
    const uint64_t ctx_pt_pa = alloc_zero_page(&ctx_pt);
    vtd.alloc_bucket = {};
    if (!root_pa || !ctx_pt_pa || !root_tbl || !ctx_pt)
        return false;

    for (unsigned d = 0u; d < 256u; ++d) {
        ctx_pt[d * 2u] = (UINT64_C(2) << 2) | 1u;
        ctx_pt[d * 2u + 1u] = (static_cast<uint64_t>(VTD_PASSTHROUGH_DID) << 8u) | u->aw_code;
    }
    for (unsigned b = 0u; b < 256u; ++b)
        root_tbl[b * 2u] = (ctx_pt_pa & ~UINT64_C(0xfff)) | 1u;

    u->our_root = root_pa;
    u->root_tbl = root_tbl;
    u->ctx_pt_pa = ctx_pt_pa;
    u->ctx_pt = ctx_pt;
    return true;
}

static bool enable_unit_hardware_locked(struct vtd_unit *u, uint64_t slpt_pa) noexcept {
    vtd_flush_cpu_caches();

    uint32_t gsts = vrd32(u, VTD_GSTS);
    if ((gsts & GSTS_BUSY) || !vtd_inv_idle(u))
        return false;
    if (u->cap & (UINT64_C(1) << 4)) {
        gsts = vrd32(u, VTD_GSTS);
        if (gsts & GSTS_BUSY)
            return false;
        vwr32(u, VTD_GCMD, (gsts & GCMD_KEEP) | GSTS_WBF);
        if (!vtd_wait_gsts(u, GSTS_WBF, 0))
            return false;
    }

    u->previous_root = vrd64(u, VTD_RTADDR);
    gsts = vrd32(u, VTD_GSTS);
    if (gsts & GSTS_BUSY)
        return false;
    u->root_state = ROOT_INSTALL_PENDING;
    vwr64(u, VTD_RTADDR, u->our_root);
    vwr32(u, VTD_GCMD, (gsts & GCMD_KEEP) | GSTS_RTP);
    if (!vtd_wait_gsts(u, GSTS_RTP, GSTS_RTP))
        return false;
    u->root_state = ROOT_INSTALLED;

    if (!vtd_inv_context_and_iotlb(u))
        return false;

    gsts = vrd32(u, VTD_GSTS);
    if ((gsts & GSTS_BUSY) || vrd64(u, VTD_RTADDR) != u->our_root)
        return false;
    u->translation_requested = true;
    vwr32(u, VTD_GCMD, (gsts & GCMD_KEEP) | GSTS_TE);
    if (!vtd_wait_gsts(u, GSTS_TE, GSTS_TE))
        return false;

    u->enabled = true;
    krnl::diag::log::text("VTD.ENABLED base=");
    krnl::diag::log::hex(u->reg_base);
    krnl::diag::log::text(" slpt=");
    krnl::diag::log::hex(slpt_pa);
    return true;
}

/* Unwind only writes this invocation actually issued. A late preflight
 * rejection has no owned hardware state. An unfinished root transition or
 * unexpected owner holds the software pages for a retry instead of freeing. */
static bool drop_owned_unit(struct vtd_unit *u) {
    if (u->root_state == ROOT_UNTOUCHED)
        return vtd_has_no_hardware_state(u);
    if (!u->regs)
        return false;
    const uint64_t expected = u->root_state == ROOT_RESTORE_PENDING ? u->previous_root : u->our_root;
    uint32_t gsts = vrd32(u, VTD_GSTS);
    if ((gsts & GSTS_FOREIGN) || vrd64(u, VTD_RTADDR) != expected)
        return false;
    if (u->translation_requested) {
        vwr32(u, VTD_GCMD, (gsts & GCMD_KEEP) & ~GSTS_TE);
        if (!vtd_wait_gsts(u, GSTS_TE, 0))
            return false;
        u->translation_requested = false;
        u->enabled = false;
    } else if (gsts & GSTS_TE) {
        return false;
    }

    if (u->root_state == ROOT_INSTALL_PENDING) {
        if (!vtd_wait_gsts(u, GSTS_RTP, GSTS_RTP))
            return false;
        u->root_state = ROOT_INSTALLED;
    }
    if (u->root_state == ROOT_INSTALLED) {
        if (!vtd_inv_idle(u) || vrd64(u, VTD_RTADDR) != u->our_root)
            return false;
        gsts = vrd32(u, VTD_GSTS);
        if (gsts & GSTS_BUSY)
            return false;
        u->root_state = ROOT_RESTORE_PENDING;
        vwr64(u, VTD_RTADDR, u->previous_root);
        vwr32(u, VTD_GCMD, (gsts & GCMD_KEEP) | GSTS_RTP);
    }
    if (!vtd_wait_gsts(u, GSTS_RTP, GSTS_RTP) || (vrd32(u, VTD_GSTS) & GSTS_BUSY) ||
        vrd64(u, VTD_RTADDR) != u->previous_root || !vtd_inv_context_and_iotlb(u))
        return false;
    u->root_state = ROOT_UNTOUCHED;
    return true;
}

static bool vtd_device_supported_locked(uint8_t bus, uint8_t dev, uint8_t fn) noexcept {
    if (!krnl::acpi::ready() || !vtd_platform_authorized_locked(bus, dev, fn))
        return false;
    const uint16_t bdf = static_cast<uint16_t>((static_cast<uint16_t>(bus) << 8u) | (dev << 3u) | fn);
    const uint32_t id = config_read(bus, dev, fn, 0);
    if ((id & 0xffffu) == 0xffffu || !(id & 0xffffu))
        return false;
    struct vtd_unit probe{};
    if (!probe_unit(find_drhd_base(bus, dev, fn), &probe, nullptr))
        return false;
    const int uidx = find_unit_index_locked(probe.reg_base);
    if (uidx >= 0) {
        const struct vtd_unit *own = &vtd.units[uidx];
        if (own->active_domains > 0u)
            return vtd_translation_ready(own) && !bdf_in_active_domain_locked(bdf);
        if (!vtd_has_no_hardware_state(own) || own->page_count > 0u)
            return false;
    }
    return !(vrd32(&probe, VTD_GSTS) & GSTS_BUSY);
}

static bool dom_open_locked(uint16_t &slot_out, const krnl::mem::dma::bdf *devs, unsigned count,
                            const krnl::mem::dma::range *ranges, size_t range_count) noexcept {
    if (!krnl::acpi::ready() || !devs || !count || count > 16u || !dma_ranges_valid(ranges, range_count))
        return false;

    uint16_t slot = UINT16_MAX;
    for (unsigned s = 0u; s < VTD_MAX_DOMAINS; ++s) {
        if (!vtd.domains[s].active && !vtd.domains[s].closing && vtd.domains[s].slpt_page_count == 0u) {
            slot = static_cast<uint16_t>(s);
            break;
        }
    }
    if (slot == UINT16_MAX)
        return false;

    uint64_t dev_bases[16]{};
    uint16_t dev_packed[16]{};
    uint64_t unique_bases[VTD_MAX_UNITS]{};
    unsigned unique_count = 0u;

    for (unsigned i = 0u; i < count; ++i) {
        const uint16_t packed = devs[i].packed();
        for (unsigned k = 0u; k < i; ++k) {
            if (dev_packed[k] == packed)
                return false;
        }
        if (!vtd_device_supported_locked(devs[i].bus, devs[i].dev, devs[i].fn))
            return false;
        const uint64_t b = find_drhd_base(devs[i].bus, devs[i].dev, devs[i].fn);
        if (!b)
            return false;
        dev_bases[i] = b;
        dev_packed[i] = packed;
        bool seen = false;
        for (unsigned j = 0u; j < unique_count; ++j) {
            if (unique_bases[j] == b) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            if (unique_count >= VTD_MAX_UNITS)
                return false;
            unique_bases[unique_count++] = b;
        }
    }
    if (!unique_count) {
        krnl::diag::log::text("VTD.NO_DRHD\n");
        return false;
    }

    // Ensure enough DRHD unit slots exist before allocating SLPT pages.
    unsigned new_units_needed = 0u;
    for (unsigned u = 0u; u < unique_count; ++u) {
        if (find_unit_index_locked(unique_bases[u]) < 0)
            ++new_units_needed;
    }
    if (vtd.count + new_units_needed > VTD_MAX_UNITS)
        return false;

    struct vtd_domain &dom = vtd.domains[slot];
    dom = {};
    dom.did = static_cast<uint16_t>(VTD_FIRST_DOMAIN_DID + slot);

    vtd.alloc_bucket = {dom.slpt_pages, &dom.slpt_page_count, VTD_MAX_SLPT_PAGES};
    const bool slpt_ok = build_slpt_shared(ranges, range_count, &dom.pml4_pa, &dom.pdpt_pa);
    vtd.alloc_bucket = {};
    if (!slpt_ok) {
        (void)release_page_list(dom.slpt_pages, &dom.slpt_page_count);
        krnl::diag::log::text("VTD.SLPT_ALLOC_FAIL\n");
        return false;
    }

    // Attach to each unique DRHD unit.
    for (unsigned u = 0u; u < unique_count; ++u) {
        int uidx = find_unit_index_locked(unique_bases[u]);
        if (uidx < 0) {
            uidx = static_cast<int>(vtd.count++);
            vtd.units[uidx] = {};
        }
        struct vtd_unit &unit = vtd.units[uidx];
        const bool fresh_unit = (unit.active_domains == 0u);
        if (fresh_unit) {
            if (!init_unit_hardware_locked(&unit, unique_bases[u])) {
                (void)release_page_list(unit.pages, &unit.page_count);
                (void)release_page_list(dom.slpt_pages, &dom.slpt_page_count);
                return false;
            }
        } else if (!vtd_translation_ready(&unit)) {
            (void)release_page_list(dom.slpt_pages, &dom.slpt_page_count);
            return false;
        }

        const uint64_t slpt_pa = unit.use_4level ? dom.pml4_pa : dom.pdpt_pa;
        for (unsigned i = 0u; i < count; ++i) {
            if (dev_bases[i] != unique_bases[u])
                continue;
            if (!attach_bdf_to_unit_locked(&unit, dev_packed[i], dom.did, slpt_pa)) {
                // Roll back BDFs attached so far for this domain on this unit.
                for (unsigned k = 0u; k < dom.bdf_count; ++k) {
                    if (dom.bdf_units[k] == static_cast<uint8_t>(uidx))
                        detach_bdf_from_unit_locked(&unit, dom.bdfs[k]);
                }
                if (fresh_unit) {
                    (void)release_page_list(unit.pages, &unit.page_count);
                    unit = {};
                }
                (void)release_page_list(dom.slpt_pages, &dom.slpt_page_count);
                return false;
            }
            dom.bdfs[dom.bdf_count] = dev_packed[i];
            dom.bdf_units[dom.bdf_count] = static_cast<uint8_t>(uidx);
            ++dom.bdf_count;
        }

        if (fresh_unit) {
            if (!enable_unit_hardware_locked(&unit, slpt_pa))
                return false;
        } else {
            vtd_flush_cpu_caches();
            if (!vtd_inv_context_and_iotlb_did(&unit, dom.did))
                return false;
        }

        ++unit.active_domains;
        dom.unit_indices[dom.unit_count++] = static_cast<uint8_t>(uidx);
    }

    dom.active = true;
    slot_out = slot;
    return true;
}

static bool dom_flush_locked(uint16_t slot, uint16_t packed_bdf) noexcept {
    if (slot >= VTD_MAX_DOMAINS)
        return false;
    const struct vtd_domain &dom = vtd.domains[slot];
    if (!dom.active)
        return false;
    for (unsigned u = 0u; u < dom.unit_count; ++u) {
        struct vtd_unit *unit = &vtd.units[dom.unit_indices[u]];
        bool match = (packed_bdf == 0xffffu);
        if (!match) {
            for (unsigned i = 0u; i < dom.bdf_count; ++i) {
                if (dom.bdf_units[i] == dom.unit_indices[u] && dom.bdfs[i] == packed_bdf) {
                    match = true;
                    break;
                }
            }
        }
        if (!match)
            continue;
        if (vtd_has_no_hardware_state(unit))
            continue;
        if (!vtd_translation_ready(unit) || !vtd_inv_context_and_iotlb_did(unit, dom.did))
            return false;
    }
    return true;
}

static bool dom_close_locked(uint16_t slot) noexcept {
    if (slot >= VTD_MAX_DOMAINS)
        return false;
    struct vtd_domain &dom = vtd.domains[slot];
    if (!dom.active && !dom.closing)
        return true;
    dom.closing = true;

    // 1. Detach only this domain's BDFs back to passthrough on their shared DRHD context tables.
    for (unsigned i = 0u; i < dom.bdf_count; ++i) {
        struct vtd_unit *unit = &vtd.units[dom.bdf_units[i]];
        detach_bdf_from_unit_locked(unit, dom.bdfs[i]);
    }
    if (dom.bdf_count > 0u)
        vtd_flush_cpu_caches();

    // 2. Domain-selective invalidation, or full DRHD teardown if this was the last domain on the unit.
    bool all_ok = true;
    for (unsigned u = 0u; u < dom.unit_count; ++u) {
        const uint8_t uidx = dom.unit_indices[u];
        if (uidx == UINT8_MAX)
            continue;
        struct vtd_unit *unit = &vtd.units[uidx];
        if (unit->active_domains > 1u) {
            if (!vtd_translation_ready(unit) || !vtd_inv_context_and_iotlb_did(unit, dom.did)) {
                all_ok = false;
                continue;
            }
            --unit->active_domains;
            dom.unit_indices[u] = UINT8_MAX;
        } else {
            if (!drop_owned_unit(unit)) {
                all_ok = false;
                continue;
            }
            if (!release_page_list(unit->pages, &unit->page_count)) {
                all_ok = false;
                continue;
            }
            unit->active_domains = 0u;
            unit->bdf_count = 0u;
            unit->root_tbl = nullptr;
            unit->ctx_pt = nullptr;
            unit->ctx_pt_pa = 0u;
            for (unsigned b = 0u; b < VTD_MAX_UNIT_BUSES; ++b)
                unit->buses[b] = {};
            dom.unit_indices[u] = UINT8_MAX;
        }
    }
    if (!all_ok)
        return false;

    // 3. Free only this domain's SLPT pages.
    if (!release_page_list(dom.slpt_pages, &dom.slpt_page_count))
        return false;

    dom = {};
    return true;
}

static bool vtd_any_active_locked() noexcept {
    for (unsigned s = 0u; s < VTD_MAX_DOMAINS; ++s) {
        if (vtd.domains[s].active || vtd.domains[s].closing || vtd.domains[s].slpt_page_count > 0u)
            return true;
    }
    for (unsigned i = 0u; i < vtd.count; ++i) {
        if (!vtd_has_no_hardware_state(&vtd.units[i]) || vtd.units[i].page_count > 0u)
            return true;
    }
    return false;
}

namespace krnl::mem::dma {

    bool authorize(bdf dev) noexcept {
        if (dev.dev >= 32u || dev.fn >= 8u)
            return false;
        const uint16_t packed = dev.packed();
        if constexpr (SYLE_PLATFORM_BLOCK_TRANSPORT != 0u && SYLE_PLATFORM_BLOCK_BDF <= 0xffffu) {
            if (packed == static_cast<uint16_t>(SYLE_PLATFORM_BLOCK_BDF))
                return false;
        }
        if (krnl::acpi::ready() && krnl::acpi::has_rmrr(0u, dev.bus, dev.dev, dev.fn))
            return false;
        krnl::sync::irq_lock_guard guard(g_vtd_lock);
        for (unsigned i = 0u; i < vtd.auth_count; ++i) {
            if (vtd.auth_bdfs[i] == packed)
                return true;
        }
        if (vtd.auth_count >= VTD_MAX_AUTH_BDFS)
            return false;
        vtd.auth_bdfs[vtd.auth_count++] = packed;
        return true;
    }

    bool revoke(bdf dev) noexcept {
        if (dev.dev >= 32u || dev.fn >= 8u)
            return false;
        const uint16_t packed = dev.packed();
        krnl::sync::irq_lock_guard guard(g_vtd_lock);
        for (unsigned i = 0u; i < vtd.auth_count; ++i) {
            if (vtd.auth_bdfs[i] == packed) {
                vtd.auth_bdfs[i] = vtd.auth_bdfs[vtd.auth_count - 1u];
                vtd.auth_bdfs[vtd.auth_count - 1u] = 0u;
                --vtd.auth_count;
                return true;
            }
        }
        return false;
    }

    bool supported(bdf dev) noexcept {
        krnl::sync::irq_lock_guard guard(g_vtd_lock);
        return vtd_device_supported_locked(dev.bus, dev.dev, dev.fn);
    }

    bool active() noexcept {
        krnl::sync::irq_lock_guard guard(g_vtd_lock);
        return vtd_any_active_locked();
    }

    bool enable(const bdf *devs, uint32_t dev_cnt, const range *ranges, size_t range_cnt) noexcept {
        krnl::sync::irq_lock_guard guard(g_vtd_lock);
        if (vtd.legacy_open)
            return false;
        uint16_t slot = UINT16_MAX;
        if (!dom_open_locked(slot, devs, dev_cnt, ranges, range_cnt))
            return false;
        vtd.legacy_slot = slot;
        vtd.legacy_open = true;
        return true;
    }

    bool disable() noexcept {
        krnl::sync::irq_lock_guard guard(g_vtd_lock);
        if (!vtd.legacy_open)
            return !vtd_any_active_locked();
        if (!dom_close_locked(vtd.legacy_slot))
            return false;
        vtd.legacy_slot = UINT16_MAX;
        vtd.legacy_open = false;
        return true;
    }

    bool flush(uint16_t packed_bdf) noexcept {
        krnl::sync::irq_lock_guard guard(g_vtd_lock);
        for (unsigned s = 0u; s < VTD_MAX_DOMAINS; ++s) {
            if (!vtd.domains[s].active)
                continue;
            if (!dom_flush_locked(static_cast<uint16_t>(s), packed_bdf))
                return false;
        }
        return true;
    }

    void log_status() noexcept {
        krnl::sync::irq_lock_guard guard(g_vtd_lock);
        for (unsigned i = 0; i < vtd.count; i++) {
            struct vtd_unit *u = &vtd.units[i];
            if (!u->regs)
                continue;
            uint64_t cap = vrd64(u, VTD_CAP);
            uint32_t gsts = vrd32(u, VTD_GSTS);
            uint32_t fsts = vrd32(u, VTD_FSTS);
            uint32_t fro = static_cast<uint32_t>(((cap >> 24) & 0x3ffu) * 16u);
            uint64_t frcd_lo = vrd64(u, fro);
            uint64_t frcd_hi = vrd64(u, fro + 8u);
            krnl::diag::log::text("VTD.STATUS base=");
            krnl::diag::log::hex(u->reg_base);
            krnl::diag::log::text(" gsts=");
            krnl::diag::log::hex(gsts);
            krnl::diag::log::text(" fsts=");
            krnl::diag::log::hex(fsts);
            krnl::diag::log::text(" frcd_lo=");
            krnl::diag::log::hex(frcd_lo);
            krnl::diag::log::text(" frcd_hi=");
            krnl::diag::log::hex(frcd_hi);
            krnl::diag::log::text("\n");
        }
    }

    bool dom::open(const bdf *devs, uint32_t dev_cnt, const range *ranges, size_t range_cnt) noexcept {
        if (_open || !devs || dev_cnt == 0u || dev_cnt > 16u || !ranges || range_cnt == 0u || range_cnt > 16u)
            return false;
        krnl::sync::irq_lock_guard guard(g_vtd_lock);
        uint16_t slot = UINT16_MAX;
        if (!dom_open_locked(slot, devs, dev_cnt, ranges, range_cnt))
            return false;
        _slot = slot;
        _open = true;
        return true;
    }

    bool dom::flush(uint16_t packed_bdf) noexcept {
        if (!_open)
            return false;
        krnl::sync::irq_lock_guard guard(g_vtd_lock);
        return dom_flush_locked(_slot, packed_bdf);
    }

    bool dom::close() noexcept {
        if (!_open)
            return true;
        krnl::sync::irq_lock_guard guard(g_vtd_lock);
        if (!dom_close_locked(_slot))
            return false;
        _slot = UINT16_MAX;
        _open = false;
        return true;
    }

    uint16_t dom::did() const noexcept {
        if (!_open || _slot >= VTD_MAX_DOMAINS)
            return 0u;
        krnl::sync::irq_lock_guard guard(g_vtd_lock);
        return vtd.domains[_slot].active ? vtd.domains[_slot].did : 0u;
    }

}  // namespace krnl::mem::dma
