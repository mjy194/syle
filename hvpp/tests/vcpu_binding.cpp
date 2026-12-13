#include <cassert>
#include <cstdio>
#include <cstring>

#include "../hv/abi/cpu_abi.h"
#include "../hv/vmx/cpu_native.h"
#include "../vmm.hpp"

static lvs_state banks[3];

struct machine {
        syle::vmm *root;
        lvs_state *bank;
        unsigned entries{}, releases{};
        bool stop_in_entry{}, recurse{}, fail_restore{}, recurse_capture{};
        lvs_ops ops{};
        lvn_context *native{};
        bool publish_exit{};
};

static int prepare(void *, uint64_t) {
    return 0;
}

static int empty(void *) {
    return 0;
}

static const guest_backend backend{prepare, empty, empty, empty, nullptr, nullptr, nullptr};

static int acquire(void *) {
    return 0;
}

static int release(void *x) {
    ++static_cast<machine *>(x)->releases;
    return 0;
}

static const hv_instance_resources resources{acquire, release};

static bool save(void *x, uint8_t *p) {
    auto &m = *static_cast<machine *>(x);
    if (m.recurse_capture) {
        m.recurse_capture = false;
        auto *cpu = m.root->cpu(0);
        assert(!m.bank->host_dirty);  // Reentry before the hardware marks host dirty.
        assert(lvs_run(m.bank, &m.ops) == LVS_BAD_STATE);
        cpu->request_stop();
        assert(!cpu->stopped() && !cpu->state() && !cpu->resume());
        assert(!m.root->close_cpu(0, m.bank));
    }
    std::memset(p, 0, sizeof(lvs_image::fx));
    return true;
}

static bool load(void *x, const uint8_t *p) {
    auto &m = *static_cast<machine *>(x);
    return !(m.fail_restore && p == m.bank->host.fx);
}

static bool read(void *, uint32_t, uint64_t *p) {
    *p = 17;
    return true;
}

static bool write(void *, uint32_t, uint64_t) {
    return true;
}

static bool enter(void *x) {
    auto &m = *static_cast<machine *>(x);
    ++m.entries;
    if (m.publish_exit)
        m.native->exit = {
            0x1000,     0x1234,    0x202, 0, 0, 0, 10, 2, CPU_EXIT_BASIC | CPU_EXIT_LENGTH | CPU_EXIT_EVENTS,
            0x80000020, 0x80000021};
    auto *cpu = m.root->cpu(0);
    if (m.stop_in_entry)
        cpu->request_stop();
    if (m.recurse) {
        assert(lvs_run(m.bank, &m.ops) == LVS_BAD_STATE);
        assert(!m.root->close_cpu(0, m.bank));
    }
    return true;
}

static lvs_result external(void *x, lvs_state *bank, const lvs_ops *ops) {
    assert(bank == static_cast<machine *>(x)->bank);
    return syle_hvcpu_run_raw(bank, ops);
}

static void init(machine &m, syle::vmm &root, lvs_state &bank) {
    m.root = &root;
    m.bank = &bank;
    m.ops = {&m, save, load, read, write, enter};
    assert(root.initialize(1, &backend, &m, &resources, &m));
    assert(!root.bind_cpu(0, &bank));
    assert(root.enable() == 0 && lvs_init(&bank));
    assert(root.bind_cpu(0, &bank) && root.bind_cpu(0, &bank));
}


namespace {
    struct phase_b_typed_backend {
            static constexpr syle::hv_vendor vendor = syle::hv_vendor::intel_vmx;
            struct cpu_state {
                    uint32_t id{};
                    int32_t pcpu{-1};
                    uint64_t root_token{};
                    syle::hv_gprs gprs{};
                    syle::hv_xstate xstate{};
                    uint64_t msrs[LVS_MSR_COUNT]{};
            };
            static inline uint32_t run_calls[2]{};
            static inline bool fail_host_dirty{};
            static inline uint32_t bind_calls{};
            static inline uint32_t unbind_calls{};

