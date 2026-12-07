#include "ap_runtime.hpp"
#include "entry_adapters.h"
#include "bus_legacy.h"
#include "vm_cpu_legacy.h"
#include "../support/diag.hpp"
#include "vcpu/ext/pmu.h"
#include "vcpu/ext/cache.h"
#include "vcpu/ext/debug.h"
#include "../hv/retire.h"

#ifdef SYLE_NESTED_VMX
#include "../hv/vmx/nested/vmx_nested_glue.h"
#endif

#ifdef SYLE_AP_NATIVE_ENTRY
extern "C" {
bool firmware_ap_sync(void);
bool firmware_ap_sample(void);
bool firmware_ap_select_entry(unsigned);
void firmware_ap_restore_bsp(void);
bool firmware_ap_prepare_entry(unsigned *);
bool firmware_ap_dispatch_burst(bool, unsigned);
void firmware_ap_trace_enter(unsigned);
bool firmware_ap_trace_leave(unsigned);
#ifdef SYLE_AP_FIXED_GROUP
void firmware_ap_group_set_id(unsigned);
bool firmware_ap_group_fail(const char *);
void firmware_ap_group_run(uint64_t, uint64_t, lvs_result *);
bool firmware_ap_group_collect(unsigned, unsigned);
void firmware_ap_group_trace(const unsigned *);
#endif
}

bool syle_ap_step_native(unsigned id, const vmx_nested_glue *nested) {
    if (!id || !firmware_ap_sync() || !firmware_ap_sample() || !firmware_ap_select_entry(id))
        return false;
    firmware_ap_trace_enter(id);
    bool resumed = false;
#ifdef SYLE_NESTED_VMX
    const bool ready = !nested || vmx_nested_glue_resume_cpu(nested, id, &resumed);
#else
    (void)nested;
    const bool ready = true;
#endif
    unsigned vector = 0;
    const bool ok = ready && (resumed || (firmware_ap_prepare_entry(&vector) &&
                                          firmware_ap_dispatch_burst(false, vector)));
    firmware_ap_restore_bsp();
    return firmware_ap_trace_leave(id) && ok;
}

#ifdef SYLE_AP_FIXED_GROUP
bool syle_ap_group_native(unsigned count, uint64_t low, uint64_t high, lvs_result *bsp) {
    unsigned vectors[128]{};
    if (!count || count > sizeof(vectors) / sizeof(vectors[0]))
        return false;
    const auto selected = [&](unsigned id) { return (id < 64 ? low : high) & (UINT64_C(1) << (id % 64)); };
    for (unsigned id = 1; id < count; ++id) {
        if (!selected(id))
            continue;
        firmware_ap_group_set_id(id);
        if (!firmware_ap_sample())
            return firmware_ap_group_fail("prepare.clock_sample");
        if (!firmware_ap_select_entry(id))
            return firmware_ap_group_fail("prepare.switch_vmcs");
        const bool ok = firmware_ap_prepare_entry(&vectors[id]);
        firmware_ap_restore_bsp();
        if (!ok)
            return false;
    }
    // The native group joins every submitted job before exit collection.
    firmware_ap_group_run(low, high, bsp);
    for (unsigned id = 1; id < count; ++id) {
        if (!selected(id))
            continue;
        if (!firmware_ap_select_entry(id))
            return firmware_ap_group_fail("collect.switch_vmcs");
        const bool ok = firmware_ap_group_collect(id, vectors[id]);
        firmware_ap_restore_bsp();
        if (!ok)
            return false;
    }
    firmware_ap_group_trace(vectors);
    // Publish only after all selected receipts have settled successfully.
    for (unsigned id = 1; id < count; ++id) {
        if (!selected(id))
            continue;
        if (!firmware_ap_select_entry(id))
            return firmware_ap_group_fail("dispatch.switch_vmcs");
        const bool ok = firmware_ap_dispatch_burst(true, 0);
        firmware_ap_restore_bsp();
        if (!ok)
            return false;
    }
    firmware_ap_group_set_id(1);
    return true;
}
#endif
#endif

extern "C" {
#include "../../hv/arch/x86/vmx/io_instruction.h"
}

namespace syle::vm_runtime {

    bool ap_imcr_io(uint64_t g[15], uint64_t rip, uint64_t qualification, unsigned len, uint8_t &imcr_index,
                    uint8_t &imcr, void *ctx, size_t (*io_fetch)(void *ctx, uint64_t rip, uint8_t bytes[15]),
                    bool (*vmwrite)(void *ctx, uint32_t field, uint64_t value)) noexcept {
        if (!io_fetch || !vmwrite) {
            return false;
        }
        uint8_t bytes[15]{};
        const size_t n = io_fetch(ctx, rip, bytes);
        const unsigned port = static_cast<unsigned>(qualification >> 16);
        if ((qualification & 7u) || !vmx_scalar_io_encoding(qualification, len, bytes, n) ||
            (!(qualification & 64u) && static_cast<uint16_t>(g[3]) != port)) {
            return false;
        }
        if (port == 0x22u && (qualification & 8u)) {
            return false;
        }
        if (port == 0x23u && imcr_index != 0x70u) {
            return false;
        }
        if (!vmwrite(ctx, 0x681e, rip + len)) {
            return false;
        }
        if (port == 0x22u) {
            imcr_index = static_cast<uint8_t>(g[0]);
        } else if (qualification & 8u) {
            g[0] = (g[0] & ~UINT64_C(255)) | imcr;
        } else {
            imcr = static_cast<uint8_t>(g[0] & 1u);
        }
        return true;
    }

    void ap_cpu_identity(uint32_t leaf, uint32_t sub, unsigned id, unsigned vcpu_count, bool advertise_topology,
                         fcp_result &r) noexcept {
        if (advertise_topology) {
            if (leaf == 0x80000007u) {
                r.d |= 1u << 8;
            }
            if (leaf == 0x0bu) {
                const unsigned shift =
                    vcpu_count > 1u ? static_cast<unsigned>(32 - __builtin_clz(vcpu_count - 1u)) : 0u;
                r = fcp_result{0, 0, sub & 255u, id};
                if (!sub) {
                    r = fcp_result{0, 1, 0x100u, id};
                }
                if (sub == 1u) {
                    r = fcp_result{shift, vcpu_count, 0x201u, id};
                }
                return;
            }
        }
        if (leaf == 0x15u || (leaf > 0x15u && leaf < 0x80000000u) || leaf > 0x80000008u) {
            r = fcp_result{10, 1, 100000000, 0};
        }
        if (leaf == 1u) {
            r.b = (r.b & 0xffffu) | (vcpu_count << 16) | (id << 24);
            r.d |= 1u << 28;
        }
    }

    bool ap_clock_read_exit(uint64_t reason, void *ctx,
                            bool (*vmread)(void *ctx, uint32_t field, uint64_t *value)) noexcept {
        if (!vmread) {
            return false;
        }
        uint64_t flags = 0, gpa = 0, q = 0;
        return vmread(ctx, 0x6820, &flags) && !(flags & 0x200u) &&
               (reason == 16u || (reason == 48u && vmread(ctx, 0x2400, &gpa) && gpa == 0xfed000f0u &&
                                  vmread(ctx, 0x6400, &q) && (q & 7u) == 1u));
    }

