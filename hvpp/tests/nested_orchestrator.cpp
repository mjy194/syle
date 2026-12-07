#include <type_traits>
#include <cassert>
#include <cstdio>
#include <cstring>

#include "../vm/nested/orchestrator.hpp"

extern "C" void log_text(const char *) {}
extern "C" void log_hex(uint64_t) {}
namespace syle::diag { void direct() noexcept {} }

namespace {

    struct fake_vm_env {
            nested_l1_context cpus[2]{};
            nested_l1_context *current{};
            cpu_control_state mode[2]{};
            vmx_nested_glue_io glue_io{};
            syle::vm_profile profile{};
            uint64_t vmcs_written_field{};
            uint64_t vmcs_written_val{};
            unsigned vmcs_write_calls{};
            unsigned clear_calls{};
    };

    fake_vm_env *g_env = nullptr;

    bool fake_clear_vmcs(uint64_t) {
        if (g_env)
            ++g_env->clear_calls;
        return true;
    }

    bool fake_wr(uint32_t field, uint64_t val) {
        if (!g_env)
            return false;
        g_env->vmcs_written_field = field;
        g_env->vmcs_written_val = val;
        ++g_env->vmcs_write_calls;
        return true;
    }

    bool fake_rd_cb(void *ctx, uint32_t field, uint64_t *val) {
        auto *env = static_cast<fake_vm_env *>(ctx);
        if (!env || !val)
            return false;
        *val = field;
        return true;
    }

    bool fake_wr_cb(void *ctx, uint32_t field, uint64_t val) {
        auto *env = static_cast<fake_vm_env *>(ctx);
        if (!env)
            return false;
        env->vmcs_written_field = field;
        env->vmcs_written_val = val;
        ++env->vmcs_write_calls;
        return true;
    }

    bool fake_read_reg(uint64_t *gpr, unsigned reg, uint64_t *out) {
        if (!gpr || !out || reg >= 16u)
            return false;
        *out = gpr[reg];
        return true;
    }

    syle_vm_nested_config snapshot_env(void *raw) {
        auto *env = static_cast<fake_vm_env *>(raw);
        syle_vm_nested_config cfg{};
        cfg.glue_io = &env->glue_io;
        cfg.cpus = env->cpus;
        cfg.current = &env->current;
        cfg.cpu_count = 2u;
        cfg.physical_bits = 39u;
        cfg.secondary_caps = UINT64_C(0x7fffffff);
        cfg.enabled = true;
        cfg.virtual_timer = true;
        cfg.cap_timer_shift = 5u;
        cfg.l1_pic_active = true;
        cfg.insn_ctx = env;
        cfg.vmcs_read = fake_rd_cb;
        cfg.vmcs_write = fake_wr_cb;
        syle::vm_nested::apply_profile(cfg, env->profile);
        return cfg;
    }

    void test_profile_projection_and_caps() {
        fake_vm_env env{};
        env.profile = syle::vm_profile::full_pc();
        env.profile.smp = true;
        env.current = &env.cpus[0];
        env.cpus[0].l1_mode = &env.mode[0];
        env.mode[0].cr4 = 0x2000u;
        env.mode[0].ia32e = true;

        const syle_vm_nested_config cfg = snapshot_env(&env);
        const vmx_nested_glue g = syle::vm_nested::orchestrator::build_glue(cfg);
        assert(g.enabled && g.smp && g.shadow_large && g.virtual_vpid && g.switched_pmu && g.ordering_cache);
        assert(g.virtual_timer && g.cpu_count == 2u && g.physical_bits == 39u);

        const vmx_nested_caps_config caps = syle::vm_nested::orchestrator::build_caps(cfg);
        assert(caps.windows_profile && caps.vmx_timer_enabled && caps.timer_shift == 5u);

        const vmx_nested_insn_io io = syle::vm_nested::orchestrator::build_insn_io(cfg);
        assert(io.l1_vmxe_active && io.l1_ia32e && io.l1_pic_active);
        uint64_t val = 0;
        assert(io.vmcs_read && io.vmcs_read(io.ctx, 0x681eu, &val) && val == 0x681eu);
        assert(io.vmcs_write && io.vmcs_write(io.ctx, 0x681eu, 0x1234u) && env.vmcs_written_val == 0x1234u);
    }

    void test_other_cpu_owns_region() {
        nested_l1_context cpus[2]{};
        cpus[0].vmcs.root = true;
        cpus[0].vmcs.on_region = 0x10000u;
        cpus[0].vmcs.active = true;
        cpus[0].vmcs.current = 0x20000u;

        cpus[1].vmcs.root = true;
        cpus[1].vmcs.on_region = 0x30000u;
        cpus[1].vmcs.active = true;
        cpus[1].vmcs.current = 0x40000u;
        cpus[1].parked_vmcs[0].active = true;
        cpus[1].parked_vmcs[0].current = 0x50000u;

        // Current CPU's own pages must NOT report conflict
        assert(!syle_vm_nested_other_cpu_owns_region(cpus, 2u, &cpus[0], 0x10000u));
        assert(!syle_vm_nested_other_cpu_owns_region(cpus, 2u, &cpus[0], 0x20000u));
        // Peer CPU's VMXON, active VMCS, and parked VMCS must report conflict
        assert(syle_vm_nested_other_cpu_owns_region(cpus, 2u, &cpus[0], 0x30000u));
        assert(syle_vm_nested_other_cpu_owns_region(cpus, 2u, &cpus[0], 0x40000u));
        assert(syle_vm_nested_other_cpu_owns_region(cpus, 2u, &cpus[0], 0x50000u));
        assert(!syle_vm_nested_other_cpu_owns_region(cpus, 2u, &cpus[0], 0x60000u));

        // Non-root peer does not own regions
        cpus[1].vmcs.root = false;
        assert(!syle_vm_nested_other_cpu_owns_region(cpus, 2u, &cpus[0], 0x30000u));
        assert(!syle_vm_nested_other_cpu_owns_region(cpus, 2u, &cpus[0], 0x40000u));
    }