            static syle::hv_status probe(syle::hv_caps &c) noexcept {
                c.vendor = vendor;
                c.max_pcpus = 2u;
                c.has_ept_npt = true;
                return syle::hv_status::ok;
            }
            static syle::hv_status enable_pcpu(uint32_t) noexcept { return syle::hv_status::ok; }
            static syle::hv_status disable_pcpu(uint32_t) noexcept { return syle::hv_status::ok; }
            static syle::hv_status mmu_init(const syle::host_ops &, const syle::hv_caps &, uint16_t,
                                            uint64_t &root_pa, uint64_t &root_token) noexcept {
                root_pa = 0x100000ull;
                root_token = 0x10001eull;
                return syle::hv_status::ok;
            }
            static syle::hv_status mmu_destroy(uint64_t) noexcept { return syle::hv_status::ok; }
            static syle::hv_status mmu_map(uint64_t, uint64_t, uint64_t, uint64_t, syle::mem_perm) noexcept {
                return syle::hv_status::ok;
            }
            static syle::hv_status mmu_unmap(uint64_t, uint64_t, uint64_t) noexcept { return syle::hv_status::ok; }
            static syle::hv_status mmu_protect(uint64_t, uint64_t, uint64_t, syle::mem_perm) noexcept {
                return syle::hv_status::ok;
            }
            static syle::hv_status mmu_flush(uint16_t, uint64_t) noexcept { return syle::hv_status::ok; }
            static syle::hv_status cpu_init(cpu_state &s, uint32_t id, uint64_t tok) noexcept {
                s = {};
                s.id = id;
                s.pcpu = -1;
                s.root_token = tok;
                s.xstate.layout_version = syle::kHvXstateLayoutV1;
                s.xstate.supported_mask = syle::kHvXstateCapXcr0 | syle::kHvXstateCapFxsave;
                s.xstate.xcr0 = 1u;
                return syle::hv_status::ok;
            }
            static syle::hv_status cpu_destroy(cpu_state &s) noexcept {
                if (s.pcpu >= 0)
                    return syle::hv_status::busy;
                s = {};
                s.pcpu = -1;
                return syle::hv_status::ok;
            }
            static inline bool fail_bind_hw_fault = false;
            static inline void (*on_bind_hook)(void *) = nullptr;
            static inline void *on_bind_ctx = nullptr;
            static syle::hv_status cpu_bind(cpu_state &s, uint32_t pcpu) noexcept {
                if (fail_bind_hw_fault)
                    return syle::hv_status::hw_fault;
                ++bind_calls;
                if (on_bind_hook)
                    on_bind_hook(on_bind_ctx);
                s.pcpu = static_cast<int32_t>(pcpu);
                return syle::hv_status::ok;
            }
            static syle::hv_status cpu_unbind(cpu_state &s) noexcept {
                ++unbind_calls;
                s.pcpu = -1;
                return syle::hv_status::ok;
            }
            static syle::hv_status cpu_get_regs(cpu_state &s, syle::hv_gprs &out) noexcept {
                out = s.gprs;
                return syle::hv_status::ok;
            }
            static syle::hv_status cpu_set_regs(cpu_state &s, const syle::hv_gprs &in) noexcept {
                s.gprs = in;
                return syle::hv_status::ok;
            }
            static syle::hv_status cpu_get_sregs(cpu_state &, syle::hv_sregs &out) noexcept {
                out = {};
                return syle::hv_status::ok;
            }
            static syle::hv_status cpu_set_sregs(cpu_state &, const syle::hv_sregs &) noexcept {
                return syle::hv_status::ok;
            }
            static syle::hv_status cpu_get_msr(cpu_state &s, uint32_t msr, uint64_t &val) noexcept {
                for (unsigned i = 0; i < LVS_MSR_COUNT; ++i) {
                    if (lvs_msr_ids[i] == msr) {
                        val = s.msrs[i];
                        return syle::hv_status::ok;
                    }
                }
                return syle::hv_status::unsupported;
            }
            static syle::hv_status cpu_set_msr(cpu_state &s, uint32_t msr, uint64_t val) noexcept {
                for (unsigned i = 0; i < LVS_MSR_COUNT; ++i) {
                    if (lvs_msr_ids[i] == msr) {
                        s.msrs[i] = val;
                        return syle::hv_status::ok;
                    }
                }
                return syle::hv_status::unsupported;
            }
            static syle::hv_status cpu_get_xstate(cpu_state &s, syle::hv_xstate &out) noexcept {
                out = s.xstate;
                return syle::hv_status::ok;
            }
            static inline bool fail_set_xstate = false;
            static inline syle::hv_status fail_set_xstate_status = syle::hv_status::invalid_arg;
            static inline uint64_t last_run_xcr0 = 0;
            static syle::hv_status cpu_set_xstate(cpu_state &s, const syle::hv_xstate &in) noexcept {
                if (fail_set_xstate)
                    return fail_set_xstate_status;
                s.xstate = in;
                return syle::hv_status::ok;
            }
            static syle::hv_status cpu_set_controls(cpu_state &, const syle::hv_cpu_controls &) noexcept {
                return syle::hv_status::ok;
            }
            static syle::hv_status cpu_inject_event(cpu_state &, const syle::hv_event &) noexcept {
                return syle::hv_status::ok;
            }
            static syle::hv_status cpu_request_irq_window(cpu_state &, bool) noexcept { return syle::hv_status::ok; }
            static syle::hv_status cpu_run(cpu_state &s, syle::hv_exit &out) noexcept {
                if (s.pcpu < 0)
                    return syle::hv_status::not_bound;
                if (s.id < 2u)
                    ++run_calls[s.id];
                last_run_xcr0 = s.xstate.xcr0;
                if (fail_host_dirty)
                    return syle::hv_status::host_dirty;
                s.gprs.rip = 0x4000u + static_cast<uint64_t>(s.id) * 0x100u;
                s.gprs.rflags = 0x202u;
                out = {};
                out.reason = s.id == 0u ? syle::exit_reason::cpuid : syle::exit_reason::hlt;
                out.raw_reason = s.id == 0u ? 10u : 12u;
                out.insn_len = s.id == 0u ? 2u : 1u;
                return syle::hv_status::ok;
            }
    };

