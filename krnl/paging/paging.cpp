#include "../../include/krnl/mem.hpp"
#include "../../include/krnl/diag.hpp"
#include "../../include/syle/boot.h"
#include "../arch/x86_64/exceptions.h"
#include "../sync/spinlock.hpp"

extern "C" bool krnl_cpu_tlb_shootdown(uint64_t va, size_t pages) noexcept __attribute__((weak));

#define PAGE krnl::mem::kPageSize
#define LOW_LIMIT krnl::mem::kLowDirectLimit
#define DIRECT_BASE krnl::mem::kHighDirectBase
#define MMIO_VA_BASE UINT64_C(0xffffa00000000000)
#define HUGE UINT64_C(0x200000)
#define NX (UINT64_C(1) << 63)
#define ADDR UINT64_C(0x000ffffffffff000)

static uint64_t root;
#ifdef PAGING_HOST_TEST
static uint64_t mmio_va_next = MMIO_VA_BASE;
#else
static uint64_t mmio_va_next;
#endif
static uint64_t fb_virt_base;
static int paging_ready;
static int ap_start_attempted;
static unsigned tables;
static constinit krnl::sync::irq_spinlock<krnl::sync::lock_rank::pgt> g_pgt_lock{};
extern char __kernel_start[], __text_end[], __rodata_start[], __rodata_end[], __kernel_end[];

static void *phys_to_virt(uint64_t p) noexcept {
    return reinterpret_cast<void *>(krnl::mem::direct_map_va(p, krnl::mem::limit()));
}

static uint64_t *pt_view(uint64_t p) noexcept {
    return reinterpret_cast<uint64_t *>(paging_ready ? phys_to_virt(p) : reinterpret_cast<void *>(static_cast<uintptr_t>(p)));
}

static uint64_t new_table() noexcept {
    uint64_t p = krnl::mem::alloc_below(LOW_LIMIT).pa.val;
    if (!p && paging_ready)
        p = krnl::mem::alloc().pa.val;
    if (!p)
        panic("PAGE TABLE ALLOCATION FAILED");
    uint64_t *t = pt_view(p);
    for (unsigned i = 0; i < 512; ++i)
        t[i] = 0;
    ++tables;
    return p;
}

static uint64_t *entry(uint64_t va, int create, int level) noexcept {
    uint64_t *t = pt_view(root);
    for (int shift = 39; shift > level; shift -= 9) {
        unsigned index = (va >> shift) & 511;
        if (!(t[index] & 1)) {
            if (!create)
                return nullptr;
            t[index] = new_table() | 3;
        }
        if (t[index] & 128)
            panic("PAGING UNEXPECTED HUGE LEAF");
        t = pt_view(t[index] & ADDR);
    }
    return &t[(va >> level) & 511];
}

static uint64_t *leaf(uint64_t va, int create) noexcept {
    return entry(va, create, 12);
}

static void map_range(uint64_t base, uint64_t size, uint64_t flags) noexcept {
    if (!size)
        return;
    const uint64_t lim = krnl::mem::limit();
    if (base >= lim || size > lim - base)
        panic("PAGING RANGE EXCEEDS ADDRESS LIMIT");
    uint64_t end = (base + size + PAGE - 1) & ~(PAGE - 1);
    for (uint64_t p = base & ~(PAGE - 1); p < end;) {
        if (!p) {
            p += PAGE;
            continue;
        } /* null page deliberately unmapped */
        uint64_t va = reinterpret_cast<uintptr_t>(phys_to_virt(p));
        /* High RAM is supervisor-only direct mapped, NX. Use 2 MiB leaves
         * only inside one descriptor; edge pages retain precise attributes. */
        if (p >= LOW_LIMIT && !(p & (HUGE - 1)) && end - p >= HUGE) {
            *entry(va, 1, 21) = p | flags | 129;
            p += HUGE;
        } else {
            *leaf(va, 1) = p | flags | 1;
            p += PAGE;
        }
    }
}

static void protect_range(uint64_t base, uint64_t size, uint64_t flags) noexcept {
    if (!size)
        return;
    const uint64_t lim = krnl::mem::limit();
    if (base >= lim || size > lim - base)
        panic("PAGING RANGE EXCEEDS ADDRESS LIMIT");
    uint64_t end = (base + size + PAGE - 1) & ~(PAGE - 1);
    for (uint64_t p = base & ~(PAGE - 1); p < end; p += PAGE) {
        uint64_t *e = leaf(p, 0);
        if (!e || !(*e & 1))
            panic("REQUIRED BOOT RAM NOT MAPPED");
        *e = p | flags | 1 | (*e & 24); /* retain descriptor cache policy */
    }
}