    bool ap_nested_register_exit(uint64_t reason, void *ctx,
                                 bool (*vmread)(void *ctx, uint32_t field, uint64_t *value)) noexcept {
        if (!vmread) {
            return false;
        }
        uint64_t info = 0, flags = 0;
        return (reason == 23u || reason == 25u) && vmread(ctx, 0x440e, &info) && (info & (1u << 10)) &&
               vmread(ctx, 0x6820, &flags) && !(flags & 0x200u);
    }

}  // namespace syle::vm_runtime

extern "C" {

    bool syle_ap_imcr_io(uint64_t g[15], uint64_t rip, uint64_t qualification, unsigned len, uint8_t *imcr_index,
                         uint8_t *imcr, void *ctx, size_t (*io_fetch)(void *, uint64_t, uint8_t[15]),
                         bool (*vmwrite)(void *, uint32_t, uint64_t)) {
        return g && imcr_index && imcr &&
               syle::vm_runtime::ap_imcr_io(g, rip, qualification, len, *imcr_index, *imcr, ctx, io_fetch, vmwrite);
    }

    void syle_ap_cpu_identity(uint32_t leaf, uint32_t sub, unsigned id, unsigned vcpu_count, bool advertise_topology,
                              struct fcp_result *r) {
        if (r) {
            syle::vm_runtime::ap_cpu_identity(leaf, sub, id, vcpu_count, advertise_topology, *r);
        }
    }

    bool syle_ap_clock_read_exit(uint64_t reason, void *ctx, bool (*vmread)(void *, uint32_t, uint64_t *)) {
        return syle::vm_runtime::ap_clock_read_exit(reason, ctx, vmread);
    }

    bool syle_ap_nested_register_exit(uint64_t reason, void *ctx, bool (*vmread)(void *, uint32_t, uint64_t *)) {
        return syle::vm_runtime::ap_nested_register_exit(reason, ctx, vmread);
    }

}  // extern "C"

extern "C" {
#include "../../hv/core/firmware_ap.h"
#include "../../hv/mach_profile.h"
#include "../../hv/firmware_apic_exit.h"
#include "../../hv/firmware_mmio_memory.h"
#include "../../hv/firmware_timer_100m_mmio.h"
#include "../../hv/guest_mmio_mov.h"
#include "vcpu/guest_apic.h"
#include "vcpu/events.h"
#include "vcpu/lapic_register.h"
}

extern "C" bool syle_ap_lapic_poll(guest_apic *apic, uint64_t reference, uint64_t origin, uint64_t *backlog,
                                   unsigned id, uint64_t *now,
                                   void (*trace)(unsigned, const guest_apic *, uint64_t, uint64_t)) {
    constexpr unsigned scale = 10 * LAPIC_TIMER_BASE_TICKS;
    if (reference < origin || reference - origin > UINT64_MAX / scale)
        return false;
    *now = (reference - origin) * scale;

    // A periodic timer may expire with its vector already in IRR.
    const unsigned vector = apic->timer.lvt & 255u;
    const bool pending = (apic->irq.irr[vector / 32u] & (UINT32_C(1) << (vector % 32u))) != 0;
    const uint64_t deadline = apic->timer.deadline;
    if (!guest_apic_poll(apic, *now))
        return false;
    if (trace)
        trace(id, apic, *now, deadline);
    if (!(apic->irq.svr & 0x100u) || (apic->timer.lvt & 0x30000u) != 0x20000u) {
        *backlog = 0;
        return true;
    }
    const uint64_t expired = apic->timer.last_expirations;
    if (expired) {
        const uint64_t excess = expired - !pending;
        if (excess > UINT64_MAX - *backlog)
            return false;
        *backlog += excess;
    } else if (*backlog && !pending) {
        if (!guest_apic_enqueue(apic, vector, false))
            return false;
        --*backlog;
    }
    return true;
}

extern "C" bool syle_ap_lapic_stage(guest_apic *apic, struct vcpu_event_commit *commit, unsigned id, unsigned *injected,
                                    bool (*rd)(uint32_t, uint64_t *), bool (*wr)(void *, uint32_t, uint64_t),
                                    void (*blocked)(unsigned, bool, uint64_t, uint64_t)) {
    uint8_t vector;
    uint64_t flags = 0, block = 0, event = 0;
    const bool selected = guest_apic_select(apic, &vector);
    if (selected && (!rd(0x6820, &flags) || !rd(0x4824, &block) || !rd(0x4016, &event)))
        return false;
    if (!selected || !(flags & 512u) || (block & 3u) || event) {
        if (blocked)
            blocked(id, selected, flags, block);
        return true;
    }
    if (!vcpu_event_stage_irq(commit, apic, vector, nullptr, wr))
        return false;
    *injected = vector;
    return true;
}

extern "C" bool syle_ap_lapic_access(guest_apic *apic, unsigned id, uint32_t off, bool write, uint32_t *value,
                                     uint64_t now, unsigned *svr_changes, uint64_t *backlog,
                                     volatile uint8_t *tpr_shadow, bool (*eoi)(unsigned)) {
    const uint32_t old_lvt = apic->timer.lvt;
    guest_apic_effect effect{};
    if (!syle_lapic_register_mmio(apic, off, write, value, now, &effect))
        return false;
    if (id && write && off == 0x80 && tpr_shadow)
        *tpr_shadow = apic->irq.tpr;
    if (effect.level && eoi && !eoi(effect.vector))
        return false;
    if (write && off == 0xf0 && !id)
        ++*svr_changes;
    if (write && (off == 0x380 || apic->timer.lvt != old_lvt))
        *backlog = 0;
    return true;
}

static bool route_ipi(syle_vm_handle vm, unsigned count, unsigned sender, uint32_t high, uint32_t command,
                                       bool allow_nmi, guest_apic *(*lookup)(unsigned),
                                       void (*delivered)(unsigned, unsigned, unsigned, bool, bool)) {
    const bool nmi = ((command >> 8) & 7) == 4;
    const unsigned vector = command & 255u;
    if (nmi ? (!allow_nmi || (command & ~UINT32_C(0xc4cff))) : ((command & ~UINT32_C(0xc48ff)) || vector < 16))
        return false;
    const unsigned shorthand = (command >> 18) & 3u, dest = high >> 24;
    const bool logical = (command & 0x800) != 0;
    unsigned first = 0, end = count;
    if (shorthand == 1 || (!shorthand && !logical && dest != 255)) {
        first = shorthand ? sender : dest;
        if (first >= end)
            return true;
        end = first + 1;
    }
    for (unsigned id = first; id < end; ++id) {
        guest_apic *target = lookup(id);
        if (!guest_apic_target(sender, id, target->dfr, target->ldr, dest, command))
            continue;
        if (nmi) {
            if (delivered)
                delivered(sender, id, 2, true, false);
            if (vm.owner) {
                if (!syle_vm_ctx_send_ipi(vm, sender, id, 2, 4))
                    return false;
            } else
                target->nmi_pending = true;
            continue;
        }
        const bool fresh = !(target->irq.irr[vector / 32u] & (UINT32_C(1) << (vector % 32u)));
        if (!(vm.owner ? syle_vm_ctx_send_ipi(vm, sender, id, vector, 0) :
                     (vector < 32 ? lapic_enqueue_fixed(&target->irq, vector) : guest_apic_enqueue(target, vector, false))))
            return false;
        if (delivered)
            delivered(sender, id, vector, false, fresh);
    }
    return true;
}

