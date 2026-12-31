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
        static_assert((::vmm::quota::kMaxGrants & (::vmm::quota::kMaxGrants - 1u)) == 0u,
                      "kMaxGrants must be a power of two");

        void set_page_bit(umach_kernel_runtime &rt, size_t slot) noexcept {
            rt.guest_page_bitmap[slot / 64u] |= (UINT64_C(1) << (slot & 63u));
        }

        void clear_page_bit(umach_kernel_runtime &rt, size_t slot) noexcept {
            rt.guest_page_bitmap[slot / 64u] &= ~(UINT64_C(1) << (slot & 63u));
        }

        bool krnl_mem_resolve_page(const void *ctx, uint64_t handle, size_t page_index, uint64_t &out_hpa) noexcept {
            if (!ctx || !handle)
                return false;
            const auto &rt = *static_cast<const umach_kernel_runtime *>(ctx);
            if (!rt.guest_pages || !rt.guest_slot_map || !rt.guest_page_bitmap)
                return false;
            const size_t slot_idx = static_cast<size_t>((handle - 1u) & (::vmm::quota::kMaxGrants - 1u));
            const auto &rec = rt.guest_grants[slot_idx];
            if (!rec.in_use || rec.rollback || rec.quarantined || rec.handle != handle ||
                page_index >= rec.live_pages)
                return false;
            const size_t pool_slot = rt.guest_slot_map[rec.map_base + page_index];
            if (pool_slot >= rt.page_capacity)
                return false;
            const uint64_t pa = rt.guest_pages[pool_slot];
            if (!pa)
                return false;
            out_hpa = pa;
            return true;
        }

        // Immediately return every successfully freed page slot to the bitmap and
        // compact the slot index map so only refused (quarantined) pages stay held.
        bool release_grant(umach_kernel_runtime &rt, size_t grant_idx) noexcept {
            auto &rec = rt.guest_grants[grant_idx];
            if (!rec.in_use)
                return true;
            for (size_t i = rec.live_pages; i; --i) {
                const size_t pool_slot = rt.guest_slot_map[rec.map_base + i - 1u];
                auto &pa = rt.guest_pages[pool_slot];
                if (!pa)
                    continue;
                if (krnl::mem::free(pa)) {
                    pa = 0u;
                    clear_page_bit(rt, pool_slot);
                    --rt.guest_pages_used;
                }
            }
            size_t kept = 0u;
            for (size_t i = 0u; i < rec.live_pages; ++i) {
                const size_t pool_slot = rt.guest_slot_map[rec.map_base + i];
                if (rt.guest_pages[pool_slot] != 0u)
                    rt.guest_slot_map[rec.map_base + kept++] = static_cast<uint32_t>(pool_slot);
            }
            const size_t freed = rec.live_pages - kept;
            if (freed > 0u) {
                const size_t tail_start = rec.map_base + rec.live_pages;
                const size_t old_total = rt.guest_pages_used + freed;
                for (size_t i = tail_start; i < old_total; ++i)
                    rt.guest_slot_map[i - freed] = rt.guest_slot_map[i];
                for (size_t i = rt.guest_pages_used; i < old_total; ++i)
                    rt.guest_slot_map[i] = 0u;
                for (auto &other : rt.guest_grants) {
                    if (&other != &rec && other.in_use && other.map_base > rec.map_base)
                        other.map_base -= freed;
                }
                rec.live_pages = kept;
            }
            if (kept > 0u) {
                if (!rec.rollback)
                    rec.quarantined = true;
                return false;
            }
            rec = {};
            --rt.guest_grant_count;
            return true;
        }
    }  // namespace

    bool krnl_retry_guest_pages(umach_kernel_runtime &rt) noexcept {
        bool ok = true;
        for (size_t i = 0u; i < ::vmm::quota::kMaxGrants; ++i) {
            if (rt.guest_grants[i].in_use && rt.guest_grants[i].rollback && !release_grant(rt, i))
                ok = false;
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
            if (!rt.guest_pages || !rt.guest_slot_map || !rt.guest_page_bitmap ||
                rt.page_capacity > kMaxGuestPages || pages > rt.page_capacity ||
                !krnl_retry_guest_pages(rt) || rt.guest_grant_count >= ::vmm::quota::kMaxGrants ||
                pages > rt.page_capacity - rt.guest_pages_used)
                return false;
            size_t grant_idx = ::vmm::quota::kMaxGrants;
            for (size_t i = 0u; i < ::vmm::quota::kMaxGrants; ++i) {
                if (!rt.guest_grants[i].in_use) {
                    grant_idx = i;
                    break;
                }
            }
            if (grant_idx == ::vmm::quota::kMaxGrants)
                return false;
            const uint64_t next_gen = rt.guest_grant_gen + 1u;
            if (!next_gen || (next_gen >> 58u) != 0u)
                return false;
            rt.guest_grant_gen = next_gen;
            const uint64_t handle = ((next_gen << 6u) | static_cast<uint64_t>(grant_idx)) + 1u;

            // Reserve before acquisition. Until publication the host owns this
            // rollback record, because quota has not issued a grant yet.
            auto &rec = rt.guest_grants[grant_idx];
            rec = {handle, rt.guest_pages_used, 0u, pages, true, true, false};
            ++rt.guest_grant_count;

            const size_t word_limit = (rt.page_capacity + 63u) / 64u;
            size_t word = 0u;
            for (size_t i = 0u; i < pages; ++i) {
                while (word < word_limit && rt.guest_page_bitmap[word] == ~UINT64_C(0))
                    ++word;
                if (word >= word_limit) {
                    (void)release_grant(rt, grant_idx);
                    return false;
                }
                const unsigned bit = static_cast<unsigned>(__builtin_ctzll(~rt.guest_page_bitmap[word]));
                const size_t pool_slot = word * 64u + bit;
                if (pool_slot >= rt.page_capacity) {
                    (void)release_grant(rt, grant_idx);
                    return false;
                }
                const uint64_t pa = krnl::mem::alloc();
                if (pa) {
                    rt.guest_pages[pool_slot] = pa;
                    set_page_bit(rt, pool_slot);
                    rt.guest_slot_map[rec.map_base + rec.live_pages] = static_cast<uint32_t>(pool_slot);
                    ++rec.live_pages;
                    ++rt.guest_pages_used;
                }
                const auto va = pa ? krnl::mem::view(pa) : krnl::ptr<std::byte>{};
                if (!va) {
                    (void)release_grant(rt, grant_idx);  // On refusal only failed pages remain for rollback.
                    return false;
                }
                zero_page(va.get());
            }
            rec.rollback = false;
            out = {0u, sz, nullptr, krnl_mem_resolve_page, &rt, handle};
            return true;
        }

        free_rc krnl_mem_try_free(void *ctx, uint64_t vm_id, const hv_phys_ext &ext) noexcept {
            if (ext.hpa || ext.pages || ext.page_at != krnl_mem_resolve_page || !ext.page_handle ||
                !ext.size || (ext.size & 4095u) != 0)
                return free_rc::locked;
            auto *rtp = resolve_mem_runtime(ctx, vm_id);
            if (!rtp || !rtp->guest_pages || !rtp->guest_slot_map || !rtp->guest_page_bitmap ||
                ext.page_ctx != rtp)
                return free_rc::locked;
            auto &rt = *rtp;
            const size_t pages = static_cast<size_t>(ext.size / 4096u);
            const size_t grant_idx = static_cast<size_t>((ext.page_handle - 1u) & (::vmm::quota::kMaxGrants - 1u));
            const auto &rec = rt.guest_grants[grant_idx];
            if (!rec.in_use || rec.rollback || rec.handle != ext.page_handle || rec.orig_pages != pages)
                return free_rc::locked;
            return release_grant(rt, grant_idx) ? free_rc::ok : free_rc::retry;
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
        size_t kept = 0u;
        for (size_t i = 0; i < used; ++i) {
            if (!pages[i]) continue;
            if (krnl::mem::free(pages[i])) {
                pages[i] = 0u;
            } else {
                const uint64_t pa = pages[i];
                pages[i] = 0u;
                pages[kept++] = pa;
            }
        }
        used = kept;
        return kept == 0u;
    }

    stage2_control_ops krnl_stage2_control_ops(umach_kernel_runtime &rt) noexcept {
        return {&rt, krnl_ept_quiescent, krnl_ept_invalidate, krnl_ept_detached, krnl_ept_release_tables};
    }

    const hv_instance_service &krnl_mem_service() noexcept {
        return kKernelMemService;
    }

}  // namespace syle::mach::detail_rt
#endif