/* Code publication is a one-way BSP operation. First remove write permission
 * from EVERY leaf covering the physical page, then discard old translations.
 * No executable mapping may be published by the caller until this succeeds.
 * Kernel/identity/direct-map aliases share this owned tree. The bootstrap
 * user tree inherits it only after sealing and never changes its aliases. */
#ifdef PAGING_HOST_TEST
extern int paging_test_context(void);
extern void paging_test_flush(void);
/* Observe hardware state without replacing the production permission walk. */
extern uint64_t paging_test_cr3(void);
extern uint64_t paging_test_cr4(void);
extern uint64_t paging_test_pat(void);
using paging_test_shootdown_fn = bool (*)(uint64_t va, size_t pages) noexcept;
static paging_test_shootdown_fn g_paging_test_shootdown{};
#endif

static bool tlb_shootdown_available() noexcept {
#ifdef PAGING_HOST_TEST
    return g_paging_test_shootdown != nullptr;
#else
    return krnl_cpu_tlb_shootdown != nullptr;
#endif
}

static bool tlb_shootdown_remote(uint64_t va, size_t pages) noexcept {
#ifdef PAGING_HOST_TEST
    return g_paging_test_shootdown ? g_paging_test_shootdown(va, pages) : false;
#else
    return krnl_cpu_tlb_shootdown ? krnl_cpu_tlb_shootdown(va, pages) : false;
#endif
}

static int seal_context() noexcept {
#ifdef PAGING_HOST_TEST
    return paging_test_context();
#else
    uint64_t cr3, cr4, flags;
    __asm__ volatile("mov %%cr3,%0" : "=r"(cr3));
    __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
    __asm__ volatile("pushfq;popq %0" : "=r"(flags));
    return !(flags & 512) && cr3 == root && !(cr4 & ((UINT64_C(1) << 7) | (UINT64_C(1) << 12) | (UINT64_C(1) << 17)));
#endif
}

static bool seal_flush() noexcept {
#ifdef PAGING_HOST_TEST
    paging_test_flush();
#else
    /* PGE and PCID are off: this includes aliases at other virtual addresses. */
    __asm__ volatile("mov %0,%%cr3" ::"r"(root) : "memory");
#endif
    if (__atomic_load_n(&ap_start_attempted, __ATOMIC_ACQUIRE) != 0)
        return tlb_shootdown_remote(0u, 0u);
    return true;
}

static unsigned seal_aliases(uint64_t table, int shift, uint64_t physical) noexcept {
    uint64_t *t = reinterpret_cast<uint64_t *>(static_cast<uintptr_t>(table));
    unsigned found = 0;
    for (unsigned i = 0; i < 512; ++i) {
        uint64_t e = t[i];
        if (!(e & 1))
            continue;
        if (shift == 12 || (e & 128)) {
            if (shift != 12 && shift != 21 && shift != 30)
                panic("PAGING INVALID ALIAS LEAF");
            uint64_t size = UINT64_C(1) << shift;
            uint64_t base = e & ADDR & ~(size - 1);
            if (physical < base || physical - base >= size)
                continue;
            if (shift == 12) {
                t[i] = e & ~UINT64_C(2);
                ++found;
                continue;
            }
            /* Split only the intersecting huge leaf, preserving permissions,
             * cache attributes (including PAT), and all adjacent frames. */
            uint64_t child = new_table();
            uint64_t *v = reinterpret_cast<uint64_t *>(static_cast<uintptr_t>(child));
            uint64_t flags = e & ~ADDR;
            flags &= ~UINT64_C(128);
            if (shift == 30)
                flags |= 128 | (e & 4096);
            else if (e & 4096)
                flags |= 128; /* large PAT -> 4 KiB PAT */
            for (unsigned j = 0; j < 512; ++j)
                v[j] = (base + (static_cast<uint64_t>(j) << (shift - 9))) | flags;
            /* Cache policy belongs to leaves, not page-table accesses. */
            t[i] = child | 7;
            found += seal_aliases(child, shift - 9, physical);
        } else {
            found += seal_aliases(e & ADDR, shift - 9, physical);
        }
    }
    return found;
}

static void require_flags(uint64_t p, uint64_t flags) noexcept {
    uint64_t *e = leaf(p, 0);
    if (!e || (*e & (NX | 7)) != (flags | 1))
        panic("PAGING PERMISSION SELFTEST FAILED");
}