extern "C" bool syle_ap_route_ipi(unsigned count, unsigned sender, uint32_t high, uint32_t command, bool allow_nmi,
                                  guest_apic *(*lookup)(unsigned),
                                  void (*delivered)(unsigned, unsigned, unsigned, bool, bool)) {
    return route_ipi({}, count, sender, high, command, allow_nmi, lookup, delivered);
}

extern "C" bool syle_ap_route_vm_ipi(syle_vm_handle vm, unsigned count, unsigned sender, uint32_t high, uint32_t command,
                                     bool allow_nmi, guest_apic *(*lookup)(unsigned),
                                     void (*delivered)(unsigned, unsigned, unsigned, bool, bool)) {
    return vm.owner && route_ipi(vm, count, sender, high, command, allow_nmi, lookup, delivered);
}

#if defined(SYLE_AP_NATIVE_ENTRY) || defined(SYLE_AP_CONTINUATION_TEST)
extern "C" {
bool firmware_ap_prepare_entry(unsigned *);
bool firmware_ap_burst_collect(unsigned);
bool firmware_ap_burst_dispatch(void);
bool firmware_ap_burst_update(void);
bool firmware_ap_burst_stopping(void);
bool firmware_ap_burst_nested(void);
bool firmware_ap_burst_read(uint32_t, uint64_t *);
bool firmware_ap_burst_clock(uint64_t *);
bool firmware_ap_burst_failure(const char *, bool);
}

namespace {
    struct ap_continuation {
            firmware_ap_cpu &ap;
            const bool &handoff;
            uint64_t &reference;
            uint64_t *scaled_slots;
            unsigned cpu_count, vector;
            bool windows_policy, runtime_smp, collected;
            uint64_t slot_start, continuation_start{};
    };

    vm_round_outcome ap_fail(const char *phase, bool current_exit) noexcept {
        (void)firmware_ap_burst_failure(phase, current_exit);
        return VM_ROUND_FAILED;
    }

    vm_round_outcome ap_continue(void *context, uint32_t burst) {
        auto &s = *static_cast<ap_continuation *>(context);
        const auto read = [](void *, uint32_t field, uint64_t *value) {
            return firmware_ap_burst_read(field, value);
        };
        if (s.runtime_smp && s.scaled_slots) {
            if (!firmware_ap_burst_update())
                return ap_fail("burst.update_tsc", false);
            if (s.ap.tsc_sequence)
                ++*s.scaled_slots;
        }
        const bool ok = (s.collected || firmware_ap_burst_collect(s.vector)) && firmware_ap_burst_dispatch();
        s.collected = false;
        s.vector = 0;
        if (!ok)
            return VM_ROUND_FAILED;
        const bool stop = firmware_ap_burst_stopping();
        const bool nested = firmware_ap_burst_nested();
        if (stop || !s.handoff || !s.ap.runnable)
            return VM_ROUND_YIELD;
        const auto reason = s.ap.last_reason;
        if (nested && syle::vm_runtime::ap_nested_register_exit(reason, nullptr, read))
            return VM_ROUND_CONTINUE;

        const bool ordinary = reason != 40 && reason != 52;
        const bool hpet = reason == 48 && (s.ap.last_operand >> 12) == 0xfed00;
        const bool high_priority = s.ap.execution.lapic.irq.tpr >= 0xd0 && ordinary;
        uint64_t now;
        if (s.windows_policy && burst < 7 && (hpet || high_priority)) {
            if (!firmware_ap_burst_clock(&now))
                return ap_fail("burst.clock_sample", true);
            s.reference = now;
            if (!s.continuation_start)
                s.continuation_start = now;
            if (now - s.continuation_start >= 2500)
                return VM_ROUND_YIELD;
            return firmware_ap_prepare_entry(&s.vector) ? VM_ROUND_CONTINUE : VM_ROUND_FAILED;
        }
        if (burst < 3 && syle::vm_runtime::ap_clock_read_exit(reason, nullptr, read))
            return VM_ROUND_CONTINUE;
        if (s.runtime_smp && s.cpu_count > 8 && burst < 15 && ordinary) {
            if (!firmware_ap_burst_clock(&now))
                return ap_fail("burst.clock_sample", true);
            if (now - s.slot_start < 1500) {
                s.reference = now;
                return firmware_ap_prepare_entry(&s.vector) ? VM_ROUND_CONTINUE : VM_ROUND_FAILED;
            }
        }
        return VM_ROUND_YIELD;
    }
}  // namespace

extern "C" bool syle_ap_run_burst(syle_vm_handle vm, firmware_ap_cpu *ap, const bool *handoff, unsigned cpu_count,
                                  uint64_t *reference, uint64_t *scaled_slots, bool windows_policy, bool runtime_smp,
                                  bool collected, unsigned vector) {
    if (!ap || !handoff || !reference)
        return false;
    ap_continuation state{*ap, *handoff, *reference, scaled_slots, cpu_count, vector,
                          windows_policy, runtime_smp, collected, *reference};
    return syle_vm_ctx_repeat(vm, 16, ap_continue, &state);
}
#endif

extern "C" syle_ap_exit_check syle_ap_check_exit(const vm_exit_info *exit, unsigned id, uint64_t page,
                                                 vm_exit_receipt *receipt) {
    if (!vm_exit_receipt_read(exit, id, page, receipt) || receipt->reason >> 16)
        return SYLE_AP_EXIT_SNAPSHOT;
    switch (receipt->reason) {
        case 0:
        case 14:
        case 28:
        case 29:
        case 30:
        case 48:
        case 54:
            if (!(exit->valid & CPU_EXIT_QUALIFICATION))
                return SYLE_AP_EXIT_QUALIFICATION;
            break;
    }
    return SYLE_AP_EXIT_VALID;
}

namespace {
template<class Ops>
bool collect_ap_exit(firmware_ap_cpu *ap, unsigned id, lvs_result run, unsigned vector, const Ops &o) {
    auto &cpu = ap->execution;
    if (cpu.state.host_dirty || !o.safe()) {
        o.fatal();
        return false;
    }
    if (run != LVS_EXIT || cpu.native.entry_status != 1) {
        syle::diag::text("FMG.AP_RUN result="); syle::diag::hex(run);
        syle::diag::text(" entry_status="); syle::diag::hex(cpu.native.entry_status); syle::diag::text("\n");
        return o.failure("collect.run", false);
    }
    vm_exit_receipt receipt;
    const auto check = syle_ap_check_exit(&cpu.exit, id, ap->page, &receipt);
    if (check != SYLE_AP_EXIT_VALID)
        return o.failure(check == SYLE_AP_EXIT_SNAPSHOT ? "collect.exit_snapshot" : "collect.qualification", true);
    ap->last_reason = receipt.reason;
    ap->last_qual = cpu.exit.qualification;
    ap->last_rip = cpu.exit.rip;
    if (o.debug_pf && cpu.debug_pf.pending &&
        !vcpu_debug_pf_complete(&cpu.debug_pf, true, receipt.vectoring, nullptr, o.write_field))
        return o.failure("collect.debug_pf", true);
    if (cpu.gp.pending &&
        !vcpu_gp_complete(&cpu.gp, true, receipt.vectoring, receipt.interruption, nullptr, o.write_field))
        return o.failure("collect.gp_receipt", true);
    if (vector && (!vcpu_event_commit(&cpu.event_commit, &cpu.lapic, vector, true, receipt.reason,
                                     receipt.vectoring, nullptr, o.write_field) ||
                   !o.accept(id, vector)))
        return o.failure("collect.lapic_receipt", true);
    if (o.windows_policy) {
        // Accept the injected vector before sampling handler priority changes.
        if (cpu.native_paging && !o.sync_paging(&cpu.mode))
            return o.failure("collect.sync_paging", true);
        if (cpu.tpr.value)
            cpu.lapic.irq.tpr = *cpu.tpr.value;
    }
    return true;
}

struct fixture_collect : syle_ap_collect_ops {
    bool accept(unsigned id, unsigned vector) const {
        return !lapic_accepted || lapic_accepted(id, vector);
    }
};
}

