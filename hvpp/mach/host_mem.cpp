#include "host_runtime.hpp"

#ifdef SYLE_KERNEL
namespace syle::mach::detail_rt {

    namespace {
        void *krnl_phys_to_virt(uint64_t hpa) noexcept {
            return krnl::mem::view(hpa).get();
        }

        vm_slot *guest_manager(void *ctx) noexcept {
            return ctx ? static_cast<umach_kernel_runtime *>(ctx)->manager : nullptr;
        }
    }  // namespace

    unsigned detect_phys_addr_bits() noexcept {
        const unsigned bits = krnl::cpu::caps().phys_bits;
        return (bits >= 36u && bits <= 52u) ? bits : 39u;
    }

    bool krnl_guest_gpa_rw(void *ctx, uint64_t gpa, void *buf, size_t len, bool write) noexcept {
        auto *manager = guest_manager(ctx);
        return manager && syle::guest_gpa_rw(manager->memory(), krnl_phys_to_virt, gpa, buf, len, write);
    }

    bool krnl_gva_to_gpa(void *ctx, uint64_t cr0, uint64_t cr3, uint64_t gva, uint64_t &out_gpa) noexcept {
        auto *manager = guest_manager(ctx);
        return manager && syle::guest_gva_to_gpa(manager->memory(), krnl_phys_to_virt, cr0, cr3, gva, out_gpa);
    }

    bool krnl_guest_gva_read(void *ctx, uint64_t gva, void *out, size_t len, const hv_sregs &sregs) noexcept {
        auto *manager = guest_manager(ctx);
        return manager && syle::guest_gva_rw(manager->memory(), krnl_phys_to_virt, gva, out, len, false, sregs);
    }

    bool krnl_guest_gva_write(void *ctx, uint64_t gva, const void *in, size_t len, const hv_sregs &sregs) noexcept {
        auto *manager = guest_manager(ctx);
        return manager && syle::guest_gva_rw(manager->memory(), krnl_phys_to_virt, gva, const_cast<void *>(in), len,
                                             true, sregs);
    }

    bool krnl_guest_gva_prepare_write(void *ctx, uint64_t gva, size_t len, const hv_sregs &sregs,
                                      vcpu::write_span &out) noexcept {
        auto *manager = guest_manager(ctx);
        if (!manager) {
            out = {};
            return false;
        }
        return syle::guest_gva_prepare_write(manager->memory(), krnl_phys_to_virt, gva, len, sregs, out);
    }

    bool krnl_ram_range_owned(const umach_kernel_runtime &rt, uint64_t gpa, uint64_t len) noexcept {
        auto *manager = rt.manager;
        if (!manager || !manager->memory() || len == 0u || gpa > UINT64_MAX - len)
            return false;
        auto *mem = manager->memory();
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
        // Keep the complete slice reserved until every page has been returned.
        // A retry sees zeroes for pages already released, even after PMM reuse.
        bool release_span(umach_kernel_runtime &rt, size_t idx) noexcept {
            const auto span = rt.guest_page_spans[idx];
            bool released = true;
            for (size_t n = span.pages; n; --n) {
                auto &pa = rt.guest_pages[span.base + n - 1u];
                if (!pa) continue;
                if (krnl::mem::free(pa)) pa = 0;
                else released = false;
            }
            if (!released) return false;
            for (size_t i = idx + 1u; i < rt.guest_page_span_count; ++i)
                rt.guest_page_spans[i - 1u] = rt.guest_page_spans[i];
            rt.guest_page_spans[--rt.guest_page_span_count] = {};
            rt.guest_pages_used = 0u;
            if (rt.guest_page_span_count) {
                const auto &last = rt.guest_page_spans[rt.guest_page_span_count - 1u];
                rt.guest_pages_used = last.base + last.pages;
            }
            return true;
        }
    }  // namespace

    bool krnl_retry_guest_pages(umach_kernel_runtime &rt) noexcept {
        bool ok = true;
        for (size_t i = rt.guest_page_span_count; i; --i) {
            if (rt.guest_page_spans[i - 1u].rollback && !release_span(rt, i - 1u)) ok = false;
        }
        return ok;
    }

