#include "../hv/hvcpu.hpp"
#include "../hv/vmx/nested/vmx_nested_glue.h"
#include "../../hv/arch/x86/vmx/field_plan.h"

#include "../hv/vmx/cpu_native.h"

#include <cassert>

namespace syle::diag { void direct() noexcept {} }
extern "C" {
void log_text(const char *) {}
void log_hex(uint64_t) {}
}

namespace {
    nested_l1_context cpus[2]{};
    nested_l1_context *current = &cpus[0];
    unsigned clear_count, release_count;
    uint64_t cleared;

    bool clear(uint64_t page) {
        assert(current->cpu.page == page);
        assert(clear_count == release_count);
        cleared = page;
        ++clear_count;
        return true;
    }

    bool release(void *, uint64_t page) {
        assert(clear_count == release_count + 1 && cleared == page);
        ++release_count;
        return true;
    }
}

namespace {
    void check_caps_and_bind() {
        const auto minimal = vmx_nested_glue_caps(false, true, 0x100, false, UINT64_C(1) << 39, false, 9);
        assert(!minimal.windows_profile && !minimal.pmu_available && !minimal.extra_cr4);
        assert(!minimal.secondary_tsc_scaling && !minimal.vmx_timer_enabled && !minimal.timer_shift);
        const auto enabled = vmx_nested_glue_caps(true, true, 0x100, true, UINT64_C(1) << 39, true, 9);
        assert(enabled.windows_profile && enabled.pmu_available && enabled.extra_cr4 == 0x100);
        assert(enabled.secondary_tsc_scaling && enabled.vmx_timer_enabled && enabled.timer_shift == 9);

        vmx_nested_engine engine{};
        syle_nested_ops ops{};
        unsigned called = 0;
        vmx_nested_host_hooks hooks{};
        hooks.ctx = &called;
        hooks.enter_l2_slice = [](void *context, uint32_t id, uint64_t budget, uint64_t *consumed) {
            assert(id == 7 && budget == 13);
            ++*static_cast<unsigned *>(context);
            *consumed = 11;
            return SYLE_NESTED_CONTINUE;
        };
        assert(vmx_nested_glue_bind(&engine, &hooks, false, &ops));
        uint64_t consumed = 0;
        assert(ops.enter_l2_slice(ops.ctx, 7, 13, &consumed) == SYLE_NESTED_NOT_HANDLED && !called && !consumed);
        assert(vmx_nested_glue_bind(&engine, &hooks, true, &ops));
        assert(ops.enter_l2_slice(ops.ctx, 7, 13, &consumed) == SYLE_NESTED_CONTINUE && called == 1 && consumed == 11);
    }

    void check_pinned_ram_page() {
        struct backing {
            uint64_t pages[5][512]{};
            bool owned{true};
        } data;
        vmx_nested_ept01_page page{&data, {0x1000, 0x2000, 0x3000, 0x4000}, 0x5000, {0, 1, 2, 3},
            [](void *ctx, uint64_t p) -> void * {
                assert(p >= 0x1000 && p <= 0x5000 && !(p & 4095));
                return static_cast<backing *>(ctx)->pages[(p >> 12) - 1];
            },
            [](void *ctx, uint64_t p) {
                assert(p == 0x5000);
                return static_cast<backing *>(ctx)->owned;
            }};
        data.pages[0][0] = 0x2007;
        data.pages[1][1] = 0x3007;
        data.pages[2][2] = 0x4007;
        data.pages[3][3] = 0x5037;
        const uint64_t *view{};
        uint64_t hpa{};
        uint8_t perms{};
        assert(vmx_nested_glue_ram_page(&page, &hpa, &view, &perms));
        assert(hpa == 0x5000 && view == data.pages[4] && perms == 7);
        data.owned = false;
        assert(!vmx_nested_glue_ram_page(&page, &hpa, &view, &perms));
        data.owned = true;
        data.pages[3][3] = 0x5007;
        assert(!vmx_nested_glue_ram_page(&page, &hpa, &view, &perms));
        data.pages[3][3] = 0x5037;
        data.pages[1][1] = 0x3005;
        assert(!vmx_nested_glue_ram_page(&page, &hpa, &view, &perms));
    }