extern "C" bool syle_ap_collect_exit(firmware_ap_cpu *ap, unsigned id, lvs_result run, unsigned vector,
                                     const syle_ap_collect_ops *o) {
    return collect_ap_exit(ap, id, run, vector, fixture_collect{*o});
}

#ifdef SYLE_AP_NATIVE_ENTRY
extern "C" {
bool firmware_ap_entry_lapic_before(unsigned, unsigned *);
bool firmware_ap_entry_debug_control(firmware_vcpu_execution *);
bool firmware_ap_entry_safe(void);
void firmware_ap_entry_fatal(void);
bool firmware_ap_entry_write(uint32_t, uint64_t);
bool firmware_ap_entry_lapic_accepted(unsigned, unsigned);
bool firmware_ap_entry_sync_paging(cpu_control_state *);
}

namespace {
struct native_collect {
    bool debug_pf, windows_policy;
    static bool safe() { return firmware_ap_entry_safe(); }
    static void fatal() { firmware_ap_entry_fatal(); }
    static bool failure(const char *step, bool current_exit) { return firmware_ap_burst_failure(step, current_exit); }
    static bool write_field(void *, uint32_t field, uint64_t value) { return firmware_ap_entry_write(field, value); }
    static bool accept(unsigned id, unsigned vector) { return firmware_ap_entry_lapic_accepted(id, vector); }
    static bool sync_paging(cpu_control_state *mode) { return firmware_ap_entry_sync_paging(mode); }
};
}

extern "C" bool syle_ap_prepare_event_native(firmware_vcpu_execution *cpu, unsigned id, bool handoff, bool debug_pf,
                                              unsigned *vector) {
    constexpr auto read = [](void *, uint32_t field, uint64_t *value) {
        return firmware_ap_burst_read(field, value);
    };
    *vector = 0;
    if (!firmware_vcpu_entry_events_valid(cpu))
        return firmware_ap_burst_failure("prepare.event_owner", false);
    if (!vcpu_gp_entry(&cpu->gp, nullptr, read))
        return firmware_ap_burst_failure("prepare.gp", false);
    if (debug_pf &&
        (!firmware_ap_entry_debug_control(cpu) || !vcpu_debug_pf_entry(&cpu->debug_pf, nullptr, read)))
        return firmware_ap_burst_failure("prepare.debug_pf", false);
    if ((!debug_pf || !cpu->debug_pf.pending) && !cpu->gp.pending && handoff &&
        !firmware_ap_entry_lapic_before(id, vector))
        return firmware_ap_burst_failure("prepare.lapic_before", false);
    if (!firmware_vcpu_entry_events_valid(cpu))
        return firmware_ap_burst_failure("prepare.event_owner", false);
    return true;
}

extern "C" bool syle_ap_collect_exit_native(firmware_ap_cpu *ap, unsigned id, lvs_result run, unsigned vector,
                                             bool debug_pf, bool windows_policy) {
    return collect_ap_exit(ap, id, run, vector, native_collect{debug_pf, windows_policy});
}
#endif

extern "C" syle_ap_cpu_exit syle_ap_cpu_exit_view(
    firmware_ap_cpu *ap, bool windows_policy, bool handoff,
    bool (*read)(uint32_t, uint64_t *), bool (*write)(uint32_t, uint64_t),
    bool (*mode_write)(const cpu_control_state *, fcm_register, uint64_t, cpu_control_state *),
    bool (*mode_commit)(cpu_control_state *, const cpu_control_state *)) {
    return {&ap->execution.mode, ap->execution.native.gpr, ap->last_rip,
            &ap->last_operand, &ap->execution.lapic.irq.tpr, &ap->halt_if,
            &ap->runnable, windows_policy, handoff, read, write, mode_write, mode_commit};
}

extern "C" bool syle_ap_cr_exit(const syle_ap_cpu_exit *a, uint64_t len, uint64_t q) {
    constexpr unsigned indices[]{0, 2, 3, 1, 15, 6, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14};
    const unsigned cr = q & 15u, access = (q >> 4) & 3u, index = (q >> 8) & 15u;
    if ((q & ~UINT64_C(0xf3f)) || access > 1)
        return false;
    auto &mode = *a->mode;
    const auto get_reg = [&](uint64_t &out) {
        if (index == 4)
            return a->read(0x681c, &out);
        out = a->gpr[indices[index]];
        return true;
    };
    const auto put_reg = [&](uint64_t value) {
        if (index == 4)
            return a->write(0x681c, value);
        a->gpr[indices[index]] = value;
        return true;
    };
    if (cr == 8 && a->windows_policy && mode.ia32e && a->handoff) {
        uint64_t cs, flags;
        if (!a->read(0x0802, &cs) || (cs & 3) || !a->read(0x6820, &flags))
            return false;
        if (!access) {
            uint64_t value;
            if (!get_reg(value) || value > 15)
                return false;
            *a->tpr = static_cast<uint8_t>(value << 4);
        } else if (!put_reg(*a->tpr >> 4)) {
            return false;
        }
        return (!(flags & 0x10000) || a->write(0x6820, flags & ~UINT64_C(0x10000))) && a->write(0x681e, a->rip + len);
    }
    if (cr != 0 && cr != 3 && cr != 4)
        return false;
    const fcm_register reg = cr == 0 ? FCM_CR0 : cr == 3 ? FCM_CR3 : FCM_CR4;
    if (!access) {
        uint64_t value;
        cpu_control_state next;
        if (!get_reg(value))
            return false;
        *a->last_operand = value;
        if (!a->mode_write(&mode, reg, value, &next))
            return false;
        if (a->windows_policy && cr == 3 && mode.ia32e) {
            if (!a->write(0x6802, next.cr3))
                return false;
            mode.cr3 = next.cr3;
        } else if (!a->mode_commit(&mode, &next)) {
            return false;
        }
    } else if (!put_reg(cr == 0 ? mode.cr0 : cr == 3 ? mode.cr3 : mode.cr4)) {
        return false;
    }
    return a->write(0x681e, a->rip + len);
}

extern "C" bool syle_ap_halt_exit(const syle_ap_cpu_exit *cpu, uint64_t len) {
    uint64_t flags, block;
    if (len != 1 || !cpu->read(0x6820, &flags) || !cpu->read(0x4824, &block) || (block & ~UINT64_C(0xb)) ||
        (block & 3) == 3 || ((block & 3) && !cpu->write(0x4824, block & ~UINT64_C(3))))
        return false;
    *cpu->halt_if = (flags & 512) != 0;
    *cpu->runnable = false;
    return cpu->write(0x681e, cpu->rip + len);
}