static void *map_mmio_flags(uint64_t physical, size_t size, uint64_t cache_flags) noexcept {
    uint64_t va_base = 0u;
    uint64_t span = 0u;
    uint64_t pa_base = 0u;
    {
        krnl::sync::irq_lock_guard guard(g_pgt_lock);
        if (!root || !physical || !size || physical > UINT64_MAX - size)
            return nullptr;
        pa_base = physical & ~(PAGE - 1);
        const uint64_t pa_end = (physical + size + PAGE - 1) & ~(PAGE - 1);
        span = pa_end - pa_base;
        if (pa_end > (UINT64_C(1) << 52) || span > UINT64_C(0x40000000))
            return nullptr;
        if (pa_end <= LOW_LIMIT) {
            va_base = pa_base;
        } else {
            if (!mmio_va_next)
                mmio_va_next = MMIO_VA_BASE;
            va_base = mmio_va_next;
            if (va_base > UINT64_MAX - span)
                return nullptr;
            mmio_va_next = va_base + span;
        }
        for (uint64_t off = 0; off < span; off += PAGE) {
            const uint64_t pa = pa_base + off;
            const uint64_t va = va_base + off;
            uint64_t *e = leaf(va, 1);
            if (!e)
                return nullptr;
            if (*e & 1) {
                /* Allow idempotent re-map of the exact same non-WB MMIO page; reject WB RAM. */
                if ((*e & ADDR) != pa || (*e & (24 | 128)) == 0)
                    return nullptr;
            }
            *e = pa | NX | 3 | cache_flags;
#ifdef PAGING_HOST_TEST
            paging_test_flush();
#else
            __asm__ volatile("invlpg (%0)" ::"r"(va) : "memory");
#endif
        }
    }
    if (__atomic_load_n(&ap_start_attempted, __ATOMIC_ACQUIRE) != 0) {
        if (!tlb_shootdown_remote(va_base, static_cast<size_t>(span / PAGE)))
            return nullptr;
    }
    return reinterpret_cast<void *>(static_cast<uintptr_t>(va_base + (physical - pa_base)));
}

namespace krnl::mem::pgt {

