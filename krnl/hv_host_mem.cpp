#include "../include/krnl/mem.hpp"
#include "hv_host_runtime.hpp"

#ifdef SYLE_KERNEL
namespace syle::mach::detail_rt {

    namespace {
        void *krnl_phys_to_virt(uint64_t hpa) noexcept {
            return krnl::mem::ref().view(hpa).get();
        }
    }  // namespace

    unsigned detect_phys_addr_bits() noexcept {
        uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
        __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u), "c"(0u));
        if (eax < 0x80000008u)
            return 39u;
        __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000008u), "c"(0u));
        const unsigned bits = static_cast<unsigned>(eax & 0xffu);
        return (bits >= 36u && bits <= 52u) ? bits : 39u;
    }

    bool krnl_guest_gpa_rw(uint64_t gpa, void *buf, size_t len, bool write) noexcept {
        if (!g_vmm)
            return false;
        return syle::guest_gpa_rw(g_vmm->memory(), krnl_phys_to_virt, gpa, buf, len, write);
    }

    bool krnl_gva_to_gpa(uint64_t cr0, uint64_t cr3, uint64_t gva, uint64_t &out_gpa) noexcept {
        if (!g_vmm)
            return false;
        return syle::guest_gva_to_gpa(g_vmm->memory(), krnl_phys_to_virt, cr0, cr3, gva, out_gpa);
    }

    bool krnl_guest_gva_read(void *, uint64_t gva, void *out, size_t len, const hv_sregs &sregs) noexcept {
        if (!g_vmm)
            return false;
        return syle::guest_gva_rw(g_vmm->memory(), krnl_phys_to_virt, gva, out, len, false, sregs);
    }

    bool krnl_guest_gva_write(void *, uint64_t gva, const void *in, size_t len, const hv_sregs &sregs) noexcept {
        if (!g_vmm)
            return false;
        return syle::guest_gva_rw(g_vmm->memory(), krnl_phys_to_virt, gva, const_cast<void *>(in), len, true, sregs);
    }

    bool krnl_guest_gva_prepare_write(void *, uint64_t gva, size_t len, const hv_sregs &sregs,
                                      vcpu::write_span &out) noexcept {
        if (!g_vmm) {
            out = {};
            return false;
        }
        return syle::guest_gva_prepare_write(g_vmm->memory(), krnl_phys_to_virt, gva, len, sregs, out);
    }

    bool krnl_ram_range_owned(uint64_t gpa, uint64_t len) noexcept {
        if (!g_vmm || !g_vmm->memory() || len == 0u || gpa > UINT64_MAX - len)
            return false;
        auto *mem = g_vmm->memory();
        uint64_t done = 0u;
        while (done < len) {
            const uint64_t cur = gpa + done;
            const auto *r = mem->find(cur);
            if (!r || r->kind != region_kind::ram || r->size == 0u || cur < r->gpa || cur >= r->gpa + r->size)
                return false;
            const uint64_t rem = (r->gpa + r->size) - cur;
            const uint64_t step = (len - done < rem) ? (len - done) : rem;
            done += step;
        }
        return true;
    }

    namespace {
        /* ---- mem_backend_ops for vmm::mem() ---- */
        bool krnl_mem_alloc(void *, uint64_t sz, uint32_t, hv_phys_ext &out) noexcept {
            if (!sz || (sz & 4095u) != 0)
                return false;
            const size_t pages = static_cast<size_t>(sz / 4096u);
            if (pages > kMaxGuestPages || g_rt.guest_page_span_count >= memmgr::kMaxGrants)
                return false;
            size_t base = 0u;
            size_t insert_idx = g_rt.guest_page_span_count;
            bool found = false;
            for (size_t i = 0u; i < g_rt.guest_page_span_count; ++i) {
                const auto &sp = g_rt.guest_page_spans[i];
                if (sp.base >= base && sp.base - base >= pages) {
                    insert_idx = i;
                    found = true;
                    break;
                }
                const size_t end = sp.base + sp.pages;
                if (end > base)
                    base = end;
            }
            if (!found && base <= kMaxGuestPages && kMaxGuestPages - base >= pages) {
                insert_idx = g_rt.guest_page_span_count;
                found = true;
            }
            if (!found)
                return false;
            for (size_t i = 0; i < pages; ++i) {
                const uint64_t pa = krnl::mem::ref().alloc();
                const auto va = pa ? krnl::mem::ref().view(pa) : krnl::ptr<std::byte>{};
                if (!pa || !va) {
                    if (pa)
                        (void)krnl::mem::ref().release(pa);
                    for (size_t j = 0; j < i; ++j) {
                        (void)krnl::mem::ref().release(g_rt.guest_pages[base + j]);
                        g_rt.guest_pages[base + j] = 0;
                    }
                    return false;
                }
                zero_page(va.get());
                g_rt.guest_pages[base + i] = pa;
            }
            for (size_t i = g_rt.guest_page_span_count; i > insert_idx; --i)
                g_rt.guest_page_spans[i] = g_rt.guest_page_spans[i - 1u];
            g_rt.guest_page_spans[insert_idx] = {base, pages};
            ++g_rt.guest_page_span_count;
            const auto &last = g_rt.guest_page_spans[g_rt.guest_page_span_count - 1u];
            g_rt.guest_pages_used = last.base + last.pages;
            out = {0u, sz, &g_rt.guest_pages[base]};
            return true;
        }

        free_rc krnl_mem_try_free(void *, const hv_phys_ext &ext) noexcept {
            if (!ext.pages || !ext.size || (ext.size & 4095u) != 0)
                return free_rc::ok;
            const size_t pages = static_cast<size_t>(ext.size / 4096u);
            const bool owned_slice = ext.pages >= g_rt.guest_pages && pages <= kMaxGuestPages &&
                                     static_cast<size_t>(ext.pages - g_rt.guest_pages) <= kMaxGuestPages - pages;
            const size_t base = owned_slice ? static_cast<size_t>(ext.pages - g_rt.guest_pages) : 0u;
            bool all_freed = true;
            for (size_t i = 0; i < pages; ++i) {
                const uint64_t pa = owned_slice ? g_rt.guest_pages[base + i] : ext.pages[i];
                if (pa) {
                    if (krnl::mem::ref().release(pa)) {
                        if (owned_slice)
                            g_rt.guest_pages[base + i] = 0;
                    } else {
                        all_freed = false;
                    }
                }
            }
            if (all_freed && owned_slice) {
                for (size_t i = 0u; i < g_rt.guest_page_span_count; ++i) {
                    if (g_rt.guest_page_spans[i].base == base && g_rt.guest_page_spans[i].pages == pages) {
                        for (size_t j = i + 1u; j < g_rt.guest_page_span_count; ++j)
                            g_rt.guest_page_spans[j - 1u] = g_rt.guest_page_spans[j];
                        --g_rt.guest_page_span_count;
                        g_rt.guest_page_spans[g_rt.guest_page_span_count] = {};
                        break;
                    }
                }
                g_rt.guest_pages_used = (g_rt.guest_page_span_count > 0u)
                                            ? (g_rt.guest_page_spans[g_rt.guest_page_span_count - 1u].base +
                                               g_rt.guest_page_spans[g_rt.guest_page_span_count - 1u].pages)
                                            : 0u;
            }
            return all_freed ? free_rc::ok : free_rc::retry;
        }

        constexpr mem_backend_ops kKernelMemOps{krnl_mem_alloc, krnl_mem_try_free};

        /* ---- stage2_table_ops / stage2_control_ops for managed slat ---- */
        uint64_t krnl_ept_alloc(void *, unsigned, uint64_t) noexcept {
            if (g_rt.ept_pages_used >= kMaxEptPages)
                return 0;
            const uint64_t pa = krnl::mem::ref().alloc();
            if (!pa)
                return 0;
            const auto va = krnl::mem::ref().view(pa);
            if (!va) {
                (void)krnl::mem::ref().release(pa);
                return 0;
            }
            zero_page(va.get());
            g_rt.ept_pages[g_rt.ept_pages_used++] = pa;
            return pa;
        }

        uint64_t *krnl_ept_map(void *, uint64_t pa) noexcept {
            return reinterpret_cast<uint64_t *>(krnl::mem::ref().view(pa).get());
        }

        bool krnl_ept_owns(void *, uint64_t pa) noexcept {
            for (size_t i = 0; i < g_rt.ept_pages_used; ++i) {
                if (g_rt.ept_pages[i] == pa)
                    return true;
            }
            return false;
        }

        bool krnl_ept_quiescent(void *) noexcept {
            return !g_rt.running;
        }

        bool krnl_ept_invalidate(void *, uint64_t root_token) noexcept {
            return krnl_broadcast_invept(nullptr, 1u, root_token);
        }

        bool krnl_ept_detached(void *) noexcept {
            return g_rt.hwcpu_count == 0u && g_rt.vcpu_count == 0u;
        }

        bool krnl_ept_release_tables(void *) noexcept {
            bool ok = true;
            for (size_t i = 0; i < g_rt.ept_pages_used; ++i) {
                if (g_rt.ept_pages[i]) {
                    if (krnl::mem::ref().release(g_rt.ept_pages[i]))
                        g_rt.ept_pages[i] = 0;
                    else
                        ok = false;
                }
            }
            if (ok)
                g_rt.ept_pages_used = 0;
            return ok;
        }

        constexpr stage2_table_ops kKernelStage2Tables{
            nullptr,
            krnl_ept_alloc,
            krnl_ept_map,
            krnl_ept_owns,
        };

        constexpr stage2_control_ops kKernelStage2Ctrl{
            nullptr, krnl_ept_quiescent, krnl_ept_invalidate, krnl_ept_detached, krnl_ept_release_tables,
        };

        int krnl_mem_service_drain(void *) {
            return (!g_rt.running && g_rt.vcpu_count == 0u && g_rt.hwcpu_count == 0u) ? 0 : -SYLE_HV_EQUARANTINED;
        }

        constexpr hv_instance_service kKernelMemService{krnl_mem_service_drain};
    }  // namespace

    void krnl_mem_on_unbind(void *) noexcept {
        if (g_vmm && g_vmm->memory())
            (void)g_vmm->memory()->try_close();
    }

    void krnl_mem_on_destroy(void *) noexcept {
        if (g_domain) {
            // shutdown's final callback cannot report a failure: never drop a live owner.
            if (g_domain->close() != hv_status::ok)
                __builtin_trap();
            g_domain->~domain();
            g_domain = nullptr;
        }
        g_rt.slat_held = false;
        g_rt.slat_ready = false;
        g_rt.mem_provider = nullptr;
    }

    const mem_backend_ops &krnl_mem_backend_ops() noexcept {
        return kKernelMemOps;
    }

    const stage2_table_ops &krnl_stage2_table_ops() noexcept {
        return kKernelStage2Tables;
    }

    const stage2_control_ops &krnl_stage2_control_ops() noexcept {
        return kKernelStage2Ctrl;
    }

    const hv_instance_service &krnl_mem_service() noexcept {
        return kKernelMemService;
    }

}  // namespace syle::mach::detail_rt
#endif