extern "C" bool syle_ap_mmio_exit(const syle_ap_mmio *ap) {
    if (!ap || !ap->device)
        return false;
    static const unsigned indices[] = {0, 2, 3, 1, 15, 6, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14};
    fat_exit e{};
    e.reason = 48;
    e.rip = ap->rip;
    e.qualification = ap->qualification;
    fmm_memory m{};
    m.memory = ap->memory;
    m.ap_startup_cache_state = true;
    m.advanced_ept_info = ap->advanced_ept;
    uint64_t ar, cs, vector, event;
    if (!ap->read(0x2400, &e.physical) || !ap->read(0x640a, &e.linear) || !ap->read(0x681c, &e.rsp) ||
        !ap->read(0x6820, &e.rflags) || !ap->read(0x4824, &e.blocking) || !ap->read(0x6822, &e.pending_debug) ||
        !ap->read(0x681a, &e.dr7) || !ap->read(0x4016, &event) || !ap->read(0x4408, &vector) ||
        !ap->read(0x680c, &e.ds_base) || !ap->read(0x6806, &e.es_base) || !ap->read(0x680a, &e.ss_base) ||
        !ap->read(0x6800, &m.cr0) || !ap->read(0x6802, &m.cr3) || !ap->read(0x6804, &m.cr4) ||
        !ap->read(0x2806, &m.efer) || !ap->read(0x6808, &m.cs_base) || !ap->read(0x4816, &ar) || !ap->read(0x0802, &cs))
        return false;
    m.cs_ar = ar;
    m.cs_selector = cs;
    e.vectoring = vector & 0x80000000;
    e.entry_event = event;
    *ap->operand = e.physical;
    const int status = syle_bus_ap_mmio(ap->device, &m, &e, ap->gpr, ap->id);
    if (status >= 0)
        return status == 1;
    struct guest_mmio_mov mov;
    if (!ap->decode(&m, &e, ap->gpr, &mov))
        return false;
    uint32_t offset = e.physical - 0xfee00000, value = mov.store_value;
    *ap->value = value;
    struct guest_apic_effect effect{};
    if (!mov.write && offset == 0x20)
        value = ap->id << 24;
    /* The AP has no wired LINT pins in this topology. The legacy PIC is
     * connected exclusively to BSP LINT0. Preserve the programmed LVTs. */
    else if (ap->handoff) {
        if (offset == 0x310) {
            if (mov.write)
                ap->lapic->icr = ((uint64_t)(value & 0xff000000) << 32) | (uint32_t)ap->lapic->icr;
            else
                value = ap->lapic->icr >> 32;
        } else if (offset == 0x300) {
            if (mov.write) {
                if (!syle_ap_route_vm_ipi(ap->vm, ap->cpu_count, ap->id, ap->lapic->icr >> 32, value,
                                           ap->allow_nmi, ap->lookup, ap->delivered))
                    return false;
                ap->lapic->icr = (ap->lapic->icr & ~UINT64_C(0xffffffff)) | value;
            } else
                value = (uint32_t)ap->lapic->icr;
        } else {
            uint64_t now;
            if (!syle_ap_lapic_poll(ap->lapic, ap->reference, ap->origin, ap->backlog, ap->id, &now,
                                   ap->timer_trace) ||
                !syle_ap_lapic_access(ap->lapic, ap->id, offset, mov.write, &value, now, ap->svr_changes,
                                      ap->backlog, ap->tpr_shadow, ap->eoi))
                return false;
        }
    } else if (mov.write && offset == 0x350 && value == 0x700)
        ap->lapic->lvt[3] = value;
    else if (mov.write && offset == 0x360 && value == 0x400)
        ap->lapic->lvt[4] = value;
    else if (mov.write && offset == 0xf0 && !(value & ~0x1ffu))
        ap->lapic->irq.svr = value | 15;
    else if (offset == 0x320 || offset == 0x380 || offset == 0x390 || offset == 0x3e0) {
        if (ft100_mmio_access(ap->timer, ap->epoch, ap->reference, !!(ap->lapic->irq.svr & 0x100), offset, 4, mov.write,
                              &value) != FT100_OK)
            return false;
    } else if ((mov.write && offset == 0x300) || !guest_apic_mmio(ap->lapic, offset, 4, mov.write, &value, 0, &effect))
        return false;
    if ((e.rflags & 0x10000) && !ap->write(0x6820, e.rflags & ~UINT64_C(0x10000)))
        return false;
    if (!mov.write) {
        if (mov.reg == 4) {
            if (!ap->write(0x681c, value))
                return false;
        } else
            ap->gpr[indices[mov.reg]] = value;
    }
    return ap->write(0x681e, mov.next_rip);
}

extern "C" bool syle_ap_start(const syle_ap_start_ops *ops, uint32_t high, uint32_t command) {
    if (!ops || !ops->selected || !ops->aps || !ops->switch_page ||
        !ops->write || !ops->reset || !ops->restore_failed) {
        return false;
    }
    const unsigned shorthand = (command >> 18) & 3u;
    const unsigned delivery = (command >> 8) & 7u;
    const unsigned dest = high >> 24;
    const unsigned vector = command & 255u;
    if ((command & ~UINT32_C(0xcc7ff)) || (delivery != 5u && delivery != 6u) || (delivery == 5u && vector) ||
        (shorthand != 3u && (shorthand || !dest || dest >= ops->count))) {
        return false;
    }
    const unsigned previous = *ops->selected;
    for (unsigned id = 1; id < ops->count; ++id) {
        if (shorthand != 3u && id != dest) {
            continue;
        }
        *ops->selected = id;
        bool ok = true;
        if (delivery == 5u) {
            if (!(command & 0x8000u) || (command & 0x4000u)) {
                ok = ops->reset(ops->ctx, id);
            }
        } else {
            auto &ap = ops->aps[id - 1u];
            if (ap.initialized) {
                const auto page = ap.page;
                if (!page || !ops->switch_page(ops->ctx, ops->bsp_page, page)) {
                    *ops->selected = previous;
                    return false;
                }
                ok = ops->write(ops->ctx, 0x0802, vector << 8) && ops->write(ops->ctx, 0x6808, vector << 12) &&
                     ops->write(ops->ctx, 0x681e, 0);
                if (!ops->switch_page(ops->ctx, page, ops->bsp_page)) {
                    ops->restore_failed(ops->ctx);
                    ok = false;
                }
                if (ok) {
                    ap.initialized = false;
                    ap.runnable = true;
                }
            }
        }
        *ops->selected = previous;
        if (!ok) {
            return false;
        }
    }
    return true;
}

