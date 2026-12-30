#include "host_runtime.hpp"

#ifdef SYLE_KERNEL
namespace syle::mach::detail_rt {
    constinit host_runtime g_host{};

    namespace {
        smp_call_status map_call_status(krnl::cpu::call_sts st) noexcept {
            switch (st) {
                case krnl::cpu::call_sts::ok: return smp_call_status::ok;
                case krnl::cpu::call_sts::busy: return smp_call_status::busy;
                case krnl::cpu::call_sts::timeout: return smp_call_status::timed_out_unconfirmed;
                case krnl::cpu::call_sts::offline: return smp_call_status::offline;
                case krnl::cpu::call_sts::invalid: return smp_call_status::unsupported;
                case krnl::cpu::call_sts::fault: return smp_call_status::failed;
            }
            return smp_call_status::failed;
        }
    }  // namespace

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
        return krnl::cpu::tmr::tsc();
    }

    uint64_t detect_tsc_khz() noexcept {
        return krnl::cpu::tmr::tsc_khz();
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
        const uint64_t pa = krnl::mem::alloc();
        if (!pa)
            return false;
        void *va = krnl::mem::view(pa).get();
        if (!va) {
            (void)krnl::mem::free(pa);
            return false;
        }
        zero_page(va);
        out_hpa = pa;
        out_va = va;
        return true;
    }

    void krnl_host_free_page(void *, uint64_t hpa, void *) noexcept {
        if (hpa)
            (void)krnl::mem::free(hpa);
    }

    bool krnl_host_try_free_page(void *, uint64_t hpa, void *) noexcept {
        return !hpa || krnl::mem::free(hpa);
    }

    uint64_t krnl_host_tsc_khz(void *) noexcept {
        return krnl::cpu::tmr::tsc_khz();
    }

    uint64_t krnl_host_now_ns(void *) noexcept {
        return krnl::cpu::tmr::now_ns();
    }

    uint32_t krnl_current_pcpu(void *) noexcept {
        const auto c = krnl::cpu::cur();
        return c ? c.id() : UINT32_MAX;
    }

    uint32_t krnl_pcpu_count(void *) noexcept {
        const uint32_t n = krnl::cpu::cnt();
        return n ? n : 1u;
    }

    smp_call_status krnl_call_on_pcpu(void *ctx, uint32_t pcpu_id, bool (*fn)(void *) noexcept,
                                      void *fn_ctx, uint64_t call_token) noexcept {
        if (!fn)
            return smp_call_status::failed;
        const auto self = krnl_current_pcpu(ctx);
        if (self == UINT32_MAX || pcpu_id >= krnl_pcpu_count(ctx))
            return smp_call_status::offline;
        if (pcpu_id == self)
            return fn(fn_ctx) ? smp_call_status::ok : smp_call_status::failed;
        if (!pcpu_id)
            return smp_call_status::unsupported;
        if (pcpu_id >= 1u && (pcpu_id - 1u) < HOST_AP_LIMIT) {
            const auto target = krnl::cpu::at(pcpu_id);
            auto &slot = g_host.aps[pcpu_id - 1u];
            if (!target.on() ||
                !__atomic_load_n(&slot.vmx_ready, __ATOMIC_ACQUIRE))
                return smp_call_status::offline;
            if (!call_token || (call_token >> 63u))
                return smp_call_status::unsupported;
            return map_call_status(target.call(fn, fn_ctx, call_token, 20000000u));
        }
        return smp_call_status::offline;
    }

    /* Acquire worker ownership BEFORE populating resident slot arguments,
     * so even a timed-out unretired AP call never touches caller stack memory. */
    static smp_call_status krnl_call_ap_resident(uint32_t pcpu_id, krnl::cpu::prep_fn prep, void *prep_arg,
                                                 bool (*fn)(void *) noexcept, void *resident_ctx,
                                                 hv_exit *exit = nullptr, exit_act *act = nullptr) noexcept {
        if (!fn || pcpu_id == 0u || pcpu_id >= krnl_pcpu_count(nullptr) || (pcpu_id - 1u) >= HOST_AP_LIMIT)
            return smp_call_status::offline;
        const auto target = krnl::cpu::at(pcpu_id);
        if (!target.on())
            return smp_call_status::offline;
        const uint64_t tok = target.next_token();
        if (!tok)
            return smp_call_status::offline;
        const auto st = target.call(fn, resident_ctx, prep, prep_arg, tok, 20000000u);
        if (st == krnl::cpu::call_sts::timeout) {
            __atomic_store_n(&g_host.aps[pcpu_id - 1u].quarantined_token, tok, __ATOMIC_RELEASE);
            return smp_call_status::timed_out_unconfirmed;
        }
        if (st == krnl::cpu::call_sts::ok && exit && act) {
            const auto &slot = g_host.aps[pcpu_id - 1u];
            *exit = slot.step_arg.exit;
            *act = slot.step_arg.result;
        }
        if (exit && act) {
            g_host.aps[pcpu_id - 1u].step_arg.rt = nullptr;
        }
        return map_call_status(st);
    }

    bool krnl_drain_all_aps() noexcept {
        constexpr uint32_t kDrainIters = 20000000u;
        const uint32_t n = krnl_pcpu_count(nullptr);
        for (uint32_t p = 1u; p < n && (p - 1u) < HOST_AP_LIMIT; ++p) {
            if (!krnl::cpu::at(p).drain(kDrainIters))
                return false;
            g_host.aps[p - 1u].step_arg.rt = nullptr;
            g_host.aps[p - 1u].wave_rt = nullptr;
        }
        return true;
    }

    bool krnl_remote_invept_fn(void *raw) noexcept {
        const auto *args = static_cast<const remote_invept_args *>(raw);
        if (!args)
            return false;
        return krnl_hv_pcpu_invept(args->pcpu_id, args->eptp);
    }

    bool krnl_remote_step_fn(void *raw) noexcept {
        auto *a = static_cast<remote_step_args *>(raw);
        if (!a || !a->rt || !a->rt->manager)
            return false;
        auto &rt = *a->rt;
        a->exit = {};
        const uint64_t t0 = krnl_host_now_ns(nullptr);
        if (a->round)
            a->result = krnl_step_cpu_in_round(rt, *a->round, a->vcpu_id, a->pcpu_id, a->round_deadline_ns, a->exit);
        else
            a->result = krnl_step_cpu_local(rt, a->vcpu_id, a->pcpu_id, a->exit);
        const uint64_t t1 = krnl_host_now_ns(nullptr);
        a->step_dt_ns = (t1 >= t0) ? (t1 - t0) : 0u;
        return true;
    }

    bool krnl_remote_open_fn(void *raw) noexcept {
        const auto *a = static_cast<const remote_close_args *>(raw);
        if (!a)
            return false;
        const bool ok = krnl_hv_pcpu_open(a->pcpu_id);
        if (ok && a->pcpu_id >= 1u && a->pcpu_id < krnl_pcpu_count(nullptr) && (a->pcpu_id - 1u) < HOST_AP_LIMIT)
            __atomic_store_n(&g_host.aps[a->pcpu_id - 1u].vmx_ready, 1u, __ATOMIC_RELEASE);
        return ok;
    }

    bool krnl_remote_close_fn(void *raw) noexcept {
        const auto *a = static_cast<const remote_close_args *>(raw);
        if (!a)
            return false;
        if (a->pcpu_id >= 1u && a->pcpu_id < krnl_pcpu_count(nullptr) && (a->pcpu_id - 1u) < HOST_AP_LIMIT)
            __atomic_store_n(&g_host.aps[a->pcpu_id - 1u].vmx_ready, 0u, __ATOMIC_RELEASE);
        return krnl_hv_pcpu_close(a->pcpu_id);
    }

    exit_act krnl_step_cpu_local(umach_kernel_runtime &rt, uint32_t vcpu_id, uint32_t pcpu_id, hv_exit &exit) noexcept {
        auto *g_vmm = rt.manager;
        if (!g_vmm || vcpu_id >= kMaxRuntimeVcpus)
            return exit_act::fault;
#ifdef SYLE_PERF
        auto &timing = rt.timings().cpus[vcpu_id];
        timing.begin(perf::stamp());
#endif
        const auto result = g_vmm->run_cpu(vcpu_id, pcpu_id, exit);
#ifdef SYLE_PERF
        timing.finish(perf::stamp(), exit);
#endif
        if (result.source_cpu != vcpu_id)
            return exit_act::fault;
        exit_act act = result.action;
#ifdef SYLE_NESTED_VMX
        krnl_nested_recover_entry_fault(rt, vcpu_id, exit, act);
#endif
        return act;
    }

    bool krnl_is_call_retired(void *, uint32_t pcpu_id, uint64_t call_token) noexcept {
        if (pcpu_id >= 1u && pcpu_id <= HOST_AP_LIMIT)
            return krnl::cpu::at(pcpu_id).retired(call_token);
        return false;
    }

    bool krnl_bsp_invept(uint64_t eptp) noexcept {
        return krnl_current_pcpu(nullptr) == 0u && krnl_hv_pcpu_active(0u) && krnl_hv_pcpu_invept(0u, eptp);
    }

    bool krnl_broadcast_invept(void *ctx, uint16_t, uint64_t eptp) noexcept {
#ifdef SYLE_PERF
        auto *owner = static_cast<umach_kernel_runtime *>(ctx);
        perf::shared_timer measure{owner && owner->timings().start_ns ? &owner->timings().services.shootdown : nullptr};
#endif
        const uint32_t self = krnl_current_pcpu(ctx);
        const uint32_t n = krnl_pcpu_count(ctx);
        if (self >= n)
            return false;
        bool all_ok = true;
        uint64_t failed_mask[2]{};
        auto mark_failed = [&](uint32_t pcpu_id) noexcept {
            all_ok = false;
            if (pcpu_id < krnl::cpu::kMaxCores)
                failed_mask[pcpu_id / 64u] |= (UINT64_C(1) << (pcpu_id % 64u));
        };
        // IPI-driven BSP flush when initiated from an AP. Never early-return so
        // every remaining online core still invalidates stale Stage-2 entries.
        if (self != 0u && krnl_hv_pcpu_active(0u)) {
            if (!krnl::cpu::req_bsp(eptp, 20000000u))
                mark_failed(0u);
        }
        if (krnl_hv_pcpu_active(self)) {
            if (!krnl_hv_pcpu_invept(self, eptp))
                mark_failed(self);
        }
        struct invept_prep {
            ap_context *slot;
            uint32_t pcpu_id;
            uint64_t eptp;
        };
        auto prep = +[](void *raw) noexcept {
            const auto *p = static_cast<const invept_prep *>(raw);
            p->slot->invept_arg.pcpu_id = p->pcpu_id;
            p->slot->invept_arg.eptp = p->eptp;
        };
        for (uint32_t pcpu_id = 1u; pcpu_id < n && (pcpu_id - 1u) < HOST_AP_LIMIT; ++pcpu_id) {
            if (pcpu_id == self)
                continue;
            auto &slot = g_host.aps[pcpu_id - 1u];
            if (__atomic_load_n(&slot.vmx_ready, __ATOMIC_ACQUIRE) == 0u) {
                if (krnl_hv_pcpu_active(pcpu_id))
                    mark_failed(pcpu_id);
                continue;
            }
            if (!krnl::cpu::at(pcpu_id).on()) {
                mark_failed(pcpu_id);
                continue;
            }
            invept_prep pc{&slot, pcpu_id, eptp};
            const auto st = krnl_call_ap_resident(pcpu_id, prep, &pc, krnl_remote_invept_fn, &slot.invept_arg);
            if (st != smp_call_status::ok)
                mark_failed(pcpu_id);
        }
        __atomic_store_n(&g_host.invept_failed_mask[0], failed_mask[0], __ATOMIC_RELEASE);
        __atomic_store_n(&g_host.invept_failed_mask[1], failed_mask[1], __ATOMIC_RELEASE);
        return all_ok;
    }

    bool krnl_kick_pcpu(void *ctx, uint32_t pcpu_id) noexcept {
        if (pcpu_id >= krnl_pcpu_count(ctx))
            return false;
        if (pcpu_id == krnl_current_pcpu(ctx))
            return true;
        return krnl::cpu::at(pcpu_id).kick();
    }

    bool krnl_clock_sample(void *, uint64_t &out_ns, uint64_t &out_epoch) noexcept {
        out_ns = krnl_host_now_ns(nullptr);
        out_epoch = 1u;
        return true;
    }

    void krnl_coord_lock(umach_kernel_runtime &rt) noexcept {
        auto &lock = rt.coord_lock;
        for (;;) {
            if (__atomic_exchange_n(&lock, 1u, __ATOMIC_ACQUIRE) == 0u)
                return;
            while (__atomic_load_n(&lock, __ATOMIC_RELAXED) != 0u)
                __asm__ volatile("pause" ::: "memory");
        }
    }

    void krnl_coord_unlock(umach_kernel_runtime &rt) noexcept {
        __atomic_store_n(&rt.coord_lock, 0u, __ATOMIC_RELEASE);
    }

    exit_act krnl_step_cpu_in_round(umach_kernel_runtime &rt, const vm::parallel_round &round, uint32_t vcpu_id,
                                    uint32_t pcpu_id, uint64_t deadline_ns, hv_exit &exit) noexcept {
        auto *g_vmm = rt.manager;
        if (!g_vmm || vcpu_id >= kMaxRuntimeVcpus)
            return exit_act::fault;
        struct hook_ctx {
            umach_kernel_runtime &rt;
            uint32_t vcpu_id;
        } hctx{rt, vcpu_id};
        const vcpu::step_hooks hooks{
            &hctx,
            [](void *raw) noexcept { krnl_coord_unlock(static_cast<hook_ctx *>(raw)->rt); },
            [](void *raw) noexcept {
                auto &ctx = *static_cast<hook_ctx *>(raw);
#ifdef SYLE_PERF
                const auto start = perf::stamp();
#endif
                krnl_coord_lock(ctx.rt);
#ifdef SYLE_PERF
                ctx.rt.timings().cpus[ctx.vcpu_id].current.relock = perf::stamp() - start;
#endif
                ctx.rt.current_step_vcpu = ctx.vcpu_id;
            },
        };
        exit_act last_act = exit_act::cont;
        for (;;) {
            const uint64_t now_ns = krnl_host_now_ns(nullptr);
            if (now_ns >= deadline_ns || __atomic_load_n(&rt.par_stop, __ATOMIC_ACQUIRE) != 0u)
                break;
#ifdef SYLE_PERF
            auto &timing = rt.timings().cpus[vcpu_id];
            const auto lock_start = perf::stamp();
#endif
            krnl_coord_lock(rt);
#ifdef SYLE_PERF
            timing.acquire.add(perf::stamp() - lock_start);
#endif
            if (__atomic_load_n(&rt.par_stop, __ATOMIC_ACQUIRE) != 0u) {
                krnl_coord_unlock(rt);
                break;
            }
            if (rt.pc_fw_registered &&
                (vcpu_id == 0u || now_ns >= rt.par_last_poll_ns + UINT64_C(50000))) {
                rt.par_last_poll_ns = now_ns;
#ifdef SYLE_PERF
                perf::timer measure{rt.timings().services.poll};
#endif
                if (auto *bsp = g_vmm->cpu(0u); bsp && bsp->apic()) {
                    for (uint32_t e = rt.pc_fw.take_eoi_count(); e > 0u; --e)
                        bsp->apic()->eoi();
                }
                rt.pc_fw.poll_pit0();
                rt.pc_fw.poll_hpet();
                if (rt.uart_registered) {
                    if (rt.uart.rc > 0u)
                        (void)linux_uart_tick(&rt.uart, 1u);
                    rt.pc_fw.set_irq_level(4u, linux_uart_irq_level(&rt.uart));
                }
                if (rt.virtio_disk_registered)
                    rt.pc_fw.set_irq_level(5u, !(rt.virtio_disk.command & 0x400u) && rt.virtio_disk.isr != 0u);
            }
            if (!g_vmm->guest_vm().cpu_runnable(vcpu_id)) {
                krnl_coord_unlock(rt);
                for (unsigned p = 0u; p < 64u; ++p)
                    __asm__ volatile("pause" ::: "memory");
                continue;
            }
            rt.current_step_vcpu = vcpu_id;
            rt.pending_pio[vcpu_id] = {};
            hv_exit step_exit{};
            const uint64_t t0 = krnl_host_now_ns(nullptr);
#ifdef SYLE_PERF
            timing.begin(perf::stamp());
#endif
            const auto result = g_vmm->guest_vm().run_in_round(round, vcpu_id, pcpu_id, step_exit, hooks);
#ifdef SYLE_PERF
            timing.finish(perf::stamp(), step_exit);
#endif
            const uint64_t t1 = krnl_host_now_ns(nullptr);
            const bool step_retired = (result.source_cpu == vcpu_id);
            exit_act act = step_retired ? result.action : exit_act::fault;
#ifdef SYLE_NESTED_VMX
            krnl_nested_recover_entry_fault(rt, vcpu_id, step_exit, act);
#endif
            auto &pf = rt.perf;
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
            auto &pio_done = rt.pending_pio[vcpu_id];
            const auto comp = classify_step_completion(step_retired, act);
            if (comp == step_completion::publish && !rt.pc_fw.poweroff_requested()) {
                if (pio_done.has_fwcfg_sel) rt.fw_cfg_selector = pio_done.fwcfg_sel;
                if (pio_done.has_fwcfg_cursor) rt.fw_cfg_cursor = pio_done.fwcfg_cursor;
                if (pio_done.has_fwcfg_dma_hi) rt.fw_cfg_dma_hi = pio_done.fwcfg_dma_hi;
                if (pio_done.has_ramfb) {
                    rt.ramfb_addr = pio_done.ramfb_addr;
                    rt.ramfb_width = pio_done.ramfb_width;
                    rt.ramfb_height = pio_done.ramfb_height;
                    rt.ramfb_stride = pio_done.ramfb_stride;
                    rt.ramfb_active = true;
                }
                pio_done = {};
                exit = step_exit;
                last_act = act;
                krnl_coord_unlock(rt);
                if (act == exit_act::halt) {
                    for (unsigned p = 0u; p < 512u; ++p)
                        __asm__ volatile("pause" ::: "memory");
                }
                continue;
            }
            pio_done = {};
            exit = step_exit;
            last_act = act;
            __atomic_store_n(&rt.par_stop, 1u, __ATOMIC_RELEASE);
            krnl_coord_unlock(rt);
            break;
        }
        return last_act;
    }

    bool krnl_launch_ap_round_step(umach_kernel_runtime &rt, uint32_t target_pcpu, uint32_t vcpu_id,
                                   const vm::parallel_round *round, uint64_t deadline_ns) noexcept {
        if (!round || target_pcpu == 0u || target_pcpu >= krnl_pcpu_count(nullptr) || (target_pcpu - 1u) >= HOST_AP_LIMIT)
            return false;
        const auto target = krnl::cpu::at(target_pcpu);
        auto &slot = g_host.aps[target_pcpu - 1u];
        if (!target.on() || __atomic_load_n(&slot.vmx_ready, __ATOMIC_ACQUIRE) == 0u)
            return false;
        struct round_prep {
            ap_context *slot;
            umach_kernel_runtime *rt;
            uint32_t vcpu_id;
            uint32_t target_pcpu;
            const vm::parallel_round *round;
            uint64_t deadline_ns;
        } pc{&slot, &rt, vcpu_id, target_pcpu, round, deadline_ns};
        auto prep = +[](void *raw) noexcept {
            const auto *p = static_cast<const round_prep *>(raw);
            p->slot->step_arg.rt = p->rt;
            p->slot->step_arg.vcpu_id = p->vcpu_id;
            p->slot->step_arg.pcpu_id = p->target_pcpu;
            p->slot->step_arg.round = p->round;
            p->slot->step_arg.round_deadline_ns = p->deadline_ns;
            p->slot->step_arg.exit = {};
            p->slot->step_arg.result = exit_act::fault;
            p->slot->step_arg.step_dt_ns = 0u;
        };
        const uint64_t tok = target.next_token();
        if (!tok)
            return false;
        if (target.disp(krnl_remote_step_fn, &slot.step_arg, prep, &pc, tok) != krnl::cpu::call_sts::ok)
            return false;
        slot.async_token = tok;
        return true;
    }

    smp_call_status krnl_join_ap_round_step(uint32_t target_pcpu, hv_exit &exit_out, exit_act &act_out,
                                            uint64_t &dt_ns_out) noexcept {
        if (target_pcpu == 0u || target_pcpu >= krnl_pcpu_count(nullptr) || (target_pcpu - 1u) >= HOST_AP_LIMIT)
            return smp_call_status::failed;
        auto &slot = g_host.aps[target_pcpu - 1u];
        bool ok{};
        const auto st = krnl::cpu::at(target_pcpu).join(ok, 20000000u);
        if (st == krnl::cpu::call_sts::timeout) {
            __atomic_store_n(&slot.quarantined_token, slot.async_token, __ATOMIC_RELEASE);
            return smp_call_status::timed_out_unconfirmed;
        }
        slot.async_token = 0u;
        if (st == krnl::cpu::call_sts::ok && ok) {
            exit_out = slot.step_arg.exit;
            act_out = slot.step_arg.result;
            dt_ns_out = slot.step_arg.step_dt_ns;
            slot.step_arg.rt = nullptr;
            return smp_call_status::ok;
        }
        slot.step_arg.rt = nullptr;
        return smp_call_status::failed;
    }

    smp_call_status krnl_call_ap_step(umach_kernel_runtime &rt, uint32_t target_pcpu, uint32_t vcpu_id,
                                      hv_exit &exit_out, exit_act &act_out) noexcept {
        if (target_pcpu == 0u || target_pcpu >= krnl_pcpu_count(nullptr) || (target_pcpu - 1u) >= HOST_AP_LIMIT)
            return smp_call_status::failed;
        auto &slot = g_host.aps[target_pcpu - 1u];
        struct step_prep {
            ap_context *slot;
            umach_kernel_runtime *rt;
            uint32_t vcpu_id;
            uint32_t target_pcpu;
        } pc{&slot, &rt, vcpu_id, target_pcpu};
        auto prep = +[](void *raw) noexcept {
            const auto *p = static_cast<const step_prep *>(raw);
            p->slot->step_arg.rt = p->rt;
            p->slot->step_arg.vcpu_id = p->vcpu_id;
            p->slot->step_arg.pcpu_id = p->target_pcpu;
            p->slot->step_arg.round = nullptr;
            p->slot->step_arg.exit = {};
            p->slot->step_arg.result = exit_act::fault;
            p->slot->step_arg.step_dt_ns = 0u;
        };
        return krnl_call_ap_resident(target_pcpu, prep, &pc, krnl_remote_step_fn, &slot.step_arg, &exit_out, &act_out);
    }

    smp_call_status krnl_call_ap_open(uint32_t target_pcpu) noexcept {
        if (target_pcpu == 0u || target_pcpu >= krnl_pcpu_count(nullptr) || (target_pcpu - 1u) >= HOST_AP_LIMIT)
            return smp_call_status::failed;
        auto &slot = g_host.aps[target_pcpu - 1u];
        struct close_prep {
            ap_context *slot;
            uint32_t target_pcpu;
        } pc{&slot, target_pcpu};
        auto prep = +[](void *raw) noexcept {
            const auto *p = static_cast<const close_prep *>(raw);
            p->slot->close_arg.pcpu_id = p->target_pcpu;
        };
        return krnl_call_ap_resident(target_pcpu, prep, &pc, krnl_remote_open_fn, &slot.close_arg);
    }

    smp_call_status krnl_call_ap_close(uint32_t target_pcpu) noexcept {
        if (target_pcpu == 0u || target_pcpu >= krnl_pcpu_count(nullptr) || (target_pcpu - 1u) >= HOST_AP_LIMIT)
            return smp_call_status::failed;
        auto &slot = g_host.aps[target_pcpu - 1u];
        struct close_prep {
            ap_context *slot;
            uint32_t target_pcpu;
        } pc{&slot, target_pcpu};
        auto prep = +[](void *raw) noexcept {
            const auto *p = static_cast<const close_prep *>(raw);
            p->slot->close_arg.pcpu_id = p->target_pcpu;
        };
        return krnl_call_ap_resident(target_pcpu, prep, &pc, krnl_remote_close_fn, &slot.close_arg);
    }

}  // namespace syle::mach::detail_rt
#endif
