#include <cassert>
#include <cstdint>

#include "../hv/abi/hw_field.h"
#include "../vm/irq/virq.hpp"
#include "../vm/vcpu/cpu_model.hpp"
#include "../vm/vcpu/exc_unit.hpp"
#include "../vm/vcpu/idle_pol.hpp"

namespace {

    struct mock_vmcs {
            uint64_t rflags{0x202};
            uint64_t rip{0x1000};
            uint64_t blocking{0};
            uint64_t activity{0};
            uint64_t entry_intr{0};
            uint64_t entry_err{0};
            uint64_t entry_len{0};
            int fail_after{-1};
            int writes{0};
            bool reenter_exc{false};
            bool reenter_idle{false};
            syle::exc_unit *exc_ptr{};
            syle::idle_pol *idle_ptr{};

            static bool wr(void *raw, uint32_t field, uint64_t val) noexcept {
                auto *m = static_cast<mock_vmcs *>(raw);
                if (m->reenter_exc && m->exc_ptr) {
                    m->reenter_exc = false;
                    assert(!m->exc_ptr->stage_nmi(wr, raw));
                    return true;
                }
                if (m->reenter_idle && m->idle_ptr) {
                    m->reenter_idle = false;
                    assert(m->idle_ptr->retire_pause(0x202, 0, 0x2000, wr, raw) == syle::idle_rc::fatal);
                    return true;
                }
                if (m->fail_after >= 0 && m->writes >= m->fail_after)
                    return false;
                ++m->writes;
                if (field == syle_hw_field_id(SYLE_HW_GUEST_RFLAGS))
                    m->rflags = val;
                else if (field == syle_hw_field_id(SYLE_HW_GUEST_RIP))
                    m->rip = val;
                else if (field == syle_hw_field_id(SYLE_HW_GUEST_INTERRUPTIBILITY))
                    m->blocking = val;
                else if (field == syle_hw_field_id(SYLE_HW_GUEST_ACTIVITY_STATE))
                    m->activity = val;
                else if (field == syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO))
                    m->entry_intr = val;
                else if (field == syle_hw_field_id(SYLE_HW_ENTRY_ERROR_CODE))
                    m->entry_err = val;
                else if (field == syle_hw_field_id(SYLE_HW_ENTRY_INSN_LEN))
                    m->entry_len = val;
                else
                    return false;
                return true;
            }