extern "C" bool syle_ap_reset_cpu(const syle_ap_reset *reset) {
    if (!reset || !reset->ap || !reset->reset_gpr || !reset->backlog || !reset->switch_page || !reset->read ||
        !reset->write || !reset->program_reset || !reset->mode_commit || !reset->restore_failed) {
        return false;
    }
    auto *ctx = reset->ctx;
    auto &ap = *reset->ap;
    if (!ap.page || !reset->switch_page(ctx, reset->bsp_page, ap.page)) {
        return false;
    }
    auto &cpu = ap.execution;
    // INIT is not a cold reset: retain the FP image, MSR bank, cache bits and PAT.
    cpu_control_state mode{};
    mode.cr0 = (cpu.mode.cr0 & UINT64_C(0x60000000)) | 16;
    uint64_t pat;
    const bool ok = reset->read(ctx, 0x2804, &pat) && reset->program_reset(ctx) && reset->write(ctx, 0x2804, pat) &&
                    reset->mode_commit(&cpu.mode, &mode) &&
                    (!reset->handoff || reset->write(ctx, 0x4004, reset->exception_bitmap)) &&
                    (!reset->bind_irq || reset->bind_irq(ctx));
    if (!reset->switch_page(ctx, ap.page, reset->bsp_page)) {
        reset->restore_failed(ctx);
        return false;
    }
    if (!ok) {
        return false;
    }
    for (unsigned i = 0; i < 15; ++i) {
        cpu.native.gpr[i] = reset->reset_gpr[i];
    }
    cpu.native.cr2 = 0;
    if (reset->debug_pf) {
        cpu.debug_pf = {};
    }
    if (reset->vmx_tsc_policy) {
        ap.win_tsc = {};
        cpu.native_paging = false;
        ap.spin_rip = ap.spin_retry = 0;
    }
    cpu.debug = {};
    *reset->backlog = 0;
    if (reset->pending_ipi) {
        for (unsigned i = 0; i < 256; ++i) {
            reset->pending_ipi[i] = 0;
        }
    }
    guest_apic_init_mode(&cpu.lapic, 0, false);
    ap.timer = {};
    if (!ft100_mmio_init(&ap.timer, reset->epoch, reset->reference, reset->max_gap)) {
        return false;
    }
    cpu.gp = {};
    ap.initialized = true;
    ap.runnable = false;
    ap.halt_if = false;
    if (reset->runtime_smp) {
        ap.pause_until = 0;
        ap.tsc_sequence = 0;
    }
    ++ap.starts;
    return true;
}

extern "C" bool syle_ap_pause_exit(firmware_ap_cpu *ap, uint64_t len, const syle_ap_pause_ops *o) {
    if (!ap || !o || !o->memory || !o->read || !o->write)
        return false;
    const bool real = !(ap->execution.mode.cr0 & 1);
    fpa_trace trace{};
    auto &pause = ap->execution.pause;
    const auto result = real ? fpa_real_handle(&pause, o->memory, true, ap->last_rip, static_cast<unsigned>(len),
                                               nullptr, o->read, o->write)
                             : fpa_handle(&pause, o->memory, true, nullptr, o->read, o->write, &trace);
    if (result != FAT_COMMITTED)
        return false;
    if (!o->handoff)
        return true;
    const auto &profile = *syle_mach_active_profile();
    if (profile.win_guest_policy) {
        // Give another vCPU 50 us to release a repeated lock.
        if (ap->spin_rip == ap->last_rip)
            ap->spin_retry = o->reference + 500;
        ap->spin_rip = ap->last_rip;
    }
    if (profile.runtime_smp && o->cpu_count > 8 && (real || !(trace.flags & 0x200)))
        ap->pause_until = o->reference + (real ? 3000u : 1000u);
    return true;
}

extern "C" bool syle_ap_failure_report(firmware_ap_cpu *ap, unsigned cpu_id, const char *step, bool current_exit,
                                       bool (*read_field)(uint32_t, uint64_t *)) {
    if (ap) {
        ap->failure_step = step;
        ap->failure_current_exit = current_exit;
    }
    syle::diag::direct();
    syle::diag::text("FMG.AP_FAILURE step=");
    syle::diag::text(step ? step : "unknown");
    syle::diag::text(" cpu=");
    syle::diag::hex(cpu_id);
    if (!current_exit || !read_field) {
        syle::diag::text(" exit_context=unavailable\n");
        return false;
    }
    uint64_t reason = 0, info = 0, error = 0, rip = 0;
    if (read_field(0x681eu, &rip)) {
        syle::diag::text(" ap_rip=");
        syle::diag::hex(rip);
    }
    if (!read_field(0x4402u, &reason)) {
        syle::diag::text(" exit_reason=unreadable\n");
        return false;
    }
    syle::diag::text(" ap_exit_reason=");
    syle::diag::hex(reason);
    if (reason != 0u)
        return false;
    if (!read_field(0x4404u, &info)) {
        syle::diag::text(" exit_intr_info=unreadable\n");
        return false;
    }
    syle::diag::text(" exit_intr_info=");
    syle::diag::hex(info);
    if (!(info & (UINT64_C(1) << 31u))) {
        syle::diag::text(" vector=invalid\n");
        return false;
    }
    syle::diag::text(" vector=");
    syle::diag::hex(info & 255u);
    syle::diag::text(" event_type=");
    syle::diag::hex((info >> 8u) & 7u);
    if (!(info & (1u << 11u))) {
        syle::diag::text(" error_code=absent\n");
    } else if (read_field(0x4406u, &error)) {
        syle::diag::text(" error_code=");
        syle::diag::hex(error);
    } else {
        syle::diag::text(" error_code=unreadable\n");
    }
    return false;
}

extern "C" bool syle_ap_rdpmc_exit(firmware_ap_cpu *ap, uint64_t len,
                                   bool (*read_field)(uint32_t, uint64_t *),
                                   bool (*write_ctx)(void *, uint32_t, uint64_t),
                                   bool (*inject_gp)(void)) {
    if (!ap || !read_field || !write_ctx || len != 2u)
        return false;
    uint64_t cs = 0, flags = 0;
    if (!read_field(0x0802u, &cs) || !read_field(0x6820u, &flags))
        return false;
    const auto result = gpm_retire_rdpmc(
        &ap->execution.native.pmu, ap->execution.native.pmu_available,
        ap->execution.native.gpr, static_cast<unsigned>(cs & 3u), ap->execution.mode.cr4,
        ap->last_rip, static_cast<unsigned>(len), flags, true, nullptr, write_ctx);
    if (result == GPM_INSTRUCTION_GP)
        return inject_gp && inject_gp();
    return result == GPM_INSTRUCTION_COMMITTED;
}

extern "C" bool syle_ap_cache_exit(firmware_ap_cpu *ap, uint64_t len, uint64_t qualification,
                                   const syle_ap_cache_ops *ops) {
    if (!ap || !ops || !ops->fetch || !ops->read_field || !ops->read_ctx || !ops->write_ctx ||
        !ops->sample || !ops->maintain)
        return false;
    const uint32_t reason = 54u;
    const auto &current = ap->execution.mode;
    uint64_t cs = 0, secondary = 0;
    vmx_retirement retirement{};
    uint8_t bytes[15]{};
    size_t available = ops->fetch(ap->last_rip, bytes);
    if (!(current.cr0 & 1u)) {
        uint64_t base = 0, limit = 0;
        if (!ops->memory || !ops->read_field(0x6808u, &base) || !ops->read_field(0x4802u, &limit) ||
            ap->last_rip >= limit || base > FWM_RAM_SIZE - 2u || ap->last_rip > FWM_RAM_SIZE - base - 2u ||
            !fwm_read_ram(ops->memory, base + ap->last_rip, bytes, 2u))
            return false;
        available = 2u;
    }
    bool attempted = false;
    if (!ops->read_field(0x0802u, &cs) || !ops->read_field(0x401eu, &secondary) || !(secondary & 64u) ||
        !ops->cache_allowed || !vmx_capture_quiet_retirement(&retirement, nullptr, ops->read_ctx))
        return false;
    return fwb_apply_retire(&ap->execution.cache, reason, qualification, ap->last_rip, static_cast<unsigned>(len),
                            static_cast<unsigned>(cs & 3u), bytes, available, &retirement, true, true,
                            &attempted, ops->sample, ops->maintain, ops->write_ctx);
}