    void init(const syle_boot_info *boot) noexcept {
        /* This bootstrap still passes identity pointers for loader objects and GOP.
         * Reject high placements before dropping firmware mappings, rather than
         * claiming that those raw pointers are high direct-map addresses. General
         * allocatable RAM has no such 4 GiB restriction. */
        const syle_range low_objects[] = {
            {reinterpret_cast<uintptr_t>(boot), sizeof(*boot)},
            boot->image,
            boot->kernel_image,
            boot->map_buffer,
            boot->user_image_buffer,
        };
        for (const auto &obj : low_objects)
            if (obj.size && (obj.base >= LOW_LIMIT || obj.size > LOW_LIMIT - obj.base))
                panic("BOOT OBJECT MUST BE BELOW 4G");
        uint32_t a, b, c, d;
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000u));
        if (a < 0x80000001u)
            panic("PAGING NX REQUIRED");
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000001u));
        if (!(d & (1u << 20)))
            panic("PAGING NX REQUIRED");
        uint64_t cr4;
        __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
        if (cr4 & ((1u << 12) | (1u << 17) | (1u << 21)))
            panic("PAGING LA57 PCID SMAP UNSUPPORTED");
        /* PCD+PWT selects PAT slot 3; require UC instead of assuming firmware PAT.
         * Program PAT slot 4 (PAT=1,PCD=0,PWT=0) to WC (0x01) for fast framebuffer writes. */
        __asm__ volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(0x277u));
        if ((a & 255) != 6 || (a >> 24) != 0)
            panic("PAGING PAT UC SLOT REQUIRED");
        d = (d & ~255u) | 1u;
        __asm__ volatile("wrmsr" ::"a"(a), "d"(d), "c"(0x277u) : "memory");
        ::root = new_table();
        const uint64_t lim = krnl::mem::limit();
        /* Only RAM descriptors are mapped (low identity / high direct-map). Device holes stay absent.
         * Runtime/ACPI memory is mapped NX but never allocated or invoked. */
        for (uint64_t off = 0; off < boot->memory_map_bytes; off += boot->descriptor_size) {
            const unsigned char *p =
                reinterpret_cast<const unsigned char *>(static_cast<uintptr_t>(boot->memory_map + off));
            uint32_t type;
            uint64_t base, pages, attributes;
            __builtin_memcpy(&type, p, 4);
            __builtin_memcpy(&base, p + 8, 8);
            __builtin_memcpy(&pages, p + 24, 8);
            __builtin_memcpy(&attributes, p + 32, 8);
            if (!((type >= 1 && type <= 7) || type == 9 || type == 10 || type == 14) || base >= lim)
                continue;
            uint64_t bytes = pages * PAGE;
            if (bytes > lim - base)
                bytes = lim - base;
            if (attributes & UINT64_C(0x2000))
                continue; /* read-protected */
            uint64_t cache_bits;
            if (attributes & 8)
                cache_bits = 0; /* WB capability */
            else if (attributes & 1)
                cache_bits = 24; /* UC capability */
            else
                continue; /* Unsupported cache policy: never guess WB. */
            uint64_t write = (attributes & UINT64_C(0x21000)) ? 0 : 2;
            map_range(base, bytes, write | NX | cache_bits);
        }
        protect_range(boot->image.base, boot->image.size, 2 | NX);
        protect_range(reinterpret_cast<uintptr_t>(boot), sizeof(*boot), NX);
        protect_range(boot->map_buffer.base, boot->map_buffer.size, NX);
        protect_range(boot->user_image_buffer.base, boot->user_image_buffer.size, NX);
        protect_range(reinterpret_cast<uintptr_t>(__kernel_start), __kernel_end - __kernel_start, 2 | NX);
        protect_range(reinterpret_cast<uintptr_t>(__kernel_start), __text_end - __kernel_start, 0);
        protect_range(reinterpret_cast<uintptr_t>(__rodata_start), __rodata_end - __rodata_start, NX);
        if (boot->framebuffer.valid) {
            const auto fb_va = mmio_wc(boot->framebuffer.base, static_cast<size_t>(boot->framebuffer.size));
            if (!fb_va)
                panic("FRAMEBUFFER MMIO MAP FAILED");
            fb_virt_base = reinterpret_cast<uintptr_t>(fb_va.get());
        }
        require_flags(reinterpret_cast<uintptr_t>(&init), 0);
        require_flags(reinterpret_cast<uintptr_t>(&::root), 2 | NX);
        require_flags(reinterpret_cast<uintptr_t>(__rodata_start), NX);
        if (leaf(0, 0) && *leaf(0, 0))
            panic("NULL PAGE MAPPED");
        __asm__ volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(0xc0000080u));
        a |= 1u << 11;
        __asm__ volatile("wrmsr" ::"a"(a), "d"(d), "c"(0xc0000080u));
        cr4 &= ~(1u << 7); /* invalidate inherited global entries */
        __asm__ volatile("mov %0,%%cr4" ::"r"(cr4) : "memory");
        uint64_t cr0;
        __asm__ volatile("mov %%cr0,%0" : "=r"(cr0));
        cr0 |= 1u << 16;
        __asm__ volatile("mov %0,%%cr0" ::"r"(cr0) : "memory");
        __asm__ volatile("mov %0,%%cr3" ::"r"(::root) : "memory");
        paging_ready = 1;
#ifndef PAGING_HOST_TEST
        if (fb_virt_base)
            krnl::diag::log::rebind_fb(reinterpret_cast<void *>(static_cast<uintptr_t>(fb_virt_base)));
        krnl::diag::log::text("KRNL.EARLY_OWN_CR3=");
        krnl::diag::log::hex(::root);
        krnl::diag::log::text("KRNL.PAGING_RX_RO_NX_NULL_GUARD tables=");
        krnl::diag::log::hex(tables);
#endif
    }

    uint64_t root() noexcept {
        return ::root;
    }

    bool is_wb(hpa physical) noexcept {
        const uint64_t pa = physical.val;
        if (!pa || (pa & 4095) || !::root)
            return false;
        uint64_t cr3, cr4, pat;
#ifdef PAGING_HOST_TEST
        cr3 = paging_test_cr3();
        cr4 = paging_test_cr4();
#else
        __asm__ volatile("mov %%cr3,%0" : "=r"(cr3));
        __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
#endif
        if (cr3 != ::root || (cr4 & ((UINT64_C(1) << 12) | (UINT64_C(1) << 17))))
            return false;
#ifdef PAGING_HOST_TEST
        pat = paging_test_pat();
#else
        uint32_t a, d;
        __asm__ volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(0x277u));
        pat = (static_cast<uint64_t>(d) << 32) | a;