    namespace {
        umach_kernel_runtime *resolve_mem_runtime(void *ctx, uint64_t vm_id) noexcept {
            if (!ctx || !vm_id)
                return nullptr;
            const auto &table = *static_cast<const mem_pool_table *>(ctx);
            const size_t idx = static_cast<size_t>(vm_id - 1u);
            if (!table.slots || idx >= table.count)
                return nullptr;
            auto *rt = table.slots[idx];
            if (!rt || static_cast<uint64_t>(rt->index) + 1u != vm_id)
                return nullptr;
            return rt;
        }

        /* ---- mem_backend_ops for global vmm::quota (routed by vm_id) ---- */
        bool krnl_mem_alloc(void *ctx, uint64_t vm_id, uint64_t sz, uint32_t, hv_phys_ext &out) noexcept {
            if (!sz || (sz & 4095u) != 0)
                return false;
            auto *rtp = resolve_mem_runtime(ctx, vm_id);
            if (!rtp)
                return false;
            auto &rt = *rtp;
            const size_t pages = static_cast<size_t>(sz / 4096u);
            if (!rt.guest_pages || pages > rt.page_capacity || !krnl_retry_guest_pages(rt) ||
                rt.guest_page_span_count >= ::vmm::quota::kMaxGrants)
                return false;
            size_t base = 0u;
            size_t idx = 0u;
            for (; idx < rt.guest_page_span_count; ++idx) {
                const auto &sp = rt.guest_page_spans[idx];
                if (sp.base - base >= pages) break;
                base = sp.base + sp.pages;
            }
            if (base > rt.page_capacity - pages) return false;
            // Reserve before acquisition. Until publication the host owns this
            // rollback record, because quota has not issued a grant yet.
            for (size_t i = rt.guest_page_span_count; i > idx; --i)
                rt.guest_page_spans[i] = rt.guest_page_spans[i - 1u];
            ++rt.guest_page_span_count;
            auto &span = rt.guest_page_spans[idx];
            span = {base, 0u, true};
            for (size_t i = 0; i < pages; ++i) {
                const uint64_t pa = krnl::mem::alloc();
                if (pa) {
                    rt.guest_pages[base + i] = pa;
                    ++span.pages;
                    if (idx + 1u == rt.guest_page_span_count) rt.guest_pages_used = base + span.pages;
                }
                const auto va = pa ? krnl::mem::view(pa) : krnl::ptr<std::byte>{};
                if (!va) {
                    (void)release_span(rt, idx); // On refusal the span remains marked for rollback.
                    return false;
                }
                zero_page(va.get());
            }
            span.rollback = false;
            out = {0u, sz, &rt.guest_pages[base]};
            return true;
        }

        free_rc krnl_mem_try_free(void *ctx, uint64_t vm_id, const hv_phys_ext &ext) noexcept {
            if (ext.hpa || !ext.pages || !ext.size || (ext.size & 4095u) != 0)
                return free_rc::locked;
            auto *rtp = resolve_mem_runtime(ctx, vm_id);
            if (!rtp || !rtp->guest_pages)
                return free_rc::locked;
            auto &rt = *rtp;
            const size_t pages = static_cast<size_t>(ext.size / 4096u);
            for (size_t i = 0; i < rt.guest_page_span_count; ++i) {
                const auto &span = rt.guest_page_spans[i];
                if (!span.rollback && span.pages == pages && ext.pages == rt.guest_pages + span.base)
                    return release_span(rt, i) ? free_rc::ok : free_rc::retry;
            }
            return free_rc::locked;
        }

        constexpr mem_backend_ops kKernelMemOps{krnl_mem_alloc, krnl_mem_try_free};

        /* ---- stage2_table_ops / stage2_control_ops for managed slat ---- */
        uint64_t krnl_ept_alloc(void *ctx, unsigned, uint64_t) noexcept {
            auto &pool = *static_cast<stage2_pages *>(ctx);
            if (pool.used >= kMaxEptPages)
                return 0;
            const uint64_t pa = krnl::mem::alloc();
            if (!pa)
                return 0;
            const auto va = krnl::mem::view(pa);
            if (!va) {
                if (!krnl::mem::free(pa)) pool.pages[pool.used++] = pa;
                return 0;
            }
            zero_page(va.get());
            pool.pages[pool.used++] = pa;
            return pa;
        }