extern "C" bool syle_ap_debug_exit(firmware_ap_cpu *ap, uint64_t len, uint64_t qualification,
                                   const syle_ap_debug_ops *ops) {
    if (!ap || !ops || !ops->fetch || !ops->gate_ok || !ops->read_field || !ops->write_ctx)
        return false;
    static constexpr unsigned indices[16] = {0, 2, 3, 1, 15, 6, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14};
    uint64_t *g = ap->execution.native.gpr;
    const auto &current = ap->execution.mode;
    uint64_t flags = 0, cs = 0, event = 0, vector = 0, blocking = 0, regs[16]{};
    uint8_t bytes[15]{};
    const size_t count = ops->fetch(ap->last_rip, bytes);
    if (!ops->gate_ok() || !ops->read_field(0x0802u, &cs) || (cs & 3u) || !current.ia32e ||
        !ops->read_field(0x4016u, &event) || event || !ops->read_field(0x4408u, &vector) ||
        (vector & 0x80000000u) || !ops->read_field(0x4824u, &blocking) || (blocking & ~UINT64_C(8)) ||
        !ops->read_field(0x6820u, &flags) || !ops->read_field(0x681cu, &regs[4]))
        return false;
    for (unsigned i = 0; i < 16u; ++i) {
        if (i != 4u)
            regs[i] = g[indices[i]];
    }
    if (!fbd_apply(&ap->execution.debug, regs, ap->last_rip, flags, qualification, static_cast<unsigned>(len),
                   bytes, count, nullptr, ops->write_ctx))
        return false;
    for (unsigned i = 0; i < 16u; ++i) {
        if (i != 4u)
            g[indices[i]] = regs[i];
    }
    return true;
}

extern "C" bool syle_ap_tsc_update(firmware_ap_cpu *ap, const syle_ap_tsc_update_cfg *cfg) {
    if (!ap || !cfg || !cfg->read_field || !cfg->write_field)
        return false;
    constexpr uint32_t offset_bit = 1u << 3u;
    constexpr uint32_t exit_bit = 1u << 12u;
    constexpr uint32_t scale_bit = 1u << 25u;
    uint32_t seq = 0;
    if (cfg->tsc_uncertain_ok && cfg->handoff && ap->execution.mode.ia32e && cfg->cpu_count > 8u &&
        !(cfg->primary_caps & exit_bit) && (cfg->primary_caps & (static_cast<uint64_t>(offset_bit) << 32u)) &&
        (cfg->secondary_caps & (static_cast<uint64_t>(scale_bit) << 32u)) && cfg->vmx_multiplier &&
        cfg->verified_sequence_valid) {
        seq = cfg->verified_sequence;
    }
    if (seq == ap->tsc_sequence)
        return true;
    uint64_t primary = 0, secondary = 0;
    if (!cfg->read_field(0x4002u, &primary) || !cfg->read_field(0x401eu, &secondary))
        return false;
    if (cfg->parallel_invlpg_opt && cfg->cpu_count > 32u && !(cfg->primary_caps & (1u << 9u)))
        primary &= ~(UINT64_C(1) << 9u);
    if (seq) {
        if (!cfg->write_field(0x2032u, cfg->vmx_multiplier) ||
            !cfg->write_field(0x2010u, cfg->vmx_offset - cfg->tsc_origin) ||
            !cfg->write_field(0x4002u, (primary & ~exit_bit) | offset_bit) ||
            !cfg->write_field(0x401eu, secondary | scale_bit))
            return false;
    } else if (!cfg->write_field(0x4002u, (primary & ~offset_bit) | exit_bit) ||
               !cfg->write_field(0x401eu, secondary & ~scale_bit)) {
        return false;
    }
    ap->tsc_sequence = seq;
    return true;
}

namespace syle::vm_runtime {
bool ap_bsp_lapic_mmio(const fmm_memory &m, const fat_exit &e,
                       const syle_ap_bsp_lapic_mmio_ops &ops) noexcept {
    if (!ops.gpr || !ops.handoff || !ops.decode_mov || !ops.lapic_reg ||
        !ops.reg_write || !ops.wr)
        return false;
    if (!*ops.handoff && (!ops.fiap_mmio_read || !ops.prepare_handoff))
        return false;
    guest_mmio_mov mov{};
    if (!ops.decode_mov(&m, &e, ops.gpr, &mov))
        return false;
    const uint32_t off = static_cast<uint32_t>(e.physical - UINT64_C(0xfee00000));
    uint32_t value = static_cast<uint32_t>(mov.store_value);
    if (!*ops.handoff) {
        if (!mov.write)
            return ops.fiap_mmio_read(ops.ctx, &m, &e);
        if (off != 0xf0u || (value & 0x100u) || !ops.prepare_handoff(ops.ctx))
            return false;
        *ops.handoff = true;
    }
    if (!ops.lapic_reg(ops.ctx, 0u, off, mov.write, &value))
        return false;
    if (!mov.write && !ops.reg_write(ops.ctx, mov.reg, value))
        return false;
    return (!(e.rflags & 0x10000u) || ops.wr(0x6820u, e.rflags & ~UINT64_C(0x10000))) &&
           ops.wr(0x681eu, mov.next_rip);
}

bool ap_bsp_icr_mmio(const fmm_memory &m, const fat_exit &e,
                     const syle_ap_bsp_icr_mmio_ops &ops) noexcept {
    static constexpr unsigned indices[16] = {
        0u, 2u, 3u, 1u, 15u, 6u, 4u, 5u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u
    };
    if (!ops.gpr || !ops.icr_high || !ops.icr_low || !ops.start_ops ||
        !ops.decode_mov || !ops.wr)
        return false;
    if (ops.handoff && !ops.send_ipi)
        return false;
    guest_mmio_mov mov{};
    if (!ops.decode_mov(&m, &e, ops.gpr, &mov))
        return false;
    if (!mov.write && mov.reg >= 16u)
        return false;
    const bool high = (e.physical == UINT64_C(0xfee00310));
    const uint32_t value = static_cast<uint32_t>(mov.store_value);
    if (mov.write && !high) {
        const unsigned delivery = (value >> 8u) & 7u;
        if ((!delivery || delivery == 4u) && ops.handoff) {
            if (!ops.send_ipi(ops.ctx, 0u, *ops.icr_high, value))
                return false;
        } else {
            if (!syle_ap_start(ops.start_ops, *ops.icr_high, value))
                return false;
        }
    }
    if ((e.rflags & 0x10000u) && !ops.wr(0x6820u, e.rflags & ~UINT64_C(0x10000)))
        return false;
    if (!mov.write) {
        const uint32_t loaded = high ? *ops.icr_high : *ops.icr_low;
        if (mov.reg == 4u) {
            if (!ops.wr(0x681cu, loaded))
                return false;
        } else {
            ops.gpr[indices[mov.reg]] = loaded;
        }
    } else if (high) {
        *ops.icr_high = value & 0xff000000u;
    } else {
        *ops.icr_low = value;
    }
    return ops.wr(0x681eu, mov.next_rip);
}
}  // namespace syle::vm_runtime

extern "C" bool syle_ap_bsp_lapic_mmio(const struct fmm_memory *m, const struct fat_exit *e,
                                       const struct syle_ap_bsp_lapic_mmio_ops *ops) {
    return m && e && ops && syle::vm_runtime::ap_bsp_lapic_mmio(*m, *e, *ops);
}

extern "C" bool syle_ap_bsp_icr_mmio(const struct fmm_memory *m, const struct fat_exit *e,
                                     const struct syle_ap_bsp_icr_mmio_ops *ops) {
    return m && e && ops && syle::vm_runtime::ap_bsp_icr_mmio(*m, *e, *ops);
}