    void test_bind_ops_msr_and_trace() {
        fake_vm_env env{};
        g_env = &env;
        env.profile = syle::vm_profile::minimal();
        env.profile.smp = false;
        env.glue_io.clear_vmcs = fake_clear_vmcs;
        env.current = &env.cpus[0];
        env.cpus[0].l1_mode = &env.mode[0];
        env.mode[0].cr4 = 0x2000u;
        env.mode[0].ia32e = true;

        vmx_nested_engine engine{};
        syle_nested_ops ops{};
        syle::vm_nested::orchestrator orch{};
        assert(orch.bind(engine, &env, snapshot_env, false, ops));
        assert(ops.handle_insn && ops.handle_msr && ops.quiesce && ops.release && ops.enter_l2_slice);

        // Failed re-bind (null snapshot or second engine) must preserve the active binding
        syle_nested_ops dummy_ops{};
        assert(!orch.bind(engine, nullptr, nullptr, false, dummy_ops));
        vmx_nested_engine engine2{};
        assert(!orch.bind(engine2, nullptr, nullptr, false, dummy_ops));
        assert(!orch.bind(engine2, &env, snapshot_env, false, dummy_ops));

        // Read IA32_VMX_BASIC (0x480) via syle_vm_nested_read_msr
        uint64_t gpr[15]{};
        gpr[2] = 0x480u;
        assert(syle_vm_nested_read_msr(&ops, gpr, 0x4000u, 2u, fake_wr));
        assert(env.vmcs_written_field == 0x681eu && env.vmcs_written_val == 0x4002u);
        assert((gpr[0] | (gpr[3] << 32)) != 0u);
        // Wrong instruction length must be rejected
        assert(!syle_vm_nested_read_msr(&ops, gpr, 0x4000u, 3u, fake_wr));

        // Quiesce and release succeed cleanly
        assert(ops.quiesce(ops.ctx));
        assert(ops.release(ops.ctx));

        // Clock trace & timer counters
        syle_vm_nested_clock_trace_log log{};
        syle_vm_nested_timer_counters timers[2]{};
        syle_vm_nested_trace_timer(&timers[1], VMX_GLUE_TIMER_SUBMIT);
        syle_vm_nested_trace_timer(&timers[1], VMX_GLUE_TIMER_DELIVER);
        syle_vm_nested_trace_timer(&timers[1], VMX_GLUE_TIMER_EXPIRED);
        assert(timers[1].l2_submit == 1u && timers[1].l2_deliver == 1u && timers[1].l1_vmx_expired == 1u);

        uint64_t trace_gpr[16]{};
        trace_gpr[10] = UINT64_C(0x53594c45434c4b31);
        trace_gpr[11] = 7u;
        vmx_nested_rdtsc_result res{1000u, 200u, 1200u, 0x33u};
        syle_vm_nested_trace_rdtsc(&log, 1u, trace_gpr, 999u, &res, timers, fake_read_reg);
        assert(log.count == 1u && log.entries[0].index == 7u && log.entries[0].owner == 1u);
        assert(log.entries[0].host_ref == 1000u && log.entries[0].host_exit_tsc == 999u);
        assert(log.entries[0].timer.l2_submit == 1u);

        // Ring-0 CS must not be recorded
        res.cs = 0x10u;
        syle_vm_nested_trace_rdtsc(&log, 1u, trace_gpr, 999u, &res, timers, fake_read_reg);
        assert(log.count == 1u);
        g_env = nullptr;
    }

}  // namespace

static_assert(!std::is_copy_constructible_v<syle::vm_nested::orchestrator>);
static_assert(!std::is_copy_assignable_v<syle::vm_nested::orchestrator>);
static_assert(!std::is_move_constructible_v<syle::vm_nested::orchestrator>);
static_assert(!std::is_move_assignable_v<syle::vm_nested::orchestrator>);
template <class T>
concept can_bind_rvalue = requires(T &&t, vmx_nested_engine &e, syle_nested_ops &o) {
    static_cast<T &&>(t).bind(e, nullptr, nullptr, false, o);
};
template <class T>
concept can_build_insn_io_rvalue = requires(T &&c) {
    syle::vm_nested::orchestrator::build_insn_io(static_cast<T &&>(c));
};
static_assert(!can_bind_rvalue<syle::vm_nested::orchestrator>);
static_assert(!can_build_insn_io_rvalue<syle_vm_nested_config>);

int main() {
    test_profile_projection_and_caps();
    test_other_cpu_owns_region();
    test_bind_ops_msr_and_trace();
    std::puts("Nested orchestrator: profile caps/glue, peer region conflict, bind_ops MSR and trace PASS");
    return 0;
}