    void test_phase_b_bsp_ap_typed_run_and_xstate_equivalence() {
        phase_b_typed_backend::run_calls[0] = 0;
        phase_b_typed_backend::run_calls[1] = 0;
        phase_b_typed_backend::bind_calls = 0;
        phase_b_typed_backend::unbind_calls = 0;

        syle::hv host_hv{};
        syle::host_ops hops{};
        assert(host_hv.init_backend<phase_b_typed_backend>(hops) == syle::hv_status::ok);
        syle::hvmem stage2{};
        assert(stage2.init(host_hv, 1u) == syle::hv_status::ok);

        lvs_state bsp_bank{}, ap_bank{};
        assert(lvs_init(&bsp_bank) && lvs_init(&ap_bank));

        syle::vcpu bsp(0u, bsp_bank);
        syle::vcpu ap(1u, ap_bank);
        assert(bsp.attach_hv(host_hv, stage2) == syle::hv_status::ok);
        assert(ap.attach_hv(host_hv, stage2) == syle::hv_status::ok);
        assert(bsp.bind_pcpu(0u) == syle::hv_status::ok);
        assert(ap.bind_pcpu(1u) == syle::hv_status::ok);

        // Trapping legacy C-bank ops: proves vcpu::run_exit does NOT call legacy hvcpu::run(const lvs_ops*).
        lvs_ops trap_ops{};
        trap_ops.save_fx = [](void *, uint8_t *) -> bool { assert(false); return false; };
        trap_ops.load_fx = [](void *, const uint8_t *) -> bool { assert(false); return false; };
        trap_ops.read_msr = [](void *, uint32_t, uint64_t *) -> bool { assert(false); return false; };
        trap_ops.write_msr = [](void *, uint32_t, uint64_t) -> bool { assert(false); return false; };
        trap_ops.enter = [](void *) -> bool { assert(false); return false; };

        // BSP (id=0, pcpu=0) and AP (id=1, pcpu=1) execute through hvcpu::run(hv_exit&).
        const auto bsp_res = bsp.run_exit(0u, &trap_ops);
        assert(bsp_res.status == LVS_EXIT && bsp_res.exit.reason == 10u && bsp_res.exit.rip == 0x4000u &&
               bsp_res.exit.owner_cpu == 0u && phase_b_typed_backend::run_calls[0] == 1u);

        const auto ap_res = ap.run_exit(1u, &trap_ops);
        assert(ap_res.status == LVS_EXIT && ap_res.exit.reason == 12u && ap_res.exit.rip == 0x4100u &&
               ap_res.exit.owner_cpu == 1u && phase_b_typed_backend::run_calls[1] == 1u);

        // Direct run_typed path on both BSP and AP.
        syle::hv_exit bsp_ex{}, ap_ex{};
        assert(bsp.run_typed(bsp_ex) == syle::hv_status::ok && bsp_ex.reason == syle::exit_reason::cpuid);
        assert(ap.run_typed(ap_ex) == syle::hv_status::ok && ap_ex.reason == syle::exit_reason::hlt);
        assert(phase_b_typed_backend::run_calls[0] == 2u && phase_b_typed_backend::run_calls[1] == 2u);

        // Independent write_extended proof via vcpu::state()->stage_extended() + run_exit():
        // read back via typed hvcpu BEFORE any typed write.
        lvs_image legacy_in{};
        for (size_t i = 0; i < syle::kHvXstateFxsaveBytes; ++i)
            legacy_in.fx[i] = static_cast<uint8_t>((i * 13u + 5u) & 0xffu);
        legacy_in.fx[512] = 3u;
        for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
            legacy_in.msr[i] = 0x90000000ull + i * 0x101u;
        assert(bsp.state() && bsp.state()->stage_extended(legacy_in));
        const auto ext_run = bsp.run_exit(0u, &trap_ops);
        assert(ext_run.status == LVS_EXIT);

        syle::hv_xstate xs_out{};
        assert(bsp.hv_cpu()->get_xstate(xs_out) == syle::hv_status::ok);
        assert(xs_out.xstate_bv == 3u);
        for (size_t i = 0; i < syle::kHvXstateFxsaveBytes; ++i)
            assert(xs_out.fxsave[i] == legacy_in.fx[i]);
        for (unsigned i = 0; i < LVS_MSR_COUNT; ++i) {
            uint64_t val = 0;
            assert(bsp.hv_cpu()->get_msr(lvs_msr_ids[i], val) == syle::hv_status::ok && val == legacy_in.msr[i]);
        }

        // Invalid XSAVE header rejection (reserved bytes 520..575 non-zero, or non-legacy xstate_bv bits)
        // must fail closed in prepare() without entering the backend or mutating hv_xstate.
        for (unsigned case_id = 0; case_id < 2u; ++case_id) {
            lvs_state bad_bank{};
            bad_bank.ready = true;
            bad_bank.guest_valid = true;
            syle::vcpu bad_cpu(0u, bad_bank);
            assert(bad_cpu.attach_hv(host_hv, stage2) == syle::hv_status::ok);
            assert(bad_cpu.bind_pcpu(0u) == syle::hv_status::ok);
            lvs_image bad_ext = legacy_in;
            if (case_id == 0u)
                bad_ext.fx[520] = 1u;
            else
                bad_ext.fx[512] = 0x10u;
            assert(bad_cpu.state() && bad_cpu.state()->stage_extended(bad_ext));
            const uint32_t runs_before_bad = phase_b_typed_backend::run_calls[0];
            const auto bad_res = bad_cpu.run_exit(0u, &trap_ops);
            assert(bad_res.status == LVS_BAD_STATE && bad_cpu.stopped());
            assert(phase_b_typed_backend::run_calls[0] == runs_before_bad);
            syle::hv_xstate bad_chk{};
            assert(bad_cpu.hv_cpu()->get_xstate(bad_chk) == syle::hv_status::ok && bad_chk.fxsave[0] == 0u &&
                   bad_chk.xstate_bv == syle::kHvXstateLegacyBvMask);
            assert(bad_cpu.close());
        }

        // Independent read_extended proof: write a distinct pattern via typed hvcpu, read back via vcpu::state().
        syle::hv_xstate xs_in{};
        xs_in.layout_version = syle::kHvXstateLayoutV1;
        xs_in.supported_mask = syle::kHvXstateCapXcr0 | syle::kHvXstateCapFxsave;
        xs_in.xcr0 = 3u;
        xs_in.xstate_bv = 2u;
        for (size_t i = 0; i < syle::kHvXstateFxsaveBytes; ++i)
            xs_in.fxsave[i] = static_cast<uint8_t>((i * 7u + 0x21u) & 0xffu);
        assert(bsp.hv_cpu()->set_xstate(xs_in) == syle::hv_status::ok);
        for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
            assert(bsp.hv_cpu()->set_msr(lvs_msr_ids[i], 0xA5000000ull + i * 0x203u) == syle::hv_status::ok);

        lvs_image legacy_out{};
        assert(bsp.state() && bsp.state()->read_extended(legacy_out));
        assert(legacy_out.fx[512] == 2u && legacy_out.fx[520] == 0u);
        for (size_t i = 0; i < syle::kHvXstateFxsaveBytes; ++i)
            assert(legacy_out.fx[i] == xs_in.fxsave[i]);
        for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
            assert(legacy_out.msr[i] == 0xA5000000ull + i * 0x203u);

        // Dirty-gated sync_native_xcr0 + mirror_native_xcr0:
        // set_xstate mirrors to native.guest_xcr0, non-dirty native.guest_xcr0 does NOT clobber hv_xstate.xcr0,
        // and XSETBV (guest_xcr0_dirty = true) is immediately reflected on state()->read(CPU_XCR0) & get_xstate().
        lvn_context xcr0_native{};
        fbd_bank xcr0_dbg{};
        vcpu_gp_event xcr0_gp{};
        vcpu_debug_pf xcr0_pf{};
        struct vcpu_event_commit xcr0_ev{};
        xcr0_native.enabled = 1u;
        xcr0_native.extra_cr4 = (1u << 18);
        xcr0_native.guest_xcr0 = 1u;
        const cpu_state_binding xcr0_binding{&xcr0_native, &xcr0_dbg, &xcr0_gp, &xcr0_pf, &xcr0_ev};
        assert(bsp.bind_state(xcr0_binding));
        xs_in.xcr0 = 3u;
        assert(bsp.hv_cpu()->set_xstate(xs_in) == syle::hv_status::ok);
        assert(xcr0_native.guest_xcr0 == 3u && !xcr0_native.guest_xcr0_dirty);
        xcr0_native.guest_xcr0 = 1u; // stale without dirty flag
        assert(bsp.hv_cpu()->sync_native_xcr0() == syle::hv_status::ok);
        syle::hv_xstate xcr0_chk{};
        assert(bsp.hv_cpu()->get_xstate(xcr0_chk) == syle::hv_status::ok && xcr0_chk.xcr0 == 3u);
        xcr0_native.guest_xcr0 = 1u;
        xcr0_native.guest_xcr0_dirty = true; // simulated XSETBV exit
        uint64_t reg_xcr0 = 0;
        assert(bsp.state() && bsp.state()->read(CPU_XCR0, reg_xcr0) && reg_xcr0 == 1u && !xcr0_native.guest_xcr0_dirty);
        assert(bsp.hv_cpu()->get_xstate(xcr0_chk) == syle::hv_status::ok && xcr0_chk.xcr0 == 1u);
        // Verify missing kHvXstateCapXcr0 rejects read/stage/set_xcr0 up front without consuming pending dirty
        // or failing the vCPU, and restoring the capability lets stage(CPU_XCR0) -> prepare() commit cleanly.
        syle::hv_xstate no_xcr0_cap = xs_in;
        no_xcr0_cap.supported_mask = syle::kHvXstateCapFxsave;
        assert(bsp.hv_cpu()->set_xstate(no_xcr0_cap) == syle::hv_status::ok);
        xcr0_native.guest_xcr0 = 3u;
        xcr0_native.guest_xcr0_dirty = true;
        assert(bsp.hv_cpu()->set_xcr0(3u) == syle::hv_status::unsupported && xcr0_native.guest_xcr0_dirty);
        assert(bsp.hv_cpu()->has_pending_native_xcr0());
        assert(bsp.hv_cpu()->sync_native_xcr0() == syle::hv_status::unsupported && xcr0_native.guest_xcr0_dirty);
        {
            const uint32_t runs_before_nocap = phase_b_typed_backend::run_calls[0];
            syle::hv_exit nocap_ex{};
            assert(bsp.run_typed(nocap_ex) == syle::hv_status::unsupported && xcr0_native.guest_xcr0_dirty);
            assert(phase_b_typed_backend::run_calls[0] == runs_before_nocap);
        }
        assert(bsp.state() && !bsp.state()->read(CPU_XCR0, reg_xcr0) && !bsp.state()->stage(CPU_XCR0, 3u));
        assert(xcr0_native.guest_xcr0_dirty && bsp.state()->valid() && !bsp.state()->pending());
        {
            // Missing kHvXstateCapXcr0 + pending dirty on run_exit(ops) must fail closed without falling back to legacy ops.
            lvs_state xcap_bank{};
            xcap_bank.ready = true;
            xcap_bank.guest_valid = true;
            syle::vcpu xcap(0u, xcap_bank);
            assert(xcap.attach_hv(host_hv, stage2) == syle::hv_status::ok);
            assert(xcap.bind_pcpu(0u) == syle::hv_status::ok);
            lvn_context xcap_nat{};
            fbd_bank xcap_dbg{};
            vcpu_gp_event xcap_gp{};
            vcpu_debug_pf xcap_pf{};
            struct vcpu_event_commit xcap_ev{};
            xcap_nat.enabled = 1u;
            xcap_nat.extra_cr4 = (1u << 18);
            const cpu_state_binding xcap_binding{&xcap_nat, &xcap_dbg, &xcap_gp, &xcap_pf, &xcap_ev};
            assert(xcap.bind_state(xcap_binding));
            assert(xcap.hv_cpu()->set_xstate(no_xcr0_cap) == syle::hv_status::ok);
            xcap_nat.guest_xcr0 = 3u;
            xcap_nat.guest_xcr0_dirty = true;
            const uint32_t runs_before_xcap = phase_b_typed_backend::run_calls[0];
            const auto xcap_res = xcap.run_exit(0u, &trap_ops);
            assert(xcap_res.status == LVS_BAD_STATE && xcap.stopped());
            assert(phase_b_typed_backend::run_calls[0] == runs_before_xcap && xcap_nat.guest_xcr0_dirty);
            assert(xcap.close());
        }
        assert(bsp.hv_cpu()->set_xstate(xs_in) == syle::hv_status::ok && !xcr0_native.guest_xcr0_dirty);
        assert(bsp.state() && bsp.state()->stage(CPU_XCR0, 1u));
        const auto xcr0_stage_run = bsp.run_exit(0u, &trap_ops);
        assert(xcr0_stage_run.status == LVS_EXIT && !bsp.stopped());
        assert(bsp.hv_cpu()->get_xstate(xcr0_chk) == syle::hv_status::ok && xcr0_chk.xcr0 == 1u);
        assert(xcr0_native.guest_xcr0 == 1u && !xcr0_native.guest_xcr0_dirty);

        // Round 9 regression: get_xstate() returning busy during bind_pcpu must NOT drop guest_xcr0_dirty.
        xcr0_native.guest_xcr0 = 3u;
        xcr0_native.guest_xcr0_dirty = true;
        struct busy_xcr0_ctx {
            syle::hvcpu *hc;
            lvn_context *nat;
            bool saw_busy;
            bool dirty_kept;
        } bctx{bsp.hv_cpu(), &xcr0_native, false, false};
        phase_b_typed_backend::on_bind_ctx = &bctx;
        phase_b_typed_backend::on_bind_hook = [](void *raw) {
            auto *ctx = static_cast<busy_xcr0_ctx *>(raw);
            syle::hv_xstate tmp{};
            ctx->saw_busy = (ctx->hc->get_xstate(tmp) == syle::hv_status::busy);
            ctx->dirty_kept = ctx->nat->guest_xcr0_dirty;
        };
        assert(bsp.bind_pcpu(1u) == syle::hv_status::ok);
        phase_b_typed_backend::on_bind_hook = nullptr;
        phase_b_typed_backend::on_bind_ctx = nullptr;
        assert(bctx.saw_busy && bctx.dirty_kept && xcr0_native.guest_xcr0_dirty);
        assert(bsp.hv_cpu()->get_xstate(xcr0_chk) == syle::hv_status::ok && xcr0_chk.xcr0 == 3u &&
               !xcr0_native.guest_xcr0_dirty);
        assert(bsp.bind_pcpu(0u) == syle::hv_status::ok);

        // Round 10 regression: direct run_typed() must sync dirty guest_xcr0 before cpu_run,
        // and both run_typed() and run_exit() must fail closed if XCR0 sync fails.
        xcr0_native.guest_xcr0 = 1u;
        xcr0_native.guest_xcr0_dirty = true;
        syle::hv_exit direct_xcr0_exit{};
        const uint32_t runs_before_sync = phase_b_typed_backend::run_calls[0];
        assert(bsp.run_typed(direct_xcr0_exit) == syle::hv_status::ok);
        assert(phase_b_typed_backend::run_calls[0] == runs_before_sync + 1u);
        assert(phase_b_typed_backend::last_run_xcr0 == 1u && !xcr0_native.guest_xcr0_dirty);

        xcr0_native.guest_xcr0 = 3u;
        xcr0_native.guest_xcr0_dirty = true;
        phase_b_typed_backend::fail_set_xstate = true;
        assert(bsp.run_typed(direct_xcr0_exit) == syle::hv_status::invalid_arg);
        assert(phase_b_typed_backend::run_calls[0] == runs_before_sync + 1u && xcr0_native.guest_xcr0_dirty);
        phase_b_typed_backend::fail_set_xstate = false;
        assert(bsp.hv_cpu()->sync_native_xcr0() == syle::hv_status::ok && !xcr0_native.guest_xcr0_dirty);

        // Verify run_exit() (normal vcpu::run_impl path) also fails closed when sync_native_xcr0() fails.
        lvs_state xfail_bank{};
        xfail_bank.ready = true;
        xfail_bank.guest_valid = true;
        syle::vcpu xfail(0u, xfail_bank);
        assert(xfail.attach_hv(host_hv, stage2) == syle::hv_status::ok);
        assert(xfail.bind_pcpu(0u) == syle::hv_status::ok);
        lvn_context xfail_nat{};
        fbd_bank xfail_dbg{};
        vcpu_gp_event xfail_gp{};
        vcpu_debug_pf xfail_pf{};
        struct vcpu_event_commit xfail_ev{};
        xfail_nat.enabled = 1u;
        xfail_nat.extra_cr4 = (1u << 18);
        xfail_nat.guest_xcr0 = 3u;
        xfail_nat.guest_xcr0_dirty = true;
        const cpu_state_binding xfail_binding{&xfail_nat, &xfail_dbg, &xfail_gp, &xfail_pf, &xfail_ev};
        assert(xfail.bind_state(xfail_binding));
        phase_b_typed_backend::fail_set_xstate = true;
        phase_b_typed_backend::fail_set_xstate_status = syle::hv_status::unsupported;
        const auto xcr0_fail_res = xfail.run_exit(0u, &trap_ops);
        phase_b_typed_backend::fail_set_xstate = false;
        phase_b_typed_backend::fail_set_xstate_status = syle::hv_status::invalid_arg;
        assert(xcr0_fail_res.status == LVS_BAD_STATE && xfail.stopped());
        assert(phase_b_typed_backend::run_calls[0] == runs_before_sync + 1u && xfail_nat.guest_xcr0_dirty);
        assert(xfail.close());

        // Round 12 regression: a typed vCPU that was bound and then unbound must fail closed on run_exit()
        // rather than falling back to the legacy ops->enter branch.
        lvs_state ub_bank{};
        ub_bank.ready = true;
        ub_bank.guest_valid = true;
        syle::vcpu ub(0u, ub_bank);
        assert(ub.attach_hv(host_hv, stage2) == syle::hv_status::ok);
        assert(ub.bind_pcpu(0u) == syle::hv_status::ok);
        assert(ub.unbind_pcpu() == syle::hv_status::ok && ub.hv_cpu()->bound_pcpu() < 0);
        const auto ub_res = ub.run_exit(0u, &trap_ops);
        assert(ub_res.status == LVS_BAD_STATE && !ub.stopped() && phase_b_typed_backend::run_calls[0] == runs_before_sync + 1u);
        assert(ub.close());

        // Cross-pCPU handoff for both BSP and AP, then clean release.
        assert(bsp.bind_pcpu(1u) == syle::hv_status::ok && bsp.hv_cpu()->bound_pcpu() == 1);
        assert(ap.bind_pcpu(0u) == syle::hv_status::ok && ap.hv_cpu()->bound_pcpu() == 0);
        // Host restore failure (hv_status::host_dirty) must propagate to bank->host_dirty and LVS_HOST_DIRTY.
        phase_b_typed_backend::fail_host_dirty = true;
        const auto dirty_res = ap.run_exit(0u, &trap_ops);
        phase_b_typed_backend::fail_host_dirty = false;
        assert(dirty_res.status == LVS_HOST_DIRTY && ap_bank.host_dirty && ap.hv_cpu()->quarantined());
        assert(!ap.close());
        ap_bank.host_dirty = false;

        // Direct run_typed() must also propagate hv_status::host_dirty into bank->host_dirty and stop the vCPU.
        syle::hv_exit bsp_dirty_exit{};
        phase_b_typed_backend::fail_host_dirty = true;
        assert(bsp.run_typed(bsp_dirty_exit) == syle::hv_status::host_dirty);
        phase_b_typed_backend::fail_host_dirty = false;
        assert(bsp_bank.host_dirty && bsp.stopped() && bsp.hv_cpu()->quarantined());
        // Round 11 + Phase D2 regression: state() must return nullptr when failed/host_dirty/closed,
        // and an idle vcpu whose hvcpu is quarantined must reject state reads/stages and run_exit().
        assert(bsp.state() == nullptr);
        bsp_bank.host_dirty = false;
        assert(bsp.state() == nullptr);
        {
            lvs_state q_bank{};
            q_bank.ready = true;
            q_bank.guest_valid = true;
            syle::vcpu qcpu(0u, q_bank);
            assert(qcpu.attach_hv(host_hv, stage2) == syle::hv_status::ok);
            phase_b_typed_backend::fail_bind_hw_fault = true;
            assert(qcpu.bind_pcpu(0u) == syle::hv_status::hw_fault);
            phase_b_typed_backend::fail_bind_hw_fault = false;
            assert(qcpu.hv_cpu()->quarantined());
            auto *qs = qcpu.state();
            assert(qs != nullptr);
            uint64_t qreg = 0u;
            lvs_image qimg{};
            assert(!qs->read(CPU_STAR, qreg));
            assert(!qs->stage(CPU_STAR, 0u));
            assert(!qs->read_extended(qimg));
            assert(!qs->stage_extended(qimg));
            assert(qcpu.run_exit(0u, &trap_ops).status == LVS_BAD_STATE);
            assert(qcpu.close());
            assert(qcpu.state() == nullptr);
        }
        bsp_bank.host_dirty = true;
        assert(!bsp.close());
        bsp_bank.host_dirty = false;
        assert(bsp.close() && ap.close());
        assert(bsp.state() == nullptr && ap.state() == nullptr);
        assert(stage2.destroy(host_hv) == syle::hv_status::ok);
        host_hv.shutdown_backend();
    }
}  // namespace