    lvn_context native{};
    uint64_t vector, flags = 0x10002;
    unsigned operation{};
    uint32_t failed_field{};
    void check_device_retire() {
        nested_l1_context cpu{};
        cpu.l1_native = &native;
        vmx_nested_glue_io io{};
        io.rd = [](uint32_t field, uint64_t *value) {
            switch (field) {
                case 0x4816: *value = 1u << 13; break;
                case 0x4408: *value = vector; break;
                case 0x681e: *value = 0x1000; break;
                case 0x6820: *value = flags; break;
                case 0x4824: *value = 0xb; break;
                default: *value = 0; break;
            }
            return true;
        };
        io.wr = [](uint32_t field, uint64_t value) {
            constexpr uint32_t fields[] = {0x6820, 0x4824, 0x681e, 0x4016};
            constexpr uint64_t values[] = {2, 8, 0x1003, 0};
            assert(operation < 4 && field == fields[operation] && value == values[operation]);
            ++operation;
            return field != failed_field;
        };
        io.read_reg = [](uint64_t *regs, unsigned i, uint64_t *value) {
            assert(regs == native.gpr && i < 16);
            *value = i;
            return true;
        };
        io.write_reg = [](uint64_t *regs, unsigned i, uint64_t value) {
            assert(regs == native.gpr && i == 2 && value == 0xabcdef && !operation);
            return true;
        };
        vmx_nested_glue glue{};
        glue.io = &io;
        vmx_nested_device_state state{};
        vector = UINT64_C(1) << 31;
        assert(!vmx_nested_glue_device_state(&glue, &cpu, &state));
        vector = 0;
        flags |= 1u << 8;
        assert(!vmx_nested_glue_device_state(&glue, &cpu, &state));
        flags &= ~(1u << 8);
        assert(vmx_nested_glue_device_state(&glue, &cpu, &state));
        assert(state.block == 0xb && state.regs[15] == 15 && state.rip == 0x1000);
        assert(vmx_nested_glue_device_retire(&glue, &cpu, &state, false, 2, 0xabcdef, 0x1003));
        assert(operation == 4);
        failed_field = 0x4824;
        operation = 0;
        assert(!vmx_nested_glue_device_retire(&glue, &cpu, &state, true, 0, 0, 0x1003));
        assert(operation == 2);  // Failed shadow write must not advance RIP or stage reentry.
    }
}