            static bool rd(void *raw, uint32_t field, uint64_t *out) noexcept {
                auto *m = static_cast<mock_vmcs *>(raw);
                if (field == syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO))
                    *out = m->entry_intr;
                else if (field == syle_hw_field_id(SYLE_HW_ENTRY_ERROR_CODE))
                    *out = m->entry_err;
                else if (field == syle_hw_field_id(SYLE_HW_ENTRY_INSN_LEN))
                    *out = m->entry_len;
                else
                    return false;
                return true;
            }
    };

    void test_cpu_model() {
        using namespace syle;

        host_caps h{};
        h.max_basic = 1u;
        h.max_ext = 0x80000008u;
        h.basic_edx = cpu_model_cfg::kFwBaseEdx | cpu_model_cfg::kCapApic | cpu_model_cfg::kCapDe |
                      cpu_model_cfg::kCapTsc | cpu_model_cfg::kCapPse | cpu_model_cfg::kCapPge;
        h.ext_edx = cpu_model_cfg::kLinuxExtEdx;
        h.phys_bits = 39u;
        h.virt_bits = 48u;

        // Preset profiles: base, apic, apic+de, apic+de+tsc, linux.
        cpu_model base{cpu_model_cfg::firmware_base()};
        assert(base.supported(h));
        assert(base.efer_ok(0x500u) && !base.efer_ok(0x1u));

        cpuid_leaf leaf{};
        assert(base.cpuid(h, 0u, 0u, leaf) && leaf.eax == 1u && leaf.ebx == 0x756e6547u);
        assert(base.cpuid(h, 1u, 0u, leaf) && leaf.edx == cpu_model_cfg::kFwBaseEdx);
        // Out-of-range leaf clamps to leaf 1 when clamp_unknown_leaf is true.
        assert(base.cpuid(h, 0x99u, 0u, leaf) && leaf.edx == cpu_model_cfg::kFwBaseEdx);
        assert(base.cpuid(h, 0x80000008u, 0u, leaf) && leaf.eax == (32u | (48u << 8)));

        cpu_model apic_tsc{cpu_model_cfg::firmware_apic_de_tsc()};
        assert(apic_tsc.supported(h));
        assert(apic_tsc.cpuid(h, 1u, 0u, leaf));
        assert((leaf.edx & (cpu_model_cfg::kCapApic | cpu_model_cfg::kCapDe | cpu_model_cfg::kCapTsc)) ==
               (cpu_model_cfg::kCapApic | cpu_model_cfg::kCapDe | cpu_model_cfg::kCapTsc));

        // Missing host TSC rejects apic_de_tsc.
        host_caps no_tsc = h;
        no_tsc.basic_edx &= ~cpu_model_cfg::kCapTsc;
        assert(!apic_tsc.supported(no_tsc) && !apic_tsc.cpuid(no_tsc, 1u, 0u, leaf));

        // Conservative Linux profile: no clamp on unknown leaf.
        cpu_model lin{cpu_model_cfg::conservative_linux()};
        assert(lin.supported(h));
        assert(lin.cpuid(h, 0x99u, 0u, leaf) && leaf.eax == 0u && leaf.edx == 0u);
        assert(lin.cr0_ok(0x80050033u) && !lin.cr0_ok(0x10u));
        assert(lin.cr4_ok(0x6b0u) && !lin.cr4_ok(0x0u));

        // CR0/CR3/CR4/EFER atomic transitions.
        cpu_model mode{cpu_model_cfg::firmware_mode(UINT64_C(0x6f0), false)};
        cr_state cur{0x10u, 0x2000u, 0x20u, 0u, false};
        cr_state next{};
        assert(mode.cr_valid(cur, 0x100000u));

        // Setting CR0.PE|PG without EFER.LME stays 32-bit paging; ET=1 hardwired.
        assert(mode.write_cr(cur, 0x100000u, cr_reg::cr0, 0x80000001u, next));
        assert(next.cr0 == 0x80000011u && !next.ia32e && !(next.efer & cpu_model::kEferLma));

        // Cannot toggle EFER.LME while PG=1.
        cr_state bad{};
        assert(!mode.write_cr(next, 0x100000u, cr_reg::efer, 0x100u, bad));

        // Enable LME before PG, then enable PG -> enters IA-32e with LMA=1.
        assert(mode.write_cr(cur, 0x100000u, cr_reg::efer, 0x100u, next));
        assert(next.efer == 0x100u && !next.ia32e);
        cur = next;
        assert(mode.write_cr(cur, 0x100000u, cr_reg::cr0, 0x80000011u, next));
        assert(next.ia32e && (next.efer & cpu_model::kEferLma));
        // Cannot exit long mode (clear PG) once ia32e is active.
        assert(!mode.write_cr(next, 0x100000u, cr_reg::cr0, 0x11u, bad));
        // Unaligned or out-of-range CR3 rejected without mutating output.
        assert(!mode.write_cr(next, 0x100000u, cr_reg::cr3, 0x2001u, bad));
        assert(!mode.write_cr(next, 0x100000u, cr_reg::cr3, 0x100000u, bad));
        // CD=0 with NW=1 rejected.
        assert(!mode.write_cr(cur, 0x100000u, cr_reg::cr0, 0x20000011u, bad));
    }

    void test_exc_unit() {
        using namespace syle;

        exc_unit eu;
        mock_vmcs vmcs{};

        // IRQ stage, verify_entry, complete.
        assert(!eu.pending() && !eu.failed());
        assert(eu.stage_irq(0x42u, mock_vmcs::wr, &vmcs));
        assert(eu.pending() && eu.kind() == exc_kind::irq && eu.vector() == 0x42u);
        assert(vmcs.entry_intr == (0x80000000u | 0x42u));
        assert(eu.verify_entry(mock_vmcs::rd, &vmcs));
        assert(eu.complete(true, 10u, 0u, 0u, mock_vmcs::wr, &vmcs));
        assert(!eu.pending() && !eu.failed() && vmcs.entry_intr == 0u);

        // NMI stage & complete.
        assert(eu.stage_nmi(mock_vmcs::wr, &vmcs));
        assert(eu.kind() == exc_kind::nmi && eu.vector() == 2u && vmcs.entry_intr == exc_unit::kIntrInfoNmi);
        assert(eu.verify_entry(mock_vmcs::rd, &vmcs));
        assert(eu.complete(true, 1u, 0u, 0u, mock_vmcs::wr, &vmcs));
        assert(!eu.pending() && vmcs.entry_intr == 0u);

        // #GP(0) stage (sets RF, err=0, len=0, intr=0x80000b0d), verify_entry, complete.
        vmcs.rflags = 0x202u;
        assert(eu.stage_gp(vmcs.rflags, mock_vmcs::wr, &vmcs));
        assert(eu.kind() == exc_kind::gp && vmcs.rflags == 0x10202u && vmcs.entry_intr == exc_unit::kIntrInfoGp);
        assert(eu.verify_entry(mock_vmcs::rd, &vmcs));
        assert(eu.complete(true, 31u, 0u, 0u, mock_vmcs::wr, &vmcs));
        assert(!eu.pending() && vmcs.entry_intr == 0u);

        // #PF(err) stage & complete.
        assert(eu.stage_pf(0x202u, 0x5u, mock_vmcs::wr, &vmcs));
        assert(eu.kind() == exc_kind::pf && eu.error_code() == 0x5u && vmcs.entry_err == 0x5u);
        assert(eu.verify_entry(mock_vmcs::rd, &vmcs));
        assert(eu.complete(true, 14u, 0u, 0u, mock_vmcs::wr, &vmcs));
        assert(!eu.pending() && vmcs.entry_err == 0u);

        // Partial VMCS write failure latches failed and forbids replay.
        vmcs = {};
        vmcs.fail_after = 2;
        assert(!eu.stage_gp(0x202u, mock_vmcs::wr, &vmcs));
        assert(eu.failed() && !eu.pending());
        vmcs.fail_after = -1;
        assert(!eu.stage_irq(0x40u, mock_vmcs::wr, &vmcs));

        // Re-entry while busy latches failed.
        eu.reset();
        vmcs = {};
        vmcs.reenter_exc = true;
        vmcs.exc_ptr = &eu;
        assert(!eu.stage_gp(0x202u, mock_vmcs::wr, &vmcs));
        assert(eu.failed());

        // Unexpected #GP exit reason poisons unit.
        eu.reset();
        vmcs = {};
        assert(eu.stage_gp(0x202u, mock_vmcs::wr, &vmcs));
        assert(!eu.complete(true, 99u, 0u, 0u, mock_vmcs::wr, &vmcs));
        assert(eu.failed());

        // gp_guard deduplication and 8-entry limit.
        gp_guard guard;
        for (uint64_t i = 0; i < gp_guard::max_entries; ++i) {
            assert(!guard.seen(0x1000u + i, 0x2000u));
            assert(guard.record(0x1000u + i, 0x2000u));
            assert(guard.seen(0x1000u + i, 0x2000u));
        }
        assert(!guard.record(0x9999u, 0x2000u));
        guard.reset();
        assert(guard.count() == 0u && !guard.seen(0x1000u, 0x2000u));
    }

    void test_idle_pol() {
        using namespace syle;

        idle_pol idle;
        mock_vmcs vmcs{};

        // Reject HLT when IF=0 or TF=1 or non-canonical RIP.
        assert(idle.enter_halt(0x1000u, 0x002u, 0u, mock_vmcs::wr, &vmcs) == idle_rc::rejected);
        assert(idle.enter_halt(0x1000u, 0x302u, 0u, mock_vmcs::wr, &vmcs) == idle_rc::rejected);
        assert(idle.enter_halt(UINT64_C(0x0001000000000000), 0x202u, 0u, mock_vmcs::wr, &vmcs) == idle_rc::rejected);

        // Commit HLT with RF=1 and blocking=1 -> clears RF, clears blocking, RIP+1, activity=1.
        assert(idle.enter_halt(0x1000u, 0x10202u, 1u, mock_vmcs::wr, &vmcs) == idle_rc::committed);
        assert(idle.halted() && idle.halts() == 1u && idle.resume_rip() == 0x1001u && idle.halt_flags() == 0x202u);
        assert(vmcs.rflags == 0x202u && vmcs.blocking == 0u && vmcs.rip == 0x1001u && vmcs.activity == 1u);

        // Idle exit (reason 52 preemption timer, activity dropped to 0) -> restores activity=1, stays halted.
        vmcs.activity = 0u;
        assert(idle.after_halt(true, false, false, 52u, 0x1001u, 0x202u, 0u, 0u, 0u, 0x400u, 0u, 0u, 0u,
                               mock_vmcs::wr, &vmcs) == idle_rc::committed);
        assert(idle.halted() && idle.idle_exits() == 1u && vmcs.activity == 1u);

        // Wakeup via injected interrupt receipt -> clears halted, increments wakeups.
        assert(idle.after_halt(true, true, true, 1u, 0x2000u, 0x202u, 8u, 0u, 0u, 0x400u, 0u, 0u, 0u,
                               mock_vmcs::wr, &vmcs) == idle_rc::committed);
        assert(!idle.halted() && idle.wakeups() == 1u);

        // PAUSE retirement clears RF & blocking and commits next_rip.
        vmcs = {};
        assert(idle.retire_pause(0x10202u, 1u, 0x3002u, mock_vmcs::wr, &vmcs) == idle_rc::committed);
        assert(idle.pauses() == 1u && vmcs.rflags == 0x202u && vmcs.blocking == 0u && vmcs.rip == 0x3002u);

        // Blocking=1 with IF=0 rejected on PAUSE.
        assert(idle.retire_pause(0x002u, 1u, 0x3004u, mock_vmcs::wr, &vmcs) == idle_rc::rejected);

        // Partial write failure latches fatal.
        vmcs = {};
        vmcs.fail_after = 1;
        assert(idle.retire_pause(0x10202u, 0u, 0x4000u, mock_vmcs::wr, &vmcs) == idle_rc::fatal);
        assert(idle.failed());

        // Re-entry while busy latches fatal.
        idle.reset();
        vmcs = {};
        vmcs.reenter_idle = true;
        vmcs.idle_ptr = &idle;
        assert(idle.retire_pause(0x10202u, 0u, 0x5000u, mock_vmcs::wr, &vmcs) == idle_rc::fatal);
        assert(idle.failed());
    }

}  // namespace

int main() {
    test_cpu_model();
    test_exc_unit();
    test_idle_pol();
    return 0;
}