int main() {
    syle::vmm a, b;
    machine first{}, second{};
    init(first, a, banks[0]);
    init(second, b, banks[1]);
    assert(a.cpu(0) != b.cpu(0));
    assert(!a.bind_cpu(1, &banks[0]) && !a.bind_cpu(SYLE_GUEST_MAX_VCPUS, &banks[2]));
    auto *cpu = a.cpu(0);
    auto handle = a.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(handle > 0 && a.call(1, SYLE_GUEST_START, handle, 0) == 0);
    assert(a.call(1, SYLE_GUEST_STOP, handle, 0) == 0 && cpu->stopped());
    assert(lvs_run(&banks[0], &first.ops) == LVS_BAD_STATE && !first.entries);
    assert(a.call(1, SYLE_GUEST_START, handle, 0) == 0 && !cpu->stopped());
    cpu->request_stop();
    assert(a.call(1, SYLE_GUEST_STEP, handle, 0) == -SYLE_GUEST_ESTATE && cpu->stopped());
    assert(a.call(1, SYLE_GUEST_STOP, handle, 0) == 0);
    assert(a.call(1, SYLE_GUEST_START, handle, 0) == 0 && !cpu->stopped());
    assert(cpu->run(&first.ops) == LVS_EXIT && first.entries == 1);
    assert(lvs_run(&banks[0], &first.ops) == LVS_EXIT && first.entries == 2);
    first.stop_in_entry = true;
    assert(syle_vcpu_run_with(&banks[0], &first.ops, &first, external) == LVS_EXIT);
    assert(cpu->stopped() && lvs_run(&banks[0], &first.ops) == LVS_BAD_STATE);
    assert(lvs_run(&banks[1], &second.ops) == LVS_EXIT);
    first.stop_in_entry = false;
    assert(cpu->resume());
    first.fail_restore = true;
    assert(lvs_run(&banks[0], &first.ops) == LVS_HOST_DIRTY && banks[0].host_dirty);
    assert(!a.close_cpu(0, &banks[0]));
    assert(a.shutdown() == -SYLE_GUEST_EQUARANTINED && !first.releases);
    assert(a.cpu(0) == cpu && a.irq().has_cpu(0) && a.irq().cpu_count() == 1);
    first.fail_restore = false;
    assert(lvs_restore_host(&banks[0], &first.ops));
    assert(!cpu->resume());  // Recovery permits cleanup, not replay.
    assert(a.close_cpu(0, &banks[0]) && !banks[0].execution);
    assert(!a.irq().has_cpu(0) && a.irq().cpu_count() == 0);
    assert(a.shutdown() == 0 && first.releases == 1);
    second.recurse = true;
    assert(lvs_run(&banks[1], &second.ops) == LVS_BAD_STATE && second.entries == 2);
    assert(!b.cpu(0)->resume());
    assert(!b.close_cpu(0, &banks[0]));
    assert(b.close_cpu(0, &banks[1]) && b.shutdown() == 0);
    banks[0] = {};
    first = {};
    init(first, a, banks[0]);
    assert(lvs_run(&banks[0], &first.ops) == LVS_EXIT);
    assert(a.close_cpu(0, &banks[0]) && a.shutdown() == 0);
    banks[0] = {};
    first = {};
    init(first, a, banks[0]);
    first.recurse_capture = true;
    assert(lvs_run(&banks[0], &first.ops) == LVS_BAD_STATE);
    assert(a.cpu(0)->stopped() && !a.cpu(0)->resume());
    assert(a.close_cpu(0, &banks[0]) && a.shutdown() == 0);
    banks[0] = {};
    first = {};
    init(first, a, banks[0]);
    lvn_context native{};
    native.enabled = true;
    fbd_bank debug{};
    vcpu_gp_event gp{};
    vcpu_debug_pf pf{};
    struct vcpu_event_commit event{};
    cpu = a.cpu(0);
    assert(cpu->bind_state({&native, &debug, &gp, &pf, &event}));
    first.native = &native;
    first.publish_exit = true;
    const auto exited = cpu->run_exit(7, &first.ops);
    assert(exited.status == LVS_EXIT && exited.exit.vmcs == 0x1000);
    assert(exited.exit.owner_cpu == 7 && exited.exit.cpu_id == 0 && exited.exit.reason == 10 &&
           exited.exit.rip == 0x1234);
    assert(exited.exit.valid == (CPU_EXIT_BASIC | CPU_EXIT_LENGTH | CPU_EXIT_EVENTS));
    assert(exited.exit.vectoring == 0x80000020 && exited.exit.interruption == 0x80000021);
    first.publish_exit = false;
    const auto stale = cpu->run_exit(7, &first.ops);
    assert(stale.status == LVS_BAD_STATE && !stale.exit.valid && !stale.exit.vmcs);
    assert(cpu->stopped() && !cpu->resume());
    // Sparse bind/close/rebind keeps vm::irq() exact membership synchronized.
    banks[2] = {};
    assert(lvs_init(&banks[2]));
    assert(a.irq().has_cpu(0) && !a.irq().has_cpu(1) && !a.irq().has_cpu(2) && a.irq().cpu_count() == 1);
    assert(a.cpu(0)->lapic() == a.irq().lapic(0) && a.cpu(0)->lapic() != nullptr);
    assert(a.bind_cpu(2, &banks[2]));
    assert(a.irq().has_cpu(0) && !a.irq().has_cpu(1) && a.irq().has_cpu(2) && a.irq().cpu_count() == 2 &&
           a.irq().lapic(1) == nullptr && a.irq().lapic(2) != nullptr &&
           a.cpu(2)->lapic() == a.irq().lapic(2));
    assert(a.close_cpu(2, &banks[2]) && !a.irq().has_cpu(2) && a.irq().cpu_count() == 1 &&
           a.irq().lapic(2) == nullptr && a.cpu(2) == nullptr);
    assert(a.bind_cpu(2, &banks[2]) && a.irq().has_cpu(2) && a.irq().cpu_count() == 2 &&
           a.cpu(2)->lapic() == a.irq().lapic(2));
    // Guest destroy (vm::dispose) clears guest IRQ state without dropping bound vCPU membership.
    handle = a.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(handle > 0 && a.call(1, SYLE_GUEST_DESTROY, handle, 0) == 0);
    assert(a.irq().has_cpu(0) && !a.irq().has_cpu(1) && a.irq().has_cpu(2) && a.irq().cpu_count() == 2);
    assert(a.bind_cpu(0, &banks[0]) && a.irq().has_cpu(0) && a.irq().cpu_count() == 2);
    assert(a.close_cpu(2, &banks[2]) && !a.irq().has_cpu(2));
    assert(a.close_cpu(0, &banks[0]) && !a.irq().has_cpu(0) && a.irq().cpu_count() == 0 && a.shutdown() == 0);
    // Reusing the same retained vCPU slot across Guests resets exc_unit/idle_pol on successful dispose.
    banks[0] = {};
    first = {};
    init(first, a, banks[0]);
    struct mock_hw {
            unsigned writes{};
    } hw{};
    auto mock_write = [](void *ctx, uint32_t, uint64_t) noexcept -> bool {
        ++static_cast<mock_hw *>(ctx)->writes;
        return true;
    };
    const auto g1 = a.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(g1 > 0 && a.call(1, SYLE_GUEST_START, g1, 0) == 0);
    auto *retained = a.cpu(0);
    assert(retained->exc().stage_nmi(mock_write, &hw) && retained->exc().pending());
    assert(retained->idle().enter_halt(0x1000, 0x202, 0, mock_write, &hw) == syle::idle_rc::committed &&
           retained->idle().halted());
    const unsigned writes_g1 = hw.writes;
    assert(writes_g1 > 0);
    assert(a.call(1, SYLE_GUEST_DESTROY, g1, 0) == 0);
    assert(a.cpu(0) == retained && a.irq().has_cpu(0));
    assert(!retained->exc().pending() && !retained->idle().halted());
    const auto g2 = a.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(g2 > g1 && a.call(1, SYLE_GUEST_START, g2, 0) == 0);
    assert(a.cpu(0) == retained);
    assert(retained->exc().stage_nmi(mock_write, &hw) && retained->exc().pending());
    assert(retained->idle().enter_halt(0x2000, 0x202, 0, mock_write, &hw) == syle::idle_rc::committed &&
           retained->idle().halted());
    assert(hw.writes > writes_g1);
    assert(a.call(1, SYLE_GUEST_DESTROY, g2, 0) == 0);
    assert(!retained->exc().pending() && !retained->idle().halted());
    assert(a.close_cpu(0, &banks[0]) && !a.irq().has_cpu(0) && a.irq().cpu_count() == 0 && a.shutdown() == 0);
    test_phase_b_bsp_ap_typed_run_and_xstate_equivalence();
    std::puts(
        "vcpu/hvcpu: VM ownership, direct/ABI/external execution, stop/resume, failure retention, reentry and "
        "recreation PASS");
    return 0;
}
