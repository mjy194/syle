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
            const uint64_t t0 = krnl_host_now_ns(nullptr);
            if (a->round)
                a->result = krnl_step_cpu_in_round(*a->round, a->vcpu_id, a->pcpu_id, a->round_deadline_ns, a->exit);
            else
                a->result = krnl_step_cpu_local(a->vcpu_id, a->pcpu_id, a->exit);
            const uint64_t t1 = krnl_host_now_ns(nullptr);
            a->step_dt_ns = (t1 >= t0) ? (t1 - t0) : 0u;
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
    void krnl_coord_lock() noexcept {
        for (;;) {
            if (__atomic_exchange_n(&g_rt.coord_lock, 1u, __ATOMIC_ACQUIRE) == 0u)
                return;
            while (__atomic_load_n(&g_rt.coord_lock, __ATOMIC_RELAXED) != 0u)
                __asm__ volatile("pause" ::: "memory");
        }
    }

    void krnl_coord_unlock() noexcept {
        __atomic_store_n(&g_rt.coord_lock, 0u, __ATOMIC_RELEASE);
    }

    exit_act krnl_step_cpu_in_round(const vm::parallel_round &round, uint32_t vcpu_id, uint32_t pcpu_id,
                                    uint64_t deadline_ns, hv_exit &exit) noexcept {
        if (!g_vmm)
            return exit_act::fault;
        struct hook_ctx {
            uint32_t vcpu_id;
        } hctx{vcpu_id};
        const vcpu::step_hooks hooks{
            &hctx,
            [](void *) noexcept { krnl_coord_unlock(); },
            [](void *raw) noexcept {
                krnl_coord_lock();
                g_rt.current_step_vcpu = static_cast<hook_ctx *>(raw)->vcpu_id;
            },
        };
        exit_act last_act = exit_act::cont;
        for (;;) {
            const uint64_t now_ns = krnl_host_now_ns(nullptr);
            if (now_ns >= deadline_ns || __atomic_load_n(&g_rt.par_stop, __ATOMIC_ACQUIRE) != 0u)
                break;
            krnl_coord_lock();
            if (__atomic_load_n(&g_rt.par_stop, __ATOMIC_ACQUIRE) != 0u) {
                krnl_coord_unlock();
                break;
            }
            if (g_rt.pc_fw_registered &&
                (vcpu_id == 0u || now_ns >= g_rt.par_last_poll_ns + UINT64_C(50000))) {
                g_rt.par_last_poll_ns = now_ns;
                if (auto *bsp = g_vmm->cpu(0u); bsp && bsp->apic()) {
                    for (uint32_t e = g_rt.pc_fw.take_eoi_count(); e > 0u; --e)
                        bsp->apic()->eoi();
                }
                g_rt.pc_fw.poll_pit0();
                g_rt.pc_fw.poll_hpet();
                if (g_rt.uart_registered) {
                    if (g_rt.uart.rc > 0u)
                        (void)linux_uart_tick(&g_rt.uart, 1u);
                    g_rt.pc_fw.set_irq_level(4u, linux_uart_irq_level(&g_rt.uart));
                }
                if (g_rt.virtio_disk_registered)
                    g_rt.pc_fw.set_irq_level(5u, !(g_rt.virtio_disk.command & 0x400u) && g_rt.virtio_disk.isr != 0u);
            }
            if (!g_vmm->guest_vm().cpu_runnable(vcpu_id)) {
                krnl_coord_unlock();
                for (unsigned p = 0u; p < 64u; ++p)
                    __asm__ volatile("pause" ::: "memory");
                continue;
            }
            g_rt.current_step_vcpu = vcpu_id;
            g_rt.pending_pio[vcpu_id] = {};
            hv_exit step_exit{};
            const uint64_t t0 = krnl_host_now_ns(nullptr);
            const auto result = g_vmm->guest_vm().run_in_round(round, vcpu_id, pcpu_id, step_exit, hooks);
            const uint64_t t1 = krnl_host_now_ns(nullptr);
            const bool step_retired = (result.source_cpu == vcpu_id);
            exit_act act = step_retired ? result.action : exit_act::fault;
#ifdef SYLE_NESTED_VMX
            krnl_nested_recover_entry_fault(vcpu_id, step_exit, act);
#endif
            auto &pf = g_rt.perf;
            ++pf.steps;
            if (vcpu_id < kMaxRuntimeVcpus)
                ++pf.vcpu_steps[vcpu_id];
            const uint64_t step_dt = (t1 >= t0) ? (t1 - t0) : 0u;
            if (vcpu_id == 0u)
                pf.step_ns += step_dt;
            switch (step_exit.reason) {
                case exit_reason::io:
                    ++pf.exit_io;
                    if (vcpu_id == 0u) pf.io_ns += step_dt;
                    pf.last_io_port = static_cast<uint16_t>(step_exit.qual >> 16);
                    break;
                case exit_reason::mmio:
                case exit_reason::ept_npt_violation: {
                    ++pf.exit_mmio;
                    if (vcpu_id == 0u) pf.mmio_ns += step_dt;
                    const uint64_t pg = step_exit.guest_phys & ~UINT64_C(4095);
                    if (pg == UINT64_C(0xfee00000)) ++pf.mmio_lapic;
                    else if (pg == UINT64_C(0xfec00000)) ++pf.mmio_ioapic;
                    else if (pg == UINT64_C(0xfed00000)) ++pf.mmio_hpet;
                    else ++pf.mmio_other;
                    break;
                }
                case exit_reason::cr_access: ++pf.exit_cr8; break;
                case exit_reason::cpuid: ++pf.exit_cpuid; break;
                case exit_reason::msr_read:
                case exit_reason::msr_write: ++pf.exit_msr; break;
                case exit_reason::hlt: ++pf.exit_hlt; break;
                case exit_reason::ext_irq:
                case exit_reason::preemption_timer:
                case exit_reason::pause:
                    ++pf.exit_preempt;
                    if (vcpu_id == 0u) pf.pre_ns += step_dt;
                    break;
                case exit_reason::irq_window:
                case exit_reason::tpr_below_threshold: ++pf.exit_irq_win; break;
                default: ++pf.exit_other; break;
            }
            auto &pio_done = g_rt.pending_pio[vcpu_id];
            const auto comp = classify_step_completion(step_retired, act);
            if (comp == step_completion::publish && !g_rt.pc_fw.poweroff_requested()) {
                if (pio_done.has_fwcfg_sel) g_rt.fw_cfg_selector = pio_done.fwcfg_sel;
                if (pio_done.has_fwcfg_cursor) g_rt.fw_cfg_cursor = pio_done.fwcfg_cursor;
                if (pio_done.has_fwcfg_dma_hi) g_rt.fw_cfg_dma_hi = pio_done.fwcfg_dma_hi;
                if (pio_done.has_ramfb) {
                    g_rt.ramfb_addr = pio_done.ramfb_addr;
                    g_rt.ramfb_width = pio_done.ramfb_width;
                    g_rt.ramfb_height = pio_done.ramfb_height;
                    g_rt.ramfb_stride = pio_done.ramfb_stride;
                    g_rt.ramfb_active = true;
                }
                pio_done = {};
                exit = step_exit;
                last_act = act;
                krnl_coord_unlock();
                if (act == exit_act::halt) {
                    for (unsigned p = 0u; p < 512u; ++p)
                        __asm__ volatile("pause" ::: "memory");
                }
                continue;
            }
            pio_done = {};
            exit = step_exit;
            last_act = act;
            __atomic_store_n(&g_rt.par_stop, 1u, __ATOMIC_RELEASE);
            krnl_coord_unlock();
            break;
        }
        return last_act;
    }

    bool krnl_launch_ap_round_step(uint32_t target_pcpu, uint32_t vcpu_id,
                                   const vm::parallel_round *round, uint64_t deadline_ns) noexcept {
        if (!round || target_pcpu == 0u || target_pcpu > g_rt.host_ap_count || (target_pcpu - 1u) >= HOST_AP_LIMIT)
            return false;
        auto &slot = g_rt.ap_workers[target_pcpu - 1u];
        if (__atomic_load_n(&slot.online, __ATOMIC_ACQUIRE) == 0u ||
            __atomic_load_n(&slot.vmx_ready, __ATOMIC_ACQUIRE) == 0u ||
            __atomic_load_n(&slot.vmx_failed, __ATOMIC_ACQUIRE) != 0u)
            return false;
        uint32_t expected = 0u;
        if (!__atomic_compare_exchange_n(&slot.call_state, &expected, 1u, false,
                                         __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return false;
        slot.step_arg.vcpu_id = vcpu_id;
        slot.step_arg.pcpu_id = target_pcpu;
        slot.step_arg.round = round;
        slot.step_arg.round_deadline_ns = deadline_ns;
        slot.step_arg.exit = {};
        slot.step_arg.result = exit_act::fault;
        slot.step_arg.step_dt_ns = 0u;
        const uint64_t tok = ++slot.seq_token;
        slot.call_fn = krnl_remote_step_fn;
        slot.call_ctx = &slot.step_arg;
        slot.call_token = tok;
        __atomic_store_n(&slot.call_state, 2u, __ATOMIC_RELEASE);
        return true;
    }

    smp_call_status krnl_join_ap_round_step(uint32_t target_pcpu, hv_exit &exit_out, exit_act &act_out,
                                            uint64_t &dt_ns_out) noexcept {
        if (target_pcpu == 0u || target_pcpu > g_rt.host_ap_count || (target_pcpu - 1u) >= HOST_AP_LIMIT)
            return smp_call_status::failed;
        auto &slot = g_rt.ap_workers[target_pcpu - 1u];
        constexpr uint32_t kWaitIters = 20000000u;
        for (uint32_t i = 0u; i < kWaitIters; ++i) {
            if (__atomic_load_n(&slot.call_state, __ATOMIC_ACQUIRE) == 0u) {
                if (__atomic_load_n(&slot.call_result, __ATOMIC_ACQUIRE) == 0u)
                    return smp_call_status::failed;
                exit_out = slot.step_arg.exit;
                act_out = slot.step_arg.result;
                dt_ns_out = slot.step_arg.step_dt_ns;
                return smp_call_status::ok;
            }
            __asm__ volatile("pause" ::: "memory");
        }
        return smp_call_status::timed_out_unconfirmed;
    }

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
                s.step_arg.round = nullptr;
                s.step_arg.exit = {};
                s.step_arg.result = exit_act::fault;
                s.step_arg.step_dt_ns = 0u;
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