int main() {
    check_caps_and_bind();
    check_pinned_ram_page();
    check_device_retire();
    vmx_nested_glue_io io{};
    io.clear_vmcs = clear;
    io.release_page = release;
    io.fatal = [] { assert(false); };
    vmx_nested_glue glue{};
    glue.io = &io;
    glue.cpus = cpus;
    glue.current = &current;
    glue.cpu_count = 2;
    glue.enabled = true;

    cpus[0].cpu.page = cpus[0].composed_budget.vmcs = 0x1000;
    cpus[1].cpu.page = cpus[1].composed_budget.vmcs = 0x2000;
    cpus[0].composed_source = 0x301e;
    cpus[1].composed_source = 0x401e;
    cpus[1].entry.suspended = true;
    current = &cpus[1];
    vmx_nested_glue_drop_all(&glue, true);
    assert(clear_count == 1 && release_count == 1 && cleared == 0x1000 && current == &cpus[0]);
    assert(!cpus[0].cpu.page && !cpus[0].composed_source && !cpus[0].composed_budget.vmcs);
    assert(cpus[1].cpu.page == 0x2000 && cpus[1].composed_source == 0x401e);
    vmx_nested_glue_drop_all(&glue, false);
    assert(clear_count == 2 && release_count == 2 && cleared == 0x2000 && current == &cpus[0]);
    assert(!cpus[1].cpu.page && !cpus[1].composed_source && !cpus[1].composed_budget.vmcs);
    vmx_nested_glue_drop_all(&glue, false);
    assert(clear_count == 2 && release_count == 2);

    uint64_t ticks = 0;
    assert(vmx_nested_glue_preempt_ticks(&glue, &cpus[0], &ticks) && ticks > 0);
    const uint64_t ordinary = ticks;
    glue.shadow_large = true;
    assert(vmx_nested_glue_preempt_ticks(&glue, &cpus[0], &ticks) && ticks > ordinary);

    // Register-only VMREAD/VMWRITE burst contract.
    struct burst_mock {
        uint64_t gpr[15]{};
        uint32_t entry_status{1};
        uint32_t resume{0};
        uint64_t vcpu_entries{0}, ap_entries{0};
        uint64_t rip{0x1000}, flags{0x2};
        unsigned step{0};
    } bm{};
    bm.gpr[0] = 0x681eu; // RAX: field = GUEST_RIP
    bm.gpr[1] = 0x12345678u; // RCX: value
    nested_l1_context bctx{};
    assert(nvmx_init(&bctx.vmcs, 0x2000u, 0x4000u, 36u));
    bctx.vmcs.root = true;
    bctx.vmcs.active = true;
    bctx.vmcs.current = 0x4000u;
    const vmx_nested_register_burst_ops bops{
        &bm, bm.gpr, &bm.entry_status, &bm.resume, &bm.vcpu_entries, &bm.ap_entries,
        [](void *) { return true; },
        [](void *c, uint32_t f, uint64_t *v) -> bool {
            const auto *m = static_cast<const burst_mock *>(c);
            if (f == 0x4402u) { *v = (m->step == 0u) ? 25u : (m->step == 1u) ? 23u : 10u; return true; }
            if (f == 0x440eu) { *v = (1u << 10u) | (0u << 28u) | (1u << 3u); return true; } // field=reg0, data=reg1
            if (f == 0x6820u) { *v = m->flags; return true; }
            if (f == 0x0802u) { *v = 0x10u; return true; }
            if (f == 0x4816u) { *v = 0xa09bu; return true; }
            if (f == 0x6808u || f == 0x4824u || f == 0x4408u || f == 0x4016u) { *v = 0u; return true; }
            if (f == 0x440cu) { *v = 3u; return true; }
            if (f == 0x681eu) { *v = m->rip; return true; }
            return false;
        },
        [](void *c, uint32_t f, uint64_t v) -> bool {
            auto *m = static_cast<burst_mock *>(c);
            if (f == 0x6820u) { m->flags = v; return true; }
            if (f == 0x681eu) { m->rip = v; return true; }
            return false;
        },
        [](uint64_t *g, unsigned idx, uint64_t *v) -> bool { *v = g[idx]; return true; },
        [](uint64_t *g, unsigned idx, uint64_t v) -> bool { g[idx] = v; return true; },
        [](void *) { return true; },
        [](void *c) -> bool {
            auto *m = static_cast<burst_mock *>(c);
            ++m->step;
            if (m->step == 1u) m->gpr[1] = 0u;
            return true;
        },
    };
    assert(!vmx_nested_glue_register_burst(nullptr, &bops));
    assert(!vmx_nested_glue_register_burst(&bctx, nullptr));
    assert(vmx_nested_glue_register_burst(&bctx, &bops));
    assert(bm.step == 2u && bm.vcpu_entries == 2u && bm.ap_entries == 2u && bm.rip == 0x1006u);
    assert(bm.gpr[1] == 0x12345678u && bctx.last_field == 0x681eu && bctx.irq0_cost.vmx_ops == 2u);
    {
        struct dev_mock {
            bool decode_ok = false;
            unsigned width = 4u, reg = 0u;
            bool write = false;
            uint64_t fail_opcode = 0;
            unsigned fail_calls = 0, lapic_calls = 0, ioapic_calls = 0, hpet_calls = 0;
        } dm{};
        nested_l1_context dctx{};
        dctx.entry.gpa = UINT64_C(0xfee00020);
        dctx.l1_native = &native;
        vmx_nested_glue dg{};
        vmx_nested_glue_io dio{};
        dio.rd = [](uint32_t f, uint64_t *v) -> bool { *v = (f == 0x681eu) ? 0x2000u : (f == 0x4816u ? (1u << 13) : (f == 0x6820u ? 2u : 0u)); return true; };
        dio.wr = [](uint32_t, uint64_t) -> bool { return true; };
        dio.read_reg = [](uint64_t *, unsigned, uint64_t *v) -> bool { *v = 0u; return true; };
        dio.write_reg = [](uint64_t *, unsigned, uint64_t) -> bool { return true; };
        dg.io = &dio;
        vmx_nested_device_access_ops dops{
            &dm,
            [](void *c, const vmx_nested_device_state *, uint64_t, uint64_t,
               uint8_t bytes[15], size_t *sz, bool *dec, uint64_t *lin, uint64_t *nrip,
               unsigned *w, bool *wr, unsigned *rg, uint64_t *sv) -> bool {
                auto *m = static_cast<dev_mock *>(c);
                bytes[0] = 0x89; bytes[1] = 0x05; bytes[2] = 0x11; bytes[3] = 0x22;
                *sz = 4; *dec = m->decode_ok; *lin = 0xfee00020u; *nrip = 0x2004u;
                *w = m->width; *wr = m->write; *rg = m->reg; *sv = 0x55u;
                return m->decode_ok;
            },
            [](void *c, size_t, uint64_t op, uint64_t, bool, uint64_t, unsigned) {
                auto *m = static_cast<dev_mock *>(c);
                m->fail_opcode = op; ++m->fail_calls;
            },
            [](void *c, unsigned off, bool wr, uint32_t *v) -> bool {
                auto *m = static_cast<dev_mock *>(c);
                ++m->lapic_calls; assert(off == 0x20u); if (!wr) *v = 0x77u; return true;
            },
            [](void *c, unsigned, bool, uint32_t *) -> bool { ++static_cast<dev_mock *>(c)->ioapic_calls; return true; },
            [](void *c, const vmx_nested_device_state *, unsigned, unsigned, bool, uint64_t) -> bool {
                ++static_cast<dev_mock *>(c)->hpet_calls; return true;
            },
        };
        assert(!vmx_nested_glue_device_access(&dg, &dctx, UINT64_C(0xfee00000), &dops));
        assert(dm.fail_calls == 1u && dm.fail_opcode == 0x22110589u);
        dm.decode_ok = true;
        assert(vmx_nested_glue_device_access(&dg, &dctx, UINT64_C(0xfed00000), &dops) && dm.hpet_calls == 1u);
        assert(!vmx_nested_glue_device_access(&dg, &dctx, UINT64_C(0xdead0000), &dops));
    }
    {
        // Phase B: Nested L2 execution routes directly through hvcpu::run(hv_exit&) with explicit L2 boundary.
        class mock_nested_hvcpu final : public syle::hvcpu {
            public:
                mock_nested_hvcpu() noexcept : syle::hvcpu(nullptr) {}
                int32_t bound_pcpu() const noexcept override { return bound_cpu; }
                bool on_bound_pcpu() const noexcept override { return local_cpu; }
                syle::hv_status enter_nested_l2(uint64_t l1_gpa, uint64_t l2_pa, bool, uint64_t) noexcept override {
                    ++enter_l2_calls;
                    last_l1_gpa = l1_gpa;
                    last_l2_pa = l2_pa;
                    l2_active = true;
                    return syle::hv_status::ok;
                }
                syle::hv_status drain_nested_l2() noexcept override {
                    ++drain_l2_calls;
                    l2_active = false;
                    return syle::hv_status::ok;
                }
                bool nested_l2_active() const noexcept override { return l2_active; }
                syle::hv_status run(syle::hv_exit &out) noexcept override {
                    assert(l2_active);
                    ++run_calls;
                    out = {};
                    out.reason = syle::exit_reason::cpuid;
                    out.raw_reason = 10u;
                    return syle::hv_status::ok;
                }
                uint32_t enter_l2_calls{};
                uint32_t drain_l2_calls{};
                uint32_t run_calls{};
                uint64_t last_l1_gpa{};
                uint64_t last_l2_pa{};
                bool l2_active{};
                int32_t bound_cpu{0};
                bool local_cpu{true};
        } mock_hc{};

        nested_l1_context l2ctx{};
        nested_l1_context *cur = &l2ctx;
        uint64_t l1_page = 0x200000u;
        l2ctx.l1_page = &l1_page;
        l2ctx.l1_native = &native;
        l2ctx.vmcs.current = 0x300000u;
        l2ctx.vmcs.vmcs_region = 0x300000u;
        l2ctx.cpu.page = 0x400000u;
        l2ctx.entry.suspended = true;

        vmx_nested_glue_io l2io{};
        l2io.rd = [](uint32_t f, uint64_t *v) -> bool {
            if (f == 0x4402u) { *v = 10u; return true; }   // CPUID exit
            if (f == 0x6400u) { *v = 0u; return true; }
            if (f == 0x681eu) { *v = 0x5000u; return true; }
            *v = 0u;
            return true;
        };
        l2io.wr = [](uint32_t, uint64_t) -> bool { return true; };
        l2io.switch_vmcs = [](uint64_t, uint64_t) -> bool { return true; };
        l2io.can_enter = []() -> bool { return true; };
        l2io.host_safe = []() -> bool { return true; };
        l2io.clear_vmcs = [](uint64_t) -> bool { return true; };
        l2io.release_page = [](void *, uint64_t) -> bool { return true; };
        l2io.fatal = []() { assert(false); };
        // Trapping legacy C-bank enter: proves Nested L2 did NOT fall back to legacy C-bank!
        l2io.enter = [](struct nested_l1_context *, bool) -> enum lvs_result {
            assert(false);
            return LVS_BAD_STATE;
        };

        void *hv_cpus[1] = {&mock_hc};
        lvp_plan empty_plan{};
        vmx_nested_glue l2g{};
        l2g.io = &l2io;
        l2g.plan = &empty_plan;
        l2g.cpus = &l2ctx;
        l2g.current = &cur;
        l2g.cpu_count = 1u;
        l2g.enabled = true;
        l2g.hv_cpus = hv_cpus;

        // Execute suspended L2 slice via vmx_nested_glue_enter_l2_slice:
        // Note: reflect fails (no plan/vmcs12 fields populated), so nested_execute_slice drops L2 and drains.
        uint64_t consumed = 0;
        const auto st = vmx_nested_glue_enter_l2_slice(&l2g, &consumed);
        (void)st;
        assert(mock_hc.enter_l2_calls == 1u && mock_hc.last_l1_gpa == 0x300000u && mock_hc.last_l2_pa == 0x400000u);
        assert(mock_hc.run_calls == 1u);
        assert(mock_hc.drain_l2_calls >= 1u && !mock_hc.nested_l2_active());

        // Remote-AP bound vCPU on coordinator core: must NOT call hc->run() cross-pCPU,
        // must dispatch via owner enter callback while tracking L2 boundary.
        static uint32_t remote_owner_enters = 0;
        remote_owner_enters = 0;
        mock_hc.bound_cpu = 1;
        mock_hc.local_cpu = false;
        mock_hc.enter_l2_calls = 0;
        mock_hc.drain_l2_calls = 0;
        mock_hc.run_calls = 0;
        l2ctx.cpu.page = 0x400000u;
        l2ctx.entry.suspended = true;
        l2io.enter = [](struct nested_l1_context *c, bool) -> enum lvs_result {
            ++remote_owner_enters;
            if (c && c->l1_native)
                c->l1_native->entry_status = 1;
            return LVS_EXIT;
        };
        (void)vmx_nested_glue_enter_l2_slice(&l2g, &consumed);
        assert(mock_hc.enter_l2_calls == 1u);
        assert(mock_hc.run_calls == 0u);
        assert(remote_owner_enters == 1u);
        assert(mock_hc.drain_l2_calls >= 1u && !mock_hc.nested_l2_active());
    }
    return 0;
}