#endif
        if ((pat & 255) != 6)
            return false;
        uint64_t va = reinterpret_cast<uintptr_t>(phys_to_virt(pa));
        uint64_t table = ::root;
        if (!va)
            return false;
        bool supervisor = false;
        for (int shift = 39; shift >= 12; shift -= 9) {
            const uint64_t *view_ptr = static_cast<const uint64_t *>(phys_to_virt(table));
            if (!view_ptr)
                return false;
            uint64_t e = __atomic_load_n(&view_ptr[(va >> shift) & 511], __ATOMIC_ACQUIRE);
            if ((e & 3) != 3 || (e & 24))
                return false;
            /* Effective U/S is the AND of all levels: supervisor at any
             * level suffices, whereas RW must hold at every level. A split
             * table pointer may be user-accessible while its child leaf
             * remains supervisor-only. Do not reject that still-safe mapping. */
            if (!(e & 4))
                supervisor = true;
            if (shift == 12 || (e & 128)) {
                if (shift != 12 && shift != 21 && shift != 30)
                    return false;
                if (e & (shift == 12 ? UINT64_C(128) : UINT64_C(4096)))
                    return false;
                uint64_t mask = (UINT64_C(1) << shift) - 1;
                if ((e & ADDR & mask) & ~UINT64_C(4096))
                    return false;
                return supervisor && ((e & ADDR & ~mask) | (va & mask)) == pa;
            }
            table = e & ADDR;
            if (!table)
                return false;
        }
        return false;
    }

    krnl::ptr<std::byte> mmio(uint64_t physical, size_t size, cache policy) noexcept {
        if (policy != cache::uc && policy != cache::wc)
            return {};
        void *mapped = map_mmio_flags(physical, size, policy == cache::wc ? 128 : 24);
        return krnl::ptr<std::byte>(reinterpret_cast<uintptr_t>(mapped));
    }

    krnl::ptr<std::byte> mmio_wc(uint64_t physical, size_t size) noexcept {
        return mmio(physical, size, cache::wc);
    }

    krnl::ptr<std::byte> fb() noexcept {
        return krnl::ptr<std::byte>(static_cast<uintptr_t>(fb_virt_base));
    }

    bool seal_code(hpa physical) noexcept {
        const uint64_t pa = physical.val;
        unsigned found = 0u;
        {
            krnl::sync::irq_lock_guard guard(g_pgt_lock);
            const bool ap_started = __atomic_load_n(&::ap_start_attempted, __ATOMIC_ACQUIRE) != 0;
            if (!::root || !pa || (pa & (PAGE - 1)) || pa >= krnl::mem::limit() ||
                (ap_started && !tlb_shootdown_available()) || !seal_context())
                return false;
            found = seal_aliases(::root, 39, pa);
        }
        if (!found)
            return false;
        return seal_flush();
    }

    bool prepare_smp(uint64_t trampoline, uint64_t lapic) noexcept {
        {
            krnl::sync::irq_lock_guard guard(g_pgt_lock);
            const bool ap_started = __atomic_load_n(&::ap_start_attempted, __ATOMIC_ACQUIRE) != 0;
            if (!::root || !trampoline || trampoline >= 0x100000 || (trampoline & 4095) || lapic >= LOW_LIMIT ||
                (lapic & 4095) || lapic < 0x100000 || (ap_started && !tlb_shootdown_available()) || !seal_context())
                return false;
            uint64_t *code = leaf(trampoline, 0);
            uint64_t *device = leaf(lapic, 0);
            if (!code || (*code & 3) != 3 || (*code & ADDR) != trampoline || (*code & (24 | 128)) ||
                (device && (*device & 1)))
                return false;
            if (!seal_aliases(::root, 39, trampoline))
                return false;
            device = leaf(lapic, 1);
            *device = lapic | NX | 3 | 24; /* present/RW, PAT3 UC */
            *code = trampoline | 1;        /* read/execute; immutable after AP setup */
#ifdef PAGING_HOST_TEST
            paging_test_flush();
#else
            __asm__ volatile("invlpg (%0);invlpg (%1)" ::"r"(trampoline), "r"(lapic) : "memory");
#endif
        }
        return seal_flush();
    }

    void note_ap_start() noexcept {
        __atomic_store_n(&::ap_start_attempted, 1, __ATOMIC_RELEASE);
    }

    bool ap_start_attempted() noexcept {
        return __atomic_load_n(&::ap_start_attempted, __ATOMIC_ACQUIRE) != 0;
    }

}  // namespace krnl::mem::pgt