        uint64_t *krnl_ept_map(void *, uint64_t pa) noexcept {
            // The EPT02 walker also maps translated guest RAM through this
            // callback. Table ownership is checked separately by krnl_ept_owns.
            return reinterpret_cast<uint64_t *>(krnl::mem::view(pa).get());
        }

        bool krnl_ept_owns(void *ctx, uint64_t pa) noexcept {
            const auto &pool = *static_cast<const stage2_pages *>(ctx);
            if (!pa) return false;
            for (size_t i = 0; i < pool.used; ++i) {
                if (pool.pages[i] == pa)
                    return true;
            }
            return false;
        }

        bool krnl_ept_quiescent(void *ctx) noexcept {
            return ctx && !static_cast<umach_kernel_runtime *>(ctx)->running;
        }

        bool krnl_ept_invalidate(void *ctx, uint64_t root_token) noexcept {
            if (!ctx) return false;
            const auto &rt = *static_cast<umach_kernel_runtime *>(ctx);
            return krnl_broadcast_invept(ctx, static_cast<uint16_t>(rt.index + 1u), root_token);
        }

        bool krnl_ept_detached(void *ctx) noexcept {
            if (!ctx) return false;
            const auto &rt = *static_cast<umach_kernel_runtime *>(ctx);
            return rt.hwcpu_count == 0u && rt.vcpu_count == 0u;
        }

        bool krnl_ept_release_tables(void *ctx) noexcept {
            return krnl_ept_quiescent(ctx) && krnl_ept_detached(ctx) &&
                   static_cast<umach_kernel_runtime *>(ctx)->ept.release();
        }

        int krnl_mem_service_drain(void *ctx) {
            if (!krnl_ept_quiescent(ctx) || !krnl_ept_detached(ctx)) return -SYLE_GUEST_EQUARANTINED;
            return krnl_retry_guest_pages(*static_cast<umach_kernel_runtime *>(ctx)) ? 0 : -SYLE_GUEST_EQUARANTINED;
        }

        constexpr hv_instance_service kKernelMemService{krnl_mem_service_drain};
    }  // namespace

    void krnl_mem_on_unbind(void *ctx) noexcept {
        auto *manager = guest_manager(ctx);
        if (manager && manager->memory())
            (void)manager->memory()->try_close();
    }

    void krnl_mem_on_destroy(void *ctx) noexcept {
        if (!ctx) __builtin_trap();
        auto &rt = *static_cast<umach_kernel_runtime *>(ctx);
        if (rt.root) {
            // shutdown's final callback cannot report a failure: never drop a live owner.
            if (rt.root->close() != hv_status::ok)
                __builtin_trap();
            rt.root->~domain();
            rt.root = nullptr;
        }
        rt.slat_held = false;
        rt.slat_ready = false;
        rt.mem_provider = nullptr;
    }

    const mem_backend_ops &krnl_mem_backend_ops() noexcept {
        return kKernelMemOps;
    }

    stage2_table_ops stage2_pages::tables() noexcept {
        return {this, krnl_ept_alloc, krnl_ept_map, krnl_ept_owns};
    }

    bool stage2_pages::release() noexcept {
        bool ok = true;
        for (size_t i = 0; i < used; ++i) {
            if (!pages[i]) continue;
            if (krnl::mem::free(pages[i])) pages[i] = 0;
            else ok = false;
        }
        if (ok) used = 0;
        return ok;
    }

    stage2_control_ops krnl_stage2_control_ops(umach_kernel_runtime &rt) noexcept {
        return {&rt, krnl_ept_quiescent, krnl_ept_invalidate, krnl_ept_detached, krnl_ept_release_tables};
    }

    const hv_instance_service &krnl_mem_service() noexcept {
        return kKernelMemService;
    }

}  // namespace syle::mach::detail_rt
#endif