namespace syle::vm_runtime {
bool ap_publish_lane_run(unsigned id, const syle_ap_publish_lane_ops &ops) noexcept {
    if (!ops.selected_ap || !ops.ap_runnable || !ops.ap_last_reason || !ops.ap_last_operand ||
        !ops.switch_page || !ops.dispatch_entry || !ops.is_clock_read_exit ||
        !ops.tsc_update || !ops.run_ap || !ops.collect_exit || !ops.fatal)
        return false;
    if (ops.nested_enabled && !ops.is_nested_register_exit)
        return false;
    if (ops.cpu_count > 32u && (!ops.rd || !ops.prepare_entry))
        return false;
    *ops.selected_ap = id;
    if (!ops.switch_page(ops.ctx, ops.bsp_page, ops.ap_page))
        return false;
    bool ok = ops.dispatch_entry(ops.ctx);
    if (ops.nested_enabled) {
        for (unsigned i = 1u; i < 16u && ok && *ops.ap_runnable &&
             ops.is_nested_register_exit(*ops.ap_last_reason); ++i)
            ok = ops.collect_exit(ops.ctx, ops.run_ap(ops.ctx), 0u) && ops.dispatch_entry(ops.ctx);
    }
    for (unsigned i = 0u; i < 3u && ok && *ops.ap_runnable &&
         ops.is_clock_read_exit(*ops.ap_last_reason); ++i)
        ok = ops.tsc_update(ops.ctx) && ops.collect_exit(ops.ctx, ops.run_ap(ops.ctx), 0u) &&
             ops.dispatch_entry(ops.ctx);
    for (unsigned i = 0u; i < 16u && ok && ops.cpu_count > 32u && *ops.ap_runnable &&
         *ops.ap_last_reason == 48u &&
         (*ops.ap_last_operand == UINT64_C(0xfee00300) ||
          *ops.ap_last_operand == UINT64_C(0xfee00310)); ++i) {
        uint64_t flags = 0;
        if (!ops.rd(0x6820u, &flags)) {
            ok = false;
            break;
        }
        if (flags & 512u)
            break;
        unsigned vector = 0;
        ok = ops.prepare_entry(ops.ctx, &vector) && ops.tsc_update(ops.ctx);
        if (ok)
            ok = ops.collect_exit(ops.ctx, ops.run_ap(ops.ctx), vector) && ops.dispatch_entry(ops.ctx);
    }
    if (!ops.switch_page(ops.ctx, ops.ap_page, ops.bsp_page)) {
        ops.fatal(ops.ctx);
        return false;
    }
    return ok;
}
}  // namespace syle::vm_runtime

extern "C" bool syle_ap_publish_lane_run(unsigned id, const struct syle_ap_publish_lane_ops *ops) {
    return ops && syle::vm_runtime::ap_publish_lane_run(id, *ops);
}

namespace syle::vm_runtime {
bool ap_prepare_entry_run(unsigned &vector, const syle_ap_prepare_entry_ops &ops) noexcept {
    if (!ops.prepare_event || !ops.wr || !ops.report_failure || ops.timer_shift >= 64u)
        return false;
    if (ops.extended_entry) {
        if (!ops.update_tsc)
            return false;
        if (ops.ia32e && ops.irq_active && !ops.enable_paging)
            return false;
    }
    if (!ops.prepare_event(ops.ctx, &vector))
        return false;
    unsigned shift = 20u;
    if (ops.extended_entry) {
        bool eligible = ops.ia32e;
        if (eligible && ops.irq_active && !ops.enable_paging(ops.ctx))
            return ops.report_failure(ops.ctx, "prepare.enable_paging", false);
        if (ops.check_host_tsc_uncertainty)
            eligible = eligible && ops.host_tsc_uncertain_ok;
        if (!ops.update_tsc(ops.ctx, eligible))
            return ops.report_failure(ops.ctx, "prepare.update_tsc", false);
        if (ops.native_pause)
            shift = 17u;
    }
    if (ops.runtime_smp && ops.cpu_count > 8u)
        shift = 17u;
    const uint64_t ticks = (UINT64_C(1) << shift) >> ops.timer_shift;
    return !ops.handoff || ops.wr(0x482eu, ticks ? ticks : 1u) ||
           ops.report_failure(ops.ctx, "prepare.timer", false);
}

bool ap_cpuid_query(uint32_t leaf, uint32_t sub, cpu_cpuid_result &out,
                    const syle_ap_cpuid_ops &ops) noexcept {
    if (!ops.query_base)
        return false;
    if (ops.extended_identity && (!ops.apply_identity || !ops.apply_xstate))
        return false;
    fcp_result r{};
    if (!ops.query_base(ops.ctx, leaf, sub, &r))
        return false;
    if (!ops.l1_latency_override || !ops.l1_latency_override(ops.ctx, ops.cpu_id, leaf, sub, &r))
        ap_cpu_identity(leaf, sub, ops.cpu_id, ops.vcpu_count, ops.advertise_topology, r);
    if (ops.nested_enabled && leaf == 1u)
        r.c |= 1u << 5u;
    if (ops.extended_identity) {
        ops.apply_identity(ops.ctx, leaf, &r);
        ops.apply_xstate(ops.ctx, leaf, sub, &r);
        if (leaf == 10u && ops.pmu_available)
            r = {ops.pmu_cpuid_eax, ops.pmu_cpuid_ebx, 0u, 0u};
    }
    out = {r.a, r.b, r.c, r.d};
    return true;
}

cpu_msr_model_result ap_msr_model_access(uint32_t msr, bool write, uint64_t &operand,
                                         const syle_ap_msr_model_ops &ops) noexcept {
    if (!ops.pmu_msr || !ops.model_msr || !ops.pat_types_valid || !ops.rd || !ops.wr)
        return CPU_MSR_FAILED;
    const cpu_msr_model_result pmu = ops.pmu_msr(ops.ctx, msr, write, &operand);
    cpu_msr_model_result modeled = (pmu == CPU_MSR_UNKNOWN)
                                       ? ops.model_msr(ops.ctx, msr, write, &operand)
                                       : pmu;
    if (msr == 0x277u) {
        if (write && !ops.pat_types_valid(operand))
            return CPU_MSR_GP;
        if (write ? !ops.wr(0x2804u, operand) : !ops.rd(0x2804u, &operand))
            return CPU_MSR_FAILED;
        modeled = CPU_MSR_VALID;
    }
    return modeled;
}
}  // namespace syle::vm_runtime

extern "C" bool syle_ap_prepare_entry_run(unsigned *vector, const struct syle_ap_prepare_entry_ops *ops) {
    return vector && ops && syle::vm_runtime::ap_prepare_entry_run(*vector, *ops);
}

extern "C" bool syle_ap_cpuid_query(uint32_t leaf, uint32_t sub, struct cpu_cpuid_result *out,
                                    const struct syle_ap_cpuid_ops *ops) {
    return out && ops && syle::vm_runtime::ap_cpuid_query(leaf, sub, *out, *ops);
}

extern "C" enum cpu_msr_model_result syle_ap_msr_model_access(uint32_t msr, bool write, uint64_t *operand,
                                                              const struct syle_ap_msr_model_ops *ops) {
    return (operand && ops) ? syle::vm_runtime::ap_msr_model_access(msr, write, *operand, *ops) : CPU_MSR_FAILED;
}
