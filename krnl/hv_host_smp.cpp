#include "hv_host_runtime.hpp"

#ifdef SYLE_KERNEL
namespace syle::mach::detail_rt {

        void zero_page(void *va) noexcept {
            auto *p = static_cast<volatile uint64_t *>(va);
            for (size_t i = 0; i < 4096u / sizeof(uint64_t); ++i)
                p[i] = 0;
        }

        void copy_bytes(void *dst, const void *src, size_t n) noexcept {
            auto *d = static_cast<volatile uint8_t *>(dst);
            const auto *s = static_cast<const uint8_t *>(src);
            for (size_t i = 0; i < n; ++i)
                d[i] = s[i];
        }

        uint64_t read_tsc() noexcept {
            uint32_t lo = 0, hi = 0;
            __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
            return (static_cast<uint64_t>(hi) << 32) | lo;
        }

        uint64_t detect_tsc_khz() noexcept {
            uint32_t max_leaf = 0, b = 0, c = 0, d = 0;
            __asm__ volatile("cpuid" : "=a"(max_leaf), "=b"(b), "=c"(c), "=d"(d) : "a"(0u), "c"(0u));
            if (max_leaf >= 0x15u) {
                uint32_t denom = 0, numer = 0, crystal_hz = 0, d15 = 0;
                __asm__ volatile("cpuid" : "=a"(denom), "=b"(numer), "=c"(crystal_hz), "=d"(d15) : "a"(0x15u), "c"(0u));
                if (denom != 0u && numer != 0u && crystal_hz != 0u) {
                    const uint64_t khz = (static_cast<uint64_t>(crystal_hz) / 1000u) * numer / denom;
                    if (khz >= 100000u && khz <= 10000000u)
                        return khz;
                }
            }
            if (max_leaf >= 0x16u) {
                uint32_t base_mhz = 0, max_mhz = 0, bus_mhz = 0, d16 = 0;
                __asm__ volatile("cpuid" : "=a"(base_mhz), "=b"(max_mhz), "=c"(bus_mhz), "=d"(d16) : "a"(0x16u), "c"(0u));
                const uint32_t mhz = base_mhz & 0xffffu;
                if (mhz >= 100u && mhz <= 10000u)
                    return static_cast<uint64_t>(mhz) * 1000u;
            }
            return kFallbackTscKhz;
        }

        /* Pure 64-bit TSC-to-nanosecond conversion (zero __udivti3, overflow-safe). */
        uint64_t tsc_to_ns(uint64_t tsc, uint64_t khz) noexcept {
            const uint64_t mhz = (khz >= 1000u) ? (khz / 1000u) : 1000u;
            const uint64_t q = tsc / mhz;
            const uint64_t r = tsc % mhz;
            return q * 1000u + (r * 1000u) / mhz;
        }

        /* ---- syle::host_ops for hv backend ---- */
        bool krnl_host_alloc_page(void *, uint64_t &out_hpa, void *&out_va) noexcept {
            const uint64_t pa = pmm_alloc_page();
            if (!pa)
                return false;
            void *va = paging_phys_to_virt(pa);
            if (!va) {
                (void)pmm_free_page(pa);
                return false;
            }
            zero_page(va);
            out_hpa = pa;
            out_va = va;
            return true;
        }

        void krnl_host_free_page(void *, uint64_t hpa, void *) noexcept {
            if (hpa)
                (void)pmm_free_page(hpa);
        }

        bool krnl_host_try_free_page(void *, uint64_t hpa, void *) noexcept {
            return !hpa || pmm_free_page(hpa) != 0;
        }

        uint64_t krnl_host_tsc_khz(void *) noexcept {
            if (g_rt.tsc_khz == 0u)
                g_rt.tsc_khz = detect_tsc_khz();
            return g_rt.tsc_khz;
        }

        uint64_t krnl_host_now_ns(void *) noexcept {
            const uint64_t khz = krnl_host_tsc_khz(nullptr);
            const uint64_t tsc = read_tsc();
            if (g_rt.tsc_origin == 0u)
                g_rt.tsc_origin = tsc;
            const uint64_t delta = tsc >= g_rt.tsc_origin ? (tsc - g_rt.tsc_origin) : 0u;
            return tsc_to_ns(delta, khz);
        }

        uint32_t krnl_current_pcpu(void *) noexcept {
#ifdef SYLE_HOST_SMP
            if (g_rt.host_topology_ready) {
                const uint32_t apic_id = host_apic_boot_id(g_rt.host_x2apic);
                for (uint32_t i = 0; i < g_rt.host_discovered_pcpus && i < kMaxRuntimeVcpus; ++i) {
                    if (g_rt.host_apic_ids[i] == apic_id)
                        return i;
                }
            }
#endif
            return 0u;
        }

        uint32_t krnl_pcpu_count(void *) noexcept {
            const uint32_t n = __atomic_load_n(&g_rt.host_online_pcpus, __ATOMIC_ACQUIRE);
            return n ? n : 1u;
        }

        smp_call_status krnl_call_on_pcpu(void *ctx, uint32_t pcpu_id, bool (*fn)(void *) noexcept,
                                          void *fn_ctx, uint64_t call_token) noexcept {
            if (!fn)
                return smp_call_status::failed;
            if (pcpu_id == krnl_current_pcpu(ctx))
                return fn(fn_ctx) ? smp_call_status::ok : smp_call_status::failed;
#ifdef SYLE_HOST_SMP
            if (pcpu_id >= 1u && pcpu_id <= g_rt.host_ap_count && (pcpu_id - 1u) < HOST_AP_LIMIT) {
                auto &slot = g_rt.ap_workers[pcpu_id - 1u];
                if (__atomic_load_n(&slot.online, __ATOMIC_ACQUIRE) == 0u ||
                    __atomic_load_n(&slot.vmx_failed, __ATOMIC_ACQUIRE) != 0u)
                    return smp_call_status::offline;
                uint32_t expected = 0u;
                if (!__atomic_compare_exchange_n(&slot.call_state, &expected, 1u, false,
                                                 __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
                    return smp_call_status::busy;
                const uint64_t tok = call_token ? call_token : (++slot.seq_token);
                slot.call_fn = fn;
                slot.call_ctx = fn_ctx;
                slot.call_token = tok;
                __atomic_store_n(&slot.call_state, 2u, __ATOMIC_RELEASE);
                constexpr uint32_t kWaitIters = 20000000u;
                for (uint32_t i = 0; i < kWaitIters; ++i) {
                    if (__atomic_load_n(&slot.call_state, __ATOMIC_ACQUIRE) == 0u)
                        return __atomic_load_n(&slot.call_result, __ATOMIC_ACQUIRE) != 0u
                                   ? smp_call_status::ok
                                   : smp_call_status::failed;
                    __asm__ volatile("pause" ::: "memory");
                }
                return smp_call_status::timed_out_unconfirmed;
            }
#else
            (void)call_token;
#endif
            return smp_call_status::offline;
        }

#ifdef SYLE_HOST_SMP
        /* Acquire slot ownership (call_state: 0 -> 1) BEFORE populating resident slot arguments,
         * so even a timed-out unretired AP call never touches caller stack memory. */
        template <typename PrepFn>
        smp_call_status krnl_call_ap_resident(uint32_t pcpu_id, PrepFn &&prep,
                                              bool (*fn)(void *) noexcept, void *resident_ctx) noexcept {
            if (!fn || pcpu_id == 0u || pcpu_id > g_rt.host_ap_count || (pcpu_id - 1u) >= HOST_AP_LIMIT)
                return smp_call_status::offline;
            auto &slot = g_rt.ap_workers[pcpu_id - 1u];
            if (__atomic_load_n(&slot.online, __ATOMIC_ACQUIRE) == 0u ||
                __atomic_load_n(&slot.vmx_failed, __ATOMIC_ACQUIRE) != 0u)
                return smp_call_status::offline;
            uint32_t expected = 0u;
            if (!__atomic_compare_exchange_n(&slot.call_state, &expected, 1u, false,
                                             __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
                return smp_call_status::busy;
            prep(slot);
            const uint64_t tok = ++slot.seq_token;
            slot.call_fn = fn;
            slot.call_ctx = resident_ctx;
            slot.call_token = tok;
            __atomic_store_n(&slot.call_state, 2u, __ATOMIC_RELEASE);
            constexpr uint32_t kWaitIters = 20000000u;
            for (uint32_t i = 0; i < kWaitIters; ++i) {
                if (__atomic_load_n(&slot.call_state, __ATOMIC_ACQUIRE) == 0u)
                    return __atomic_load_n(&slot.call_result, __ATOMIC_ACQUIRE) != 0u
                               ? smp_call_status::ok
                               : smp_call_status::failed;
                __asm__ volatile("pause" ::: "memory");
            }
            return smp_call_status::timed_out_unconfirmed;
        }

        bool krnl_drain_all_aps() noexcept {
            constexpr uint32_t kDrainIters = 20000000u;
            for (uint32_t i = 0; i < g_rt.host_ap_count && i < HOST_AP_LIMIT; ++i) {
                const auto &slot = g_rt.ap_workers[i];
                if (__atomic_load_n(&slot.online, __ATOMIC_ACQUIRE) == 0u)
                    continue;
                bool idle = false;
                for (uint32_t k = 0; k < kDrainIters; ++k) {
                    if (__atomic_load_n(&slot.call_state, __ATOMIC_ACQUIRE) == 0u) {
                        idle = true;
                        break;
                    }
                    __asm__ volatile("pause" ::: "memory");
                }
                if (!idle)
                    return false;
            }
            return true;
        }

        bool krnl_remote_invept_fn(void *raw) noexcept {
            const auto *args = static_cast<const remote_invept_args *>(raw);
            if (!args)
                return false;
            return krnl_hv_pcpu_invept(args->pcpu_id, args->eptp);
        }

        exit_act krnl_step_cpu_local(uint32_t vcpu_id, uint32_t pcpu_id, hv_exit &exit) noexcept;

        bool krnl_remote_step_fn(void *raw) noexcept {
            auto *a = static_cast<remote_step_args *>(raw);
            if (!a || !g_vmm)
                return false;
            a->exit = {};
            a->result = krnl_step_cpu_local(a->vcpu_id, a->pcpu_id, a->exit);
            return true;
        }

        bool krnl_remote_open_fn(void *raw) noexcept {
            const auto *a = static_cast<const remote_close_args *>(raw);
            if (!a)
                return false;
            const bool ok = (krnl_hv_pcpu_open(a->pcpu_id));
            if (ok && a->pcpu_id >= 1u && a->pcpu_id <= g_rt.host_ap_count && (a->pcpu_id - 1u) < HOST_AP_LIMIT)
                __atomic_store_n(&g_rt.ap_workers[a->pcpu_id - 1u].vmx_ready, 1u, __ATOMIC_RELEASE);
            return ok;
        }

        bool krnl_remote_close_fn(void *raw) noexcept {
            const auto *a = static_cast<const remote_close_args *>(raw);
            if (!a)
                return false;
            const bool ok = (krnl_hv_pcpu_close(a->pcpu_id));
            if (ok && a->pcpu_id >= 1u && a->pcpu_id <= g_rt.host_ap_count && (a->pcpu_id - 1u) < HOST_AP_LIMIT)
                __atomic_store_n(&g_rt.ap_workers[a->pcpu_id - 1u].vmx_ready, 0u, __ATOMIC_RELEASE);
            return ok;
        }
#endif

        exit_act krnl_step_cpu_local(uint32_t vcpu_id, uint32_t pcpu_id, hv_exit &exit) noexcept {
            if (!g_vmm)
                return exit_act::fault;
            const auto result = g_vmm->run_cpu(vcpu_id, pcpu_id, exit);
        if (result.source_cpu != vcpu_id)
            return exit_act::fault;
        exit_act act = result.action;
#ifdef SYLE_NESTED_VMX
            krnl_nested_recover_entry_fault(vcpu_id, exit, act);
#endif
            return act;
        }

        bool krnl_is_call_retired(void *ctx, uint32_t pcpu_id, uint64_t call_token) noexcept {
            if (pcpu_id == krnl_current_pcpu(ctx))
                return true;
#ifdef SYLE_HOST_SMP
            if (pcpu_id >= 1u && pcpu_id <= g_rt.host_ap_count && (pcpu_id - 1u) < HOST_AP_LIMIT) {
                const auto &slot = g_rt.ap_workers[pcpu_id - 1u];
                return __atomic_load_n(&slot.call_state, __ATOMIC_ACQUIRE) == 0u &&
                       __atomic_load_n(&slot.retired_token, __ATOMIC_ACQUIRE) == call_token;
            }
#else
            (void)call_token;
#endif
            return false;
        }

        bool krnl_broadcast_invept(void *ctx, uint16_t, uint64_t eptp) noexcept {
            const uint32_t self = krnl_current_pcpu(ctx);
            if (krnl_hv_pcpu_active(self)) {
                if (!krnl_hv_pcpu_invept(self, eptp))
                    return false;
            }
#ifdef SYLE_HOST_SMP
            for (uint32_t i = 0; i < g_rt.host_ap_count && i < HOST_AP_LIMIT; ++i) {
                const uint32_t pcpu_id = i + 1u;
                if (pcpu_id == self)
                    continue;
                auto &slot = g_rt.ap_workers[i];
                if (__atomic_load_n(&slot.online, __ATOMIC_ACQUIRE) == 0u ||
                    __atomic_load_n(&slot.vmx_ready, __ATOMIC_ACQUIRE) == 0u)
                    continue;
                const auto st = krnl_call_ap_resident(
                    pcpu_id,
                    [pcpu_id, eptp](ap_worker_slot &s) noexcept {
                        s.invept_arg.pcpu_id = pcpu_id;
                        s.invept_arg.eptp = eptp;
                    },
                    krnl_remote_invept_fn, &slot.invept_arg);
                if (st != smp_call_status::ok)
                    return false;
            }
            return true;
#else
            return krnl_pcpu_count(ctx) <= 1u;
#endif
        }

        bool krnl_kick_pcpu(void *ctx, uint32_t pcpu_id) noexcept {
            if (pcpu_id == krnl_current_pcpu(ctx))
                return true;
#ifdef SYLE_HOST_SMP
            if (pcpu_id >= 1u && pcpu_id <= g_rt.host_ap_count && (pcpu_id - 1u) < HOST_AP_LIMIT) {
                const auto &slot = g_rt.ap_workers[pcpu_id - 1u];
                if (__atomic_load_n(&slot.online, __ATOMIC_ACQUIRE) != 0u)
                    return host_apic_send(&g_rt.host_bsp_apic, slot.apic_id, 0x000040f0u);
            }
#endif
            return false;
        }

#ifdef SYLE_HOST_SMP
        void krnl_ap_ipi_handler(void *) {
            host_apic_eoi(&g_rt.host_bsp_apic);
        }

        void krnl_ap_worker_entry(void *raw) {
            auto *slot = static_cast<ap_worker_slot *>(raw);
            if (!slot)
                for (;;)
                    __asm__ volatile("cli; hlt" ::: "memory");
            host_ap_set_ipi(krnl_ap_ipi_handler, slot);
            if (!krnl_hv_pcpu_open(slot->pcpu_id)) {
                /* Fail closed: never publish online if VMX open fails on this AP. */
                __atomic_store_n(&slot->vmx_failed, 1u, __ATOMIC_RELEASE);
                for (;;)
                    __asm__ volatile("cli; hlt" ::: "memory");
            }
            __atomic_store_n(&slot->vmx_ready, 1u, __ATOMIC_RELEASE);
            __atomic_store_n(&slot->online, 1u, __ATOMIC_RELEASE);
            __atomic_add_fetch(&g_rt.host_online_pcpus, 1u, __ATOMIC_ACQ_REL);
            if (slot->handle)
                host_ap_publish_online(slot->handle);
            for (;;) {
                if (__atomic_load_n(&slot->call_state, __ATOMIC_ACQUIRE) == 2u) {
                    const auto fn = slot->call_fn;
                    void *const fn_ctx = slot->call_ctx;
                    const uint64_t tok = slot->call_token;
                    const bool ok = fn ? fn(fn_ctx) : false;
                    __atomic_store_n(&slot->call_result, ok ? 1u : 0u, __ATOMIC_RELEASE);
                    __atomic_store_n(&slot->retired_token, tok, __ATOMIC_RELEASE);
                    __atomic_store_n(&slot->call_state, 0u, __ATOMIC_RELEASE);
                } else {
                    __asm__ volatile("pause" ::: "memory");
                }
            }
        }
#endif


        bool krnl_clock_sample(void *, uint64_t &out_ns, uint64_t &out_epoch) noexcept {
            out_ns = krnl_host_now_ns(nullptr);
            out_epoch = 1u;
            return true;
        }


#ifdef SYLE_HOST_SMP
    smp_call_status krnl_call_ap_step(uint32_t target_pcpu, uint32_t vcpu_id, hv_exit &exit_out,
                                      exit_act &act_out) noexcept {
        if (target_pcpu == 0u || target_pcpu > g_rt.host_ap_count || (target_pcpu - 1u) >= HOST_AP_LIMIT)
            return smp_call_status::failed;
        auto &slot = g_rt.ap_workers[target_pcpu - 1u];
        const auto st = krnl_call_ap_resident(
            target_pcpu,
            [vcpu_id, target_pcpu](ap_worker_slot &s) noexcept {
                s.step_arg.vcpu_id = vcpu_id;
                s.step_arg.pcpu_id = target_pcpu;
                s.step_arg.exit = {};
                s.step_arg.result = exit_act::fault;
            },
            krnl_remote_step_fn, &slot.step_arg);
        if (st == smp_call_status::ok) {
            exit_out = slot.step_arg.exit;
            act_out = slot.step_arg.result;
        }
        return st;
    }

    smp_call_status krnl_call_ap_open(uint32_t target_pcpu) noexcept {
        if (target_pcpu == 0u || target_pcpu > g_rt.host_ap_count || (target_pcpu - 1u) >= HOST_AP_LIMIT)
            return smp_call_status::failed;
        auto &slot = g_rt.ap_workers[target_pcpu - 1u];
        return krnl_call_ap_resident(
            target_pcpu,
            [target_pcpu](ap_worker_slot &s) noexcept { s.close_arg.pcpu_id = target_pcpu; },
            krnl_remote_open_fn, &slot.close_arg);
    }

    smp_call_status krnl_call_ap_close(uint32_t target_pcpu) noexcept {
        if (target_pcpu == 0u || target_pcpu > g_rt.host_ap_count || (target_pcpu - 1u) >= HOST_AP_LIMIT)
            return smp_call_status::failed;
        auto &slot = g_rt.ap_workers[target_pcpu - 1u];
        return krnl_call_ap_resident(
            target_pcpu,
            [target_pcpu](ap_worker_slot &s) noexcept { s.close_arg.pcpu_id = target_pcpu; },
            krnl_remote_close_fn, &slot.close_arg);
    }
#endif

}  // namespace syle::mach::detail_rt
#endif
