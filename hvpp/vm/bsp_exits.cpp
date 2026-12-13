#include "bsp_exits.h"
#include "exception_handler.h"
#include "firmware_observe.h"
#include "hv_access.h"
#include "vm_profile.h"
#include "../support/diag.hpp"

#include "ap_runtime.h"
#include "vcpu/instructions.h"
#include "vcpu/ext/pmu.h"
#include "vcpu/ext/cache.h"
#include "../hv/abi/retire.h"
#include "../hv/abi/nested_ops.h"

extern "C" {
#include "../../hv/arch/x86/code_segment.h"
#include "../../hv/core/firmware_vcpu.h"
#include "../../hv/firmware_boot_cpu.h"
#include "../../hv/firmware_cpu_mode_de.h"
#include "../../hv/firmware_memory.h"
#include "../../hv/firmware_apic_exit.h"
#include "../../hv/firmware_mmio_memory.h"
#include "../../hv/firmware_tsc_read.h"
#include "../../hv/linux_external_irq.h"
#ifdef SYLE_UEFI_BSP_PROVIDER
#include "../../hv/core/firmware_vm.h"
#include "bsp_provider.h"
#endif
}



namespace syle::vm_runtime {
    namespace {
        struct fixture_bsp : syle_bsp_exit_ops {
            const syle::vm_profile profile;
            explicit fixture_bsp(const syle_bsp_exit_ops &ops) noexcept
                : syle_bsp_exit_ops(ops),
                  profile(syle::vm_profile::from_c(ops.profile)) {}
            bool pause_value(uint32_t field, uint64_t *value) const {
                return pause_read(const_cast<fixture_bsp *>(this), field, value);
            }
        };

#ifdef SYLE_UEFI_BSP_PROVIDER
        struct native_bsp {
            firmware_vm &vm;
            const syle_bsp_native_state state;
            const syle::vm_profile profile = syle::vm_profile::from_c(state.profile);
            firmware_memory *memory = vm.memory;
            ftsc_state *tsc = &vm.tsc;
            const syle_nested_ops *nested = state.nested ? &vm.nested_ops : nullptr;
            const win_cpu_identity *identity = state.identity;
            static bool native_halt_read(void *, uint32_t field, uint64_t *value) {
                return syle::vm::vmcs_read_traced(field, value);
            }
            static void native_halt_fatal(void *) {
                (void)syle_bsp_native_commit_failed();
            }
            const syle_halt_io halt_binding = state.halt
                ? syle_halt_io{nullptr, state.halt_supported, native_halt_read, syle::vm::vmcs_irq_write, native_halt_fatal}
                : syle_halt_io{};
            const syle_halt_io *halt_io = state.halt ? &halt_binding : nullptr;
            bool *bsp_halted = &vm.bsp_halted;
            uint64_t domain = state.domain, ept_caps = state.ept_caps;
            uint32_t clock_cpu = state.clock_cpu;
            unsigned cpu_count = state.cpu_count;
            bool scaled_tsc = state.scaled_tsc, handoff = vm.smp.handoff,
                 trace_quiet = vm.trace_quiet, inject_gp = state.inject_gp;

            explicit native_bsp(firmware_vm &owner) noexcept
                : vm(owner), state(syle_bsp_get_native_state(&owner)) {}

            bool pause_value(uint32_t field, uint64_t *value) const {
                return state.pause && syle::vm::vmcs_read_traced(field, value);
            }
        };
#endif

        bool has_read(const fixture_bsp &b) { return b.read; }
        bool call_read(const fixture_bsp &b, uint32_t field, uint64_t *value) { return b.read(field, value); }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool has_read(const native_bsp &b) { (void)b; return true; }
        bool call_read(const native_bsp &b, uint32_t field, uint64_t *value) { (void)b; return syle::vm::vmcs_read(field, value); }
#endif
        bool has_write(const fixture_bsp &b) { return b.write; }
        bool call_write(const fixture_bsp &b, uint32_t field, uint64_t value) { return b.write(field, value); }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool has_write(const native_bsp &b) { (void)b; return true; }
        bool call_write(const native_bsp &b, uint32_t field, uint64_t value) { (void)b; return syle::vm::vmcs_write(field, value); }
#endif
        bool call_irq_write(const fixture_bsp &b, void *ctx, uint32_t field, uint64_t value) { return b.irq_write(ctx, field, value); }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool call_irq_write(const native_bsp &b, void *ctx, uint32_t field, uint64_t value) { (void)b; return syle::vm::vmcs_irq_write(ctx, field, value); }
#endif
        bool has_fetch(const fixture_bsp &b) { return b.fetch; }
        size_t call_fetch(const fixture_bsp &b, uint64_t rip, uint8_t *bytes) { return b.fetch(rip, bytes); }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool has_fetch(const native_bsp &b) { (void)b; return true; }
        size_t call_fetch(const native_bsp &b, uint64_t rip, uint8_t *bytes) { (void)b; return syle_bsp_native_fetch(rip, bytes); }
#endif
        bool has_query_cpuid(const fixture_bsp &b) { return b.query_cpuid; }
        bool call_query_cpuid(const fixture_bsp &b, uint32_t leaf, uint32_t sub, fcp_result *out) { return b.query_cpuid(leaf, sub, out); }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool has_query_cpuid(const native_bsp &b) { (void)b; return true; }
        bool call_query_cpuid(const native_bsp &b, uint32_t leaf, uint32_t sub, fcp_result *out) { (void)b; return syle_bsp_native_cpuid(leaf, sub, out); }
#endif
        bool has_trace_cpuid(const fixture_bsp &b) { return b.trace_cpuid; }
        bool call_trace_cpuid(const fixture_bsp &b, uint32_t leaf, uint32_t sub, fcp_result *out) { return b.trace_cpuid(leaf, sub, out); }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool has_trace_cpuid(const native_bsp &b) { (void)b; return b.state.trace_cpuid; }
        bool call_trace_cpuid(const native_bsp &b, uint32_t leaf, uint32_t sub, fcp_result *out) { (void)b; return syle_bsp_native_trace_cpuid(leaf, sub, out); }
#endif
        bool has_clock_sync(const fixture_bsp &b) { return b.clock_sync; }
        bool call_clock_sync(const fixture_bsp &b) { return b.clock_sync(); }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool has_clock_sync(const native_bsp &b) { (void)b; return true; }
        bool call_clock_sync(const native_bsp &b) { (void)b; return syle_vm_clock_sync(); }
#endif
        bool has_irq_identity(const fixture_bsp &b) { return b.irq_identity; }
        bool call_irq_identity(const fixture_bsp &b) { return b.irq_identity(); }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool has_irq_identity(const native_bsp &b) { (void)b; return true; }
        bool call_irq_identity(const native_bsp &b) { (void)b; return syle_vm_irq_identity(); }
#endif
        bool has_quiescent_gate(const fixture_bsp &b) { return b.quiescent_gate; }
        bool call_quiescent_gate(const fixture_bsp &b) { return b.quiescent_gate(); }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool has_quiescent_gate(const native_bsp &b) { (void)b; return b.state.pause; }
        bool call_quiescent_gate(const native_bsp &b) { (void)b; return syle_bsp_native_quiescent(); }
#endif
        bool has_tsc_ready(const fixture_bsp &b) { return b.tsc_ready; }
        bool call_tsc_ready(const fixture_bsp &b) { return b.tsc_ready(); }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool has_tsc_ready(const native_bsp &b) { (void)b; return true; }
        bool call_tsc_ready(const native_bsp &b) { (void)b; return syle_bsp_native_tsc_ready(); }
#endif
        bool has_debug_gate(const fixture_bsp &b) { return b.debug_gate; }
        bool call_debug_gate(const fixture_bsp &b, fcmd_gate *gate) { return b.debug_gate(gate); }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool has_debug_gate(const native_bsp &b) { (void)b; return true; }
        bool call_debug_gate(const native_bsp &b, fcmd_gate *gate) { (void)b; return syle_bsp_native_debug_gate(gate); }
#endif
        bool has_invlpg(const fixture_bsp &b) { return b.invlpg; }
        bool call_invlpg(const fixture_bsp &b, const uint64_t *gpr, uint64_t rip, uint64_t q, unsigned len, bool scaled) { return b.invlpg(gpr, rip, q, len, scaled); }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool has_invlpg(const native_bsp &b) { (void)b; return b.state.disk; }
        bool call_invlpg(const native_bsp &b, const uint64_t *gpr, uint64_t rip, uint64_t q, unsigned len, bool scaled) { (void)b; return syle_vm_invlpg(gpr, rip, q, len, scaled); }
#endif
        bool has_commit_failed(const fixture_bsp &b) { return b.commit_failed; }
        bool call_commit_failed(const fixture_bsp &b) { return b.commit_failed(); }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool has_commit_failed(const native_bsp &b) { (void)b; return true; }
        bool call_commit_failed(const native_bsp &b) { (void)b; return syle_bsp_native_commit_failed(); }
#endif
        bool has_trace_text(const fixture_bsp &b) { return b.trace_text; }
        void call_trace_text(const fixture_bsp &b, const char *str) { return b.trace_text(str); }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool has_trace_text(const native_bsp &b) { (void)b; return true; }
        void call_trace_text(const native_bsp &b, const char *str) { (void)b; syle::diag::text(str); }
#endif
        bool has_trace_hex(const fixture_bsp &b) { return b.trace_hex; }
        void call_trace_hex(const fixture_bsp &b, uint64_t value) { return b.trace_hex(value); }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool has_trace_hex(const native_bsp &b) { (void)b; return true; }
        void call_trace_hex(const native_bsp &b, uint64_t value) { (void)b; syle::diag::hex(value); }
#endif
        bool has_observe_halt(const fixture_bsp &b) { return b.observe_halt; }
        void call_observe_halt(const fixture_bsp &b, uint64_t rip, uint64_t flags) { return b.observe_halt(rip, flags); }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool has_observe_halt(const native_bsp &b) { (void)b; return b.state.observe_halt; }
        void call_observe_halt(const native_bsp &b, uint64_t rip, uint64_t flags) {
            if (b.state.observe_halt)
                syle_diag_irq(SYLE_DIAG_IRQ_HALT, nullptr, 0, static_cast<unsigned>(flags), rip,
                              b.vm.bsp.firmware_apic.device.apic.irq.tpr);
        }
#endif
        bool has_irq_write(const fixture_bsp &b) { return b.irq_write; }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool has_irq_write(const native_bsp &) { return true; }
#endif
        bool has_pause(const fixture_bsp &b) { return b.pause_read; }
#ifdef SYLE_UEFI_BSP_PROVIDER
        bool has_pause(const native_bsp &b) { return b.state.pause; }
#endif

        template <class B>
        struct cpuid_call {
            firmware_vcpu_execution &cpu;
            const firmware_exit_frame &frame;
            const B &ops;
        };

        template <class B>
        bool inject_gp(firmware_vcpu_execution &cpu, uint64_t flags, const B &o) {
            if (!o.inject_gp || !has_read(o) || !has_write(o))
                return false;
            return exception_inject_gp(cpu.gp, cpu.legacy_pic.runtime.inflight, cpu.irq_window.armed,
                                       cpu.legacy_pic.window, flags, const_cast<B *>(&o),
                [](void *raw, uint32_t field, uint64_t *out) {
                    return call_read(*static_cast<const B *>(raw), field, out);
                },
                [](void *raw, uint32_t field, uint64_t value) {
                    return call_write(*static_cast<const B *>(raw), field, value);
                });
        }

        template <class B>
        bool cpuid_query(void *ctx, uint32_t leaf, uint32_t sub, cpu_cpuid_result *out) {
            auto &c = *static_cast<cpuid_call<B> *>(ctx);
            const auto &profile = c.ops.profile;
            fcp_result r{};
            if (!has_query_cpuid(c.ops) || !call_query_cpuid(c.ops, leaf, sub, &r))
                return false;
            if (profile.smp && (!has_trace_cpuid(c.ops) || !call_trace_cpuid(c.ops, leaf, sub, &r)))
                syle_ap_cpu_identity(leaf, sub, 0, c.ops.cpu_count, profile.runtime_smp || profile.native_irq_policy,
                                     &r);
            if (c.ops.nested && leaf == 1)
                r.c |= 1u << 5;
            if (profile.native_irq_policy) {
                if (c.ops.identity)
                    win_report_cpu_identity(c.ops.identity, leaf, &r);
                win_xstate_cpuid(leaf, sub, c.cpu.native.extra_cr4, c.cpu.mode.cr4, &r);
                if (leaf == 10 && c.cpu.native.pmu_available)
                    r = {GPM_CPUID_EAX, GPM_CPUID_EBX, 0, 0};
            }
            *out = {r.a, r.b, r.c, r.d};
            call_trace_text(c.ops, "OVMF.CLOCK_APIC CPUID minimal startup profile\n");
            return true;
        }

        template <class B>
        bool cpuid_write(void *ctx, uint32_t field, uint64_t value) {
            auto &c = *static_cast<cpuid_call<B> *>(ctx);
            if (field == 0x681e && c.ops.profile.native_irq_policy)
                value = x86_flat_user_next_ip(c.frame.cs, c.frame.user_ar, value);
            return call_write(c.ops, field, value) || call_commit_failed(c.ops);
        }

        template <class B>
        bool cpuid_exit(firmware_vcpu_execution &cpu, const firmware_exit_frame &f, const B &o) {
            if (f.len != 2 || f.rip > UINT64_MAX - f.len || !has_commit_failed(o))
                return false;
            cpuid_call c{cpu, f, o};
            const cpu_instruction insn{cpu.native.gpr, f.rip, f.len, f.q, 10, cpu.mode.cr4};
            const cpu_instruction_io io{&c, nullptr, cpuid_write<B>, nullptr};
            if (!cpu_instruction_cpuid(&insn, &io, cpuid_query<B>))
                return false;
            if (o.profile.native_irq_policy && (f.cs & 3) == 3)
                syle::diag::on_exit(SYLE_DIAG_FIRST_CPUID, f.rip);
            return true;
        }

        template <class B>
        bool dr_exit(firmware_vcpu_execution &cpu, const firmware_exit_frame &f, const B &o) {
            if (f.len > 15 || !has_fetch(o) || !has_clock_sync(o) || !has_irq_identity(o) || !has_debug_gate(o) ||
                !has_irq_write(o))
                return false;
            uint8_t bytes[15];
            const size_t n = call_fetch(o, f.rip, bytes);
            fcmd_gate gate;
            uint64_t event, regs[16];
            if (!call_clock_sync(o) || !call_irq_identity(o) || !syle::diag::ok() || !call_debug_gate(o, &gate) ||
                !cpu.debug_read.ready || cpu.debug_read.failed || f.blocking || f.pending_debug ||
                static_cast<uint32_t>(f.vector) || !call_read(o, 0x4016, &event) || event)
                return false;
            constexpr unsigned map[]{0, 2, 3, 1, 0, 6, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14};
            for (unsigned i = 0; i < 16; ++i) {
                if (i == 4) {
                    if (!call_read(o, 0x681c, &regs[i]))
                        return false;
                } else
                    regs[i] = cpu.native.gpr[map[i]];
            }
            const bool virtual_dr6 = o.profile.native_irq_policy;
            if (virtual_dr6)
                cpu.debug.single_step = (cpu.native.guest_dr6 & (1u << 14)) != 0;
            if (!fbd_apply(&cpu.debug, regs, f.rip, f.flags, f.q, static_cast<unsigned>(f.len), bytes, n, const_cast<B *>(&o),
                           [](void *raw, uint32_t field, uint64_t value) {
                               return call_irq_write(*static_cast<const B *>(raw), nullptr, field, value);
                           })) {
                if (cpu.debug.failed)
                    cpu.debug_read.failed = true;
                return false;
            }
            if (virtual_dr6) {
                if (virtual_dr6 && (f.q & 0x17) == 0x16 && cpu.debug.single_step)
                    syle::diag::on_exit(SYLE_DIAG_FIRST_STEP, f.rip);
                if ((f.q & 0x17) == 6)
                    cpu.native.guest_dr6 = UINT64_C(0xffff0ff0) | (uint64_t{cpu.debug.single_step} << 14);
            }
            for (unsigned i = 0; i < 16; ++i)
                if (i != 4)
                    cpu.native.gpr[map[i]] = regs[i];
            return true;
        }

        template <class B>
        bool write_vmcs(void *raw, uint32_t field, uint64_t value) {
            return call_write(*static_cast<const B *>(raw), field, value);
        }

        template <class B>
        bool halt_exit(firmware_vcpu_execution &cpu, const firmware_exit_frame &f, const B &o) {
            if (!o.halt_io)
                return false;
            if (o.profile.runtime_smp && o.handoff && cpu.legacy_pic.active && !(f.flags & 0x200)) {
                if (!o.bsp_halted || f.len != 1 || f.blocking || f.pending_debug || !call_write(o, 0x681e, f.rip + f.len))
                    return false;
                *o.bsp_halted = true;
                return true;
            }
            if (!o.memory || !cpu.irq_session.ready || !has_irq_identity(o) || !call_irq_identity(o) ||
                !syle::diag::ok())
                return false;
            const auto &owner = cpu.irq_session.owner;
            const bool ok = syle_halt_dispatch(&cpu.halt, o.memory, o.halt_io, cpu.firmware_apic.reference,
                                               owner.pending, owner.in_service, owner.deadline_bus);
            if (ok && has_observe_halt(o))
                call_observe_halt(o, f.rip, f.flags);
            return ok;
        }

        template <class B>
        bool pause_exit(firmware_vcpu_execution &cpu, const firmware_exit_frame &f, const B &o) {
            if (!has_pause(o) || !o.memory || !has_trace_hex(o) || !has_commit_failed(o))
                return false;
            const auto &profile = o.profile;
            if (profile.smp && !cpu.irq_session.ready) {
                if (!has_quiescent_gate(o) || !call_quiescent_gate(o))
                    return false;
            } else if (!cpu.irq_session.ready || !has_irq_identity(o) || !call_irq_identity(o))
                return false;
            if (!syle::diag::ok())
                return false;
            fpa_trace trace{};
            const auto result = fpa_handle(&cpu.pause, o.memory, true, const_cast<B *>(&o),
                                           [](void *raw, uint32_t field, uint64_t *value) {
                                               return static_cast<const B *>(raw)->pause_value(field, value);
                                           }, write_vmcs<B>, &trace);
            if (!o.trace_quiet || result != FAT_COMMITTED) {
                call_trace_text(o, "OVMF.PAUSE result=");
                call_trace_hex(o, static_cast<uint64_t>(static_cast<int64_t>(result)));
                call_trace_text(o, " rip=");
                call_trace_hex(o, trace.rip);
                call_trace_text(o, " length=");
                call_trace_hex(o, trace.length);
                call_trace_text(o, " flags=");
                call_trace_hex(o, trace.flags);
                call_trace_text(o, " primary=");
                call_trace_hex(o, trace.primary);
                call_trace_text(o, " secondary=");
                call_trace_hex(o, trace.secondary);
                call_trace_text(o, " available=");
                call_trace_hex(o, trace.available);
                call_trace_text(o, " byte0=");
                call_trace_hex(o, trace.bytes[0]);
                call_trace_text(o, " byte1=");
                call_trace_hex(o, trace.bytes[1]);
                call_trace_text(o, " completed=");
                call_trace_hex(o, cpu.pause.completed);
                call_trace_text(o, " terminal=");
                call_trace_hex(o, cpu.pause.failed);
                call_trace_text(o, " same_instruction_and_clock_semantics\n");
            }
            if (result == FAT_FATAL)
                call_commit_failed(o);
            if (result == FAT_COMMITTED && profile.native_irq_policy && (f.cs & 3) == 3)
                syle::diag::on_exit(SYLE_DIAG_FIRST_PAUSE, f.rip);
            return result == FAT_COMMITTED;
        }
    }  // namespace

    template <class B>
    bool tsc_exit(firmware_vcpu_execution &, uint64_t, const firmware_exit_frame &, const B &) noexcept;

    template <class B>
    bool dispatch_bsp(firmware_vcpu_execution &cpu, const firmware_exit_frame &f, const B &o) noexcept {
        if (!has_read(o) || !has_write(o) || !has_trace_text(o))
            return false;
        if (f.reason == 0) {
            cpu.debug_read.failed = true;
            call_trace_text(o, "OVMF.IRQ exception_exit_no_debug_state_resume\n");
            return false;
        }
        if (f.reason == 12)
            return halt_exit(cpu, f, o);
        if (f.reason == 40)
            return pause_exit(cpu, f, o);
        if (f.reason == 29)
            return dr_exit(cpu, f, o);
        if (!syle_bsp_instruction_state(f.reason, &f)) {
            call_trace_text(o, "OVMF.CLOCK_APIC reject=instruction_state\n");
            return false;
        }
        switch (f.reason) {
            case 10:
                return cpuid_exit(cpu, f, o);
            case 14:
                return has_invlpg(o) && has_irq_identity(o) && call_irq_identity(o) &&
                       call_invlpg(o, cpu.native.gpr, f.rip, f.q, static_cast<unsigned>(f.len), o.scaled_tsc);
            case 16:
                return tsc_exit(cpu, 16, f, o);
            case 55: {
                if (!o.profile.native_irq_policy || f.len != 3 || !(cpu.mode.cr4 & FCM_OSXSAVE))
                    return false;
                const auto value = (uint64_t{static_cast<uint32_t>(cpu.native.gpr[3])} << 32) |
                                   static_cast<uint32_t>(cpu.native.gpr[0]);
                if (!fcm_xcr0_write(&cpu.native.guest_xcr0, cpu.native.gpr[2], value))
                    return inject_gp(cpu, f.flags, o);
                cpu.native.guest_xcr0_dirty = true;
                return call_write(o, 0x681e, f.rip + f.len);
            }
            case 15: {
                if (!o.profile.native_irq_policy)
                    return false;
                const auto result =
                    gpm_retire_rdpmc(&cpu.native.pmu, cpu.native.pmu_available, cpu.native.gpr, f.cs & 3, cpu.mode.cr4,
                                     f.rip, f.len, f.flags, false, const_cast<B *>(&o), write_vmcs<B>);
                if (result == GPM_INSTRUCTION_GP)
                    return inject_gp(cpu, f.flags, o);
                return result == GPM_INSTRUCTION_COMMITTED;
            }
            default:
                if (!((f.reason >= 19 && f.reason <= 27) || f.reason == 50 || f.reason == 53))
                    return false;
                return o.nested && o.nested->handle_insn &&
                       o.nested->handle_insn(o.nested->ctx, 0, static_cast<uint32_t>(f.reason), f.rip,
                                             static_cast<uint32_t>(f.len), f.q, f.flags) == SYLE_NESTED_CONTINUE;
        }
    }
    template <class B>
    bool tsc_exit(firmware_vcpu_execution &cpu, uint64_t reason, const firmware_exit_frame &f,
                  const B &o) noexcept {
    if (!o.memory || !o.tsc || !has_read(o) || !has_write(o) || !has_trace_text(o) || !has_trace_hex(o) || !has_clock_sync(o) ||
        !has_irq_identity(o) || !has_tsc_ready(o) || !has_commit_failed(o))
        return false;

    const uint64_t rip = f.rip, len = f.len, q = f.q, vector = f.vector;
    const uint64_t flags = f.flags, blocking = f.blocking, pending_debug = f.pending_debug;
    if (!call_clock_sync(o) || !call_irq_identity(o) || !call_tsc_ready(o))
        return false;
    fmm_memory m{};
    m.memory = o.memory;
    fat_exit e{};
    e.rip = rip;
    e.qualification = q;
    e.reason = reason;
    e.rflags = flags;
    e.blocking = blocking;
    e.pending_debug = pending_debug;
    e.vectoring = static_cast<uint32_t>(vector);
    uint64_t ar, selector, event, primary;
    if (!call_read(o, 0x6800, &m.cr0) || !call_read(o, 0x6802, &m.cr3) || !call_read(o, 0x6804, &m.cr4) || !call_read(o, 0x2806, &m.efer) ||
        !call_read(o, 0x6808, &m.cs_base) || !call_read(o, 0x4816, &ar) || !call_read(o, 0x0802, &selector) || !call_read(o, 0x681a, &e.dr7) ||
        !call_read(o, 0x4016, &event) || event > UINT32_MAX || !call_read(o, 0x4002, &primary) ||
        (reason == 16 && !(primary & (1u << 12))))
        return false;
    m.cs_ar = (uint32_t)ar;
    m.cs_selector = (uint16_t)selector;
    e.entry_event = (uint32_t)event;
    call_trace_text(o, "OVMF.CLOCK_APIC ept_snapshot_ready cr0=");
    call_trace_hex(o, m.cr0);
    call_trace_text(o, " cr3=");
    call_trace_hex(o, m.cr3);
    call_trace_text(o, " cr4=");
    call_trace_hex(o, m.cr4);
    call_trace_text(o, " cs_ar=");
    call_trace_hex(o, ar);
    call_trace_text(o, " ept_caps=");
    call_trace_hex(o, o.ept_caps);
    call_trace_text(o, "\n");
    uint8_t bytes[15];
    size_t available = fmm_fetch(&m, rip, bytes);
    call_trace_text(o, "OVMF.TSC actual_bytes available=");
    call_trace_hex(o, available);
    for (size_t i = 0; i < available; i++) {
        call_trace_text(o, " byte=");
        call_trace_hex(o, bytes[i]);
    }
    call_trace_text(o, " len=");
    call_trace_hex(o, len);
    call_trace_text(o, " primary=");
    call_trace_hex(o, primary);
    call_trace_text(o, " cr4=");
    call_trace_hex(o, m.cr4);
    call_trace_text(o, " cs=");
    call_trace_hex(o, selector);
    call_trace_text(o, " flags=");
    call_trace_hex(o, flags);
    call_trace_text(o, " reference=");
    call_trace_hex(o, cpu.firmware_apic.reference);
    call_trace_text(o, " origin=");
    call_trace_hex(o, o.tsc->origin);
    call_trace_text(o, " last=");
    call_trace_hex(o, o.tsc->last);
    call_trace_text(o, " epoch=");
    call_trace_hex(o, o.tsc->epoch);
    call_trace_text(o, " cpu=");
    call_trace_hex(o, o.tsc->cpu);
    call_trace_text(o, "\n");
    if (!syle::diag::ok())
        return false;
    struct ftsc_sample sample = {.domain = o.domain,
                                 .epoch = cpu.firmware_apic.epoch,
                                 .reference = cpu.firmware_apic.reference,
                                 .cpu = o.clock_cpu,
                                 .source_admitted = call_tsc_ready(o)};
    enum fat_result result = ftsc_read(o.tsc, &sample, cpu.native.gpr, &m, &e, (unsigned)len, true,
                                       const_cast<B *>(&o), write_vmcs<B>);
    call_trace_text(o, "OVMF.TSC result=");
    call_trace_hex(o, (uint64_t)(int64_t)result);
    call_trace_text(o, " eax=");
    call_trace_hex(o, cpu.native.gpr[0]);
    call_trace_text(o, " edx=");
    call_trace_hex(o, cpu.native.gpr[3]);
    call_trace_text(o, " terminal=");
    call_trace_hex(o, o.tsc->failed);
    call_trace_text(o, "\n");
    if (result == FAT_FATAL)
        call_commit_failed(o);
    return result == FAT_COMMITTED;
}


    bool bsp_exit(firmware_vcpu_execution &cpu, const firmware_exit_frame &f, const syle_bsp_exit_ops &o) noexcept {
        return dispatch_bsp(cpu, f, fixture_bsp(o));
    }

    bool bsp_tsc_exit(firmware_vcpu_execution &cpu, uint64_t reason, const firmware_exit_frame &f,
                      const syle_bsp_exit_ops &o) noexcept {
        return tsc_exit(cpu, reason, f, fixture_bsp(o));
    }
}  // namespace syle::vm_runtime

extern "C" bool syle_bsp_exit(firmware_vcpu_execution *cpu, const firmware_exit_frame *f, const syle_bsp_exit_ops *o) {
    return cpu && f && o && syle::vm_runtime::bsp_exit(*cpu, *f, *o);
}
extern "C" bool syle_bsp_tsc_exit(firmware_vcpu_execution *cpu, uint64_t reason, const firmware_exit_frame *f,
                                  const syle_bsp_exit_ops *o) {
    return cpu && f && o && syle::vm_runtime::bsp_tsc_exit(*cpu, reason, *f, *o);
}

extern "C" bool syle_bsp_wbinvd_exit(fwb_state *cache, bool *cache_attempted,
                                     const firmware_exit_frame *f,
                                     const syle_bsp_wbinvd_ops *ops) {
    if (!cache || !f || !ops || !ops->read_ctx || !ops->write_ctx)
        return false;
    const uint64_t rip = f->rip, len = f->len, q = f->q, cs = f->cs, flags = f->flags;
    if (ops->direct_fast_path) {
        if (q || len != 2u || (cs & 3u) || rip > UINT64_MAX - len)
            return false;
        struct fast_ctx {
            fwb_state *state;
            vmx_retirement retirement;
            uint64_t next;
            bool (*write_ctx)(void *, uint32_t, uint64_t);
        } c{cache, {}, rip + len, ops->write_ctx};
        if (!vmx_capture_quiet_retirement(&c.retirement, nullptr, ops->read_ctx))
            return false;
        auto barrier = [](void *) -> bool {
            __asm__ volatile("mfence" ::: "memory");
            return true;
        };
        auto retire = [](void *ctx) -> bool {
            const auto *fc = static_cast<const fast_ctx *>(ctx);
            return vmx_retire(fc->retirement.flags, fc->retirement.blocking, fc->next,
                              &fc->state->failed, &fc->state->busy, nullptr, fc->write_ctx);
        };
        return fwb_effect(c.state, true, &c, barrier, retire);
    }
    if (!cache_attempted || !ops->read_field || !ops->fetch || !ops->sample || !ops->maintain)
        return false;
    uint64_t secondary = 0, cr0 = 0, cr3 = 0, cr4 = 0, efer = 0;
    if (!ops->read_field(0x401eu, &secondary) || !ops->read_field(0x6800u, &cr0) ||
        !ops->read_field(0x6802u, &cr3) || !ops->read_field(0x6804u, &cr4) ||
        !ops->read_field(0x2806u, &efer))
        return false;
    syle::diag::text("OVMF.CLOCK_APIC cache_exit reason54 q="); syle::diag::hex(q);
    syle::diag::text(" len="); syle::diag::hex(len);
    syle::diag::text(" secondary="); syle::diag::hex(secondary);
    syle::diag::text(" cr0="); syle::diag::hex(cr0);
    syle::diag::text(" cr3="); syle::diag::hex(cr3);
    syle::diag::text(" cr4="); syle::diag::hex(cr4);
    syle::diag::text(" efer="); syle::diag::hex(efer);
    syle::diag::text(" flags="); syle::diag::hex(flags);
    syle::diag::text("\n");
    if (ops->diag_rip)
        ops->diag_rip(rip);
    vmx_retirement retirement{};
    uint8_t bytes[15]{};
    const size_t available = ops->fetch(rip, bytes);
    if (!vmx_capture_quiet_retirement(&retirement, nullptr, ops->read_ctx) ||
        !(secondary & (UINT64_C(1) << 6u)) ||
        !(ops->host_secondary_caps & (UINT64_C(1) << 38u)) || !ops->cache_allowed)
        return false;
    if (*cache_attempted)
        return false;
    syle::diag::text("OVMF.CACHE_KVM exported_secondary_caps=");
    syle::diag::hex(ops->host_secondary_caps);
    syle::diag::text("\n");
    const bool result = fwb_apply_retire(cache, 54u, q, rip, static_cast<unsigned>(len),
                                         static_cast<unsigned>(cs & 3u), bytes, available,
                                         &retirement, true, true, cache_attempted,
                                         ops->sample, ops->maintain, ops->write_ctx);
    syle::diag::text("OVMF.CACHE_KVM transaction_result="); syle::diag::hex(result);
    syle::diag::text(" attempted="); syle::diag::hex(*cache_attempted);
    syle::diag::text(" terminal="); syle::diag::hex(cache->failed);
    syle::diag::text("\n");
    return result;
}

namespace syle::vm_runtime {
int bsp_profile_msr(uint64_t reason, const firmware_exit_frame &frame, uint64_t gpr[15],
                    const syle_bsp_profile_msr_ops &ops) noexcept {
    if (!gpr || !ops.rd || !ops.wr || !ops.inject_gp)
        return -1;
    if ((reason != 31u && reason != 32u) || frame.len != 2u || frame.q != 0u)
        return 0;
    const uint32_t id = static_cast<uint32_t>(gpr[2]);
    const bool write = (reason == 32u);
    uint64_t value = (static_cast<uint64_t>(static_cast<uint32_t>(gpr[3])) << 32u) |
                     static_cast<uint32_t>(gpr[0]);
    int result = 0;
    if (ops.pmu_msr)
        result = ops.pmu_msr(ops.ctx, id, write, &value);
    if (result == 0) {
        if (id == 0x277u) {
            if (write && (!ops.pat_types_valid || !ops.pat_types_valid(value)))
                return ops.inject_gp(ops.ctx, frame.flags) ? 1 : -1;
            if (write ? !ops.wr(0x2804u, value) : !ops.rd(0x2804u, &value))
                return -1;
            result = 1;
        } else if (ops.model_msr) {
            bool mtrr_dirty = false;
            result = ops.model_msr(ops.ctx, id, write, &value, &mtrr_dirty);
            if (result > 0 && write && id >= 0x200u && id <= 0x2ffu && mtrr_dirty) {
                if (!ops.refresh_mtrr_types || !ops.refresh_mtrr_types(ops.ctx))
                    return -1;
            }
        }
    }
    if (result < 0)
        return ops.inject_gp(ops.ctx, frame.flags) ? 1 : -1;
    if (result > 0) {
        if (!ops.wr(0x681eu, frame.rip + frame.len))
            return -1;
        if (!write) {
            gpr[0] = static_cast<uint32_t>(value);
            gpr[3] = static_cast<uint32_t>(value >> 32u);
        }
        return 1;
    }
    return 0;
}
}  // namespace syle::vm_runtime

extern "C" int syle_bsp_profile_msr(uint64_t reason, const struct firmware_exit_frame *frame,
                                    uint64_t gpr[15], const struct syle_bsp_profile_msr_ops *ops) {
    return (frame && ops) ? syle::vm_runtime::bsp_profile_msr(reason, *frame, gpr, *ops) : -1;
}

namespace syle::vm_runtime {
lvs_result bsp_e1_run(syle_e1_trace_state &state, const syle_e1_run_ops &ops) noexcept {
    if (!ops.rd || !ops.wr || !ops.run_once)
        return LVS_BAD_STATE;
    uint64_t entry = 0, primary = 0, ip = 0, sp = 0;
    if (!ops.rd(0x4016u, &entry))
        return LVS_BAD_STATE;
    const bool start = (entry == UINT64_C(0x800000e1)) && ops.tpr_value;
    if (!start && !state.active)
        return ops.run_once(ops.ctx);
    if (!ops.tpr_value || !ops.gpr || !ops.entry_status || !ops.resume || !ops.fetch || !ops.read_reg)
        return LVS_BAD_STATE;
    if (!ops.rd(0x681eu, &ip) || !ops.rd(0x681cu, &sp) || !ops.rd(0x4002u, &primary) ||
        !(ops.host_primary_caps & (UINT64_C(1) << 59u)) || (primary & (1u << 27u)))
        return LVS_BAD_STATE;
    if (start) {
        if (state.active && ops.report)
            ops.report(ops.ctx, "superseded", ip, sp);
        state.active = true;
        state.sequence++;
        state.count = 0;
        state.calls = 0;
        state.high_halt_reported = false;
        state.entry_tpr = *ops.tpr_value;
        state.handler_ip = 0;
        state.iret_ip = 0;
        state.steps = 0;
        state.lost = 0;
        state.interrupted_ip = ip;
        state.interrupted_sp = sp;
    }
    if (!ops.wr(0x4002u, primary | (1u << 27u)))
        return LVS_BAD_STATE;
    lvs_result result = LVS_BAD_STATE;
    for (unsigned burst = 0; burst < 32u; ++burst) {
        uint8_t bytes[15]{};
        const unsigned n = entry ? 0u : static_cast<unsigned>(ops.fetch(ip, bytes));
        const bool mov = n >= 4u && (bytes[0] & 0xf4u) == 0x44u && bytes[1] == 0x0fu &&
                         bytes[2] == 0x22u && (bytes[3] & 0xf8u) == 0xc0u;
        const bool iret = n && (bytes[0] == 0xcfu || (n >= 2u && bytes[0] == 0x48u && bytes[1] == 0xcfu));
        uint64_t value = 0, next = 0, next_sp = 0, reason = 0;
        const unsigned before = *ops.tpr_value;
        if (!entry && !n)
            state.lost++;
        if (mov && !ops.read_reg(ops.gpr, (bytes[3] & 7u) | ((bytes[0] & 1u) << 3u), &value)) {
            result = LVS_BAD_STATE;
            break;
        }
        result = ops.run_once(ops.ctx);
        if (result != LVS_EXIT || *ops.entry_status != 1u)
            break;
        if (!ops.rd(0x4402u, &reason) || !ops.rd(0x681eu, &next) || !ops.rd(0x681cu, &next_sp)) {
            result = LVS_BAD_STATE;
            break;
        }
        state.steps++;
        if (start && entry && reason == 37u)
            state.handler_ip = next;
        if (n >= 5u && bytes[0] == 0xe8u && reason == 37u) {
            const unsigned slot = state.calls++ % 16u;
            if (ops.record_call)
                ops.record_call(ops.ctx, slot, ip, next);
        }
        if (mov && next == ip + 4u) {
            if (state.count < 128u) {
                const unsigned idx = state.count++;
                if (ops.record_write)
                    ops.record_write(ops.ctx, idx, ip, value, before, *ops.tpr_value);
            } else {
                state.lost++;
            }
        }
        if (iret && next == state.interrupted_ip && next_sp == state.interrupted_sp) {
            state.iret_ip = ip;
            const unsigned class_bit = 1u << (state.entry_tpr >> 4u);
            if (!(state.reported_classes & class_bit) || *ops.tpr_value != state.entry_tpr) {
                if (ops.report)
                    ops.report(ops.ctx, "iret", next, next_sp);
                state.reported_classes |= class_bit;
            }
            state.active = false;
        } else if (reason == 12u && *ops.tpr_value >= 0xe0u && !state.high_halt_reported) {
            if (ops.report)
                ops.report(ops.ctx, "hlt_before_return", next, next_sp);
            state.high_halt_reported = true;
        }
        if (reason != 37u || entry || !state.active || burst == 31u)
            break;
        ip = next;
        *ops.resume = 1u;
        *ops.entry_status = UINT32_MAX;
    }
    if (result == LVS_HOST_DIRTY)
        return LVS_HOST_DIRTY;
    if (!ops.wr(0x4002u, primary))
        return result == LVS_EXIT ? LVS_BAD_STATE : result;
    return result;
}
}  // namespace syle::vm_runtime

extern "C" enum lvs_result syle_bsp_e1_run(struct syle_e1_trace_state *state,
                                           const struct syle_e1_run_ops *ops) {
    return (state && ops) ? syle::vm_runtime::bsp_e1_run(*state, *ops) : LVS_BAD_STATE;
}

namespace syle::vm_runtime {
bool bsp_irq_identity(const syle_bsp_irq_identity_ops &v) noexcept {
    if (!v.quiescent || !v.rd || !v.host_events_exit || !v.cs_identity_ok)
        return false;
    if ((v.expected_primary & 4u) ||
        v.vmptrst_bad || v.current_vmcs != v.bsp_vmcs_page || !v.host_ready || v.host_quarantined ||
        !v.host_safe || (v.host_flags & 0x200u) || v.lvn_armed_rip || !v.quiescent(v.ctx) ||
        v.gate_primary != (v.expected_primary | (v.irq_window_armed ? 4u : 0u)) ||
        !(v.gate_primary & (1u << 31u)))
        return false;
    uint64_t secondary = 0, eptp = 0, pin = 0, efer = 0, cs = 0, cs_ar = 0, cr4 = 0;
    return v.rd(0x401eu, &secondary) && secondary == v.expected_secondary &&
        v.rd(0x201au, &eptp) && eptp == v.expected_eptp &&
        v.rd(0x4000u, &pin) && pin == v.expected_pin && !(pin & 0x80u) && v.host_events_exit(pin) &&
        v.gate_entry == (v.expected_entry | 0x200u) && !(v.gate_entry & ~UINT64_C(0xd3ff)) &&
        v.rd(0x2806u, &efer) && (efer & ~v.efer_allowed_mask) == 0x500u &&
        v.rd(0x0802u, &cs) && cs != 0u && cs <= UINT16_MAX &&
        v.rd(0x4816u, &cs_ar) && v.cs_identity_ok(v.ctx, cs, cs_ar) &&
        v.rd(0x6804u, &cr4) && !(cr4 & ~v.cr4_allowed_mask);
}

bool bsp_irq_snapshot(const syle_bsp_irq_snapshot_ops &ops, uint64_t &rflags_out,
                      uint32_t &blocking_out, uint32_t &activity_out,
                      uint32_t &primary_out) noexcept {
    if (!ops.identity || !ops.rd || !ops.identity(ops.ctx))
        return false;
    uint64_t flags = 0, block = 0, activity = 0, event = 0, vector = 0, debug = 0, dr7 = 0, p = 0;
    if (!ops.rd(0x6820u, &flags) || !ops.rd(0x4824u, &block) || !ops.rd(0x4826u, &activity) ||
        !ops.rd(0x4016u, &event) || !ops.rd(0x6822u, &debug) || !ops.rd(0x681au, &dr7) ||
        !ops.rd(0x4002u, &p) || (ops.resume && !ops.rd(0x4408u, &vector)) ||
        debug || dr7 != 0x400u || !(flags & 2u) || (flags & ~UINT64_C(0x250ed7)) || (flags & 0x100u) ||
        (vector & 0x80000000u) || block > 2u || activity > 1u || event || p > UINT32_MAX)
        return false;
    rflags_out = flags;
    blocking_out = static_cast<uint32_t>(block);
    activity_out = static_cast<uint32_t>(activity);
    primary_out = static_cast<uint32_t>(p);
    if (ops.log_fresh_gate && ops.log_gate)
        ops.log_gate(ops.ctx, flags, block, activity, vector);
    return true;
}

bool bsp_dirty_admit(const syle_bsp_dirty_admit_ops &v) noexcept {
    if (!v.quiescent || !v.rd || !v.host_safe || (v.host_flags & 0x200u) || v.lvn_armed_rip ||
        !v.quiescent(v.ctx))
        return false;
    uint64_t primary = 0, secondary = 0, eptp = 0;
    return v.rd(0x4002u, &primary) && (primary & (UINT64_C(1) << 31u)) &&
        v.rd(0x401eu, &secondary) && secondary == v.expected_secondary &&
        v.rd(0x201au, &eptp) && eptp == v.expected_eptp && (eptp & 4095u) == 0x1eu;
}
}  // namespace syle::vm_runtime

extern "C" bool syle_bsp_irq_identity(const struct syle_bsp_irq_identity_ops *ops) {
    return ops && syle::vm_runtime::bsp_irq_identity(*ops);
}
extern "C" bool syle_bsp_irq_snapshot(const struct syle_bsp_irq_snapshot_ops *ops,
                                      uint64_t *rflags_out, uint32_t *blocking_out,
                                      uint32_t *activity_out, uint32_t *primary_out) {
    return ops && rflags_out && blocking_out && activity_out && primary_out &&
        syle::vm_runtime::bsp_irq_snapshot(*ops, *rflags_out, *blocking_out, *activity_out, *primary_out);
}
namespace syle::vm_runtime {
bool read_debug_gate(uint32_t host_leaf1_edx, bool allow_guest_db, bool legacy_pic_active,
                     bool debug_pf_armed, fcmd_gate &g) noexcept {
    uint64_t cr4_fixed0 = 0, cr4_fixed1 = 0, bitmap = 0;
    syle_hv_cr4_fixed(&cr4_fixed0, &cr4_fixed1);
    const uint64_t required = allow_guest_db ? 0x40u : 0x42u;
    g = {};
    g.host_leaf1_edx = host_leaf1_edx;
    g.cr4_fixed0 = cr4_fixed0;
    g.cr4_fixed1 = cr4_fixed1;
    return (host_leaf1_edx & 4u) &&
        syle::vm::vmcs_read(0x4002u, &g.primary_controls) && (g.primary_controls & (UINT64_C(1) << 23)) &&
        syle::vm::vmcs_read(0x2802u, &g.debugctl) && !g.debugctl &&
        syle::vm::vmcs_read(0x681au, &g.dr7) && g.dr7 == 0x400u &&
        syle::vm::vmcs_read(0x6822u, &g.pending_debug) && !g.pending_debug &&
        syle::vm::vmcs_read(0x4012u, &g.entry_controls) && (g.entry_controls & 4u) &&
        syle::vm::vmcs_read(0x400cu, &g.exit_controls) && (g.exit_controls & 4u) &&
        syle::vm::vmcs_read(0x4004u, &bitmap) && (bitmap & 0x42u) == required && (cr4_fixed1 & 8u) &&
        g.primary_controls <= UINT32_MAX && g.entry_controls <= UINT32_MAX &&
        g.exit_controls <= UINT32_MAX && bitmap <= UINT32_MAX &&
        (!legacy_pic_active || bitmap == (required | (debug_pf_armed ? 0x4000u : 0u)));
}

bool irq_snapshot(bool resume, bool log_fresh_gate, lei_snapshot &out, uint32_t &primary_out) noexcept {
    uint64_t rf = 0;
    uint32_t bl = 0, ac = 0, pr = 0;
    const syle_bsp_irq_snapshot_ops ops{
        .ctx = nullptr,
        .resume = resume,
        .log_fresh_gate = log_fresh_gate,
        .identity = [](void *) { return syle_vm_irq_identity(); },
        .rd = syle::vm::vmcs_read,
        .log_gate = [](void *, uint64_t flags, uint64_t block, uint64_t activity, uint64_t vector) {
            syle::diag::text("OVMF.IRQ fresh_gate flags="); syle::diag::hex(flags);
            syle::diag::text(" blocking="); syle::diag::hex(block);
            syle::diag::text(" activity="); syle::diag::hex(activity);
            syle::diag::text(" vectoring_raw="); syle::diag::hex(vector);
            syle::diag::text("\n");
        },
    };
    if (!bsp_irq_snapshot(ops, rf, bl, ac, pr))
        return false;
    out = {};
    out.rflags = rf;
    out.blocking = bl;
    out.activity = ac;
    primary_out = pr;
    return true;
}

bool cache_maintain(bool &attempted, bool armed_rip, bool (*cache_allowed_fn)(), bool (*maintain_fn)()) noexcept {
    if (attempted || !syle_vm_host_safe() || armed_rip || !cache_allowed_fn || !cache_allowed_fn() || !maintain_fn)
        return false;
    attempted = true; /* Irreversible operation may start; never retry. */
    syle::diag::text("OVMF.CACHE_KVM attempting_L1_WBINVD outer_KVM_owns_physical_effect\n");
    const bool maintained = maintain_fn();
    syle::diag::text("OVMF.CACHE_KVM maintenance_returned=");
    syle::diag::hex(maintained);
    syle::diag::text("\n");
    return maintained && syle_vm_host_safe();
}
}  // namespace syle::vm_runtime

extern "C" bool syle_bsp_dirty_admit(const struct syle_bsp_dirty_admit_ops *ops) {
    return ops && syle::vm_runtime::bsp_dirty_admit(*ops);
}
extern "C" bool syle_vcpu_debug_gate(uint32_t host_leaf1_edx, bool allow_guest_db, bool legacy_pic_active,
                                     bool debug_pf_armed, struct fcmd_gate *out) {
    return out && syle::vm_runtime::read_debug_gate(host_leaf1_edx, allow_guest_db, legacy_pic_active,
                                                    debug_pf_armed, *out);
}
extern "C" bool syle_vcpu_irq_snapshot(bool resume, bool log_fresh_gate, struct lei_snapshot *out,
                                       uint32_t *primary_out) {
    return out && primary_out && syle::vm_runtime::irq_snapshot(resume, log_fresh_gate, *out, *primary_out);
}
extern "C" bool syle_vcpu_cache_maintain(bool *attempted, bool armed_rip, bool (*cache_allowed_fn)(void),
                                         bool (*maintain_fn)(void)) {
    return attempted && syle::vm_runtime::cache_maintain(*attempted, armed_rip, cache_allowed_fn, maintain_fn);
}

namespace syle::vm_runtime {
bool bsp_mode_write(const cpu_control_state &current, fcm_register reg, uint64_t value,
                    cpu_control_state &out, const syle_bsp_mode_write_ops &ops) noexcept {
    if (!ops.read_gate || !ops.dispatch_write)
        return false;
    fcmd_gate gate{};
    cpu_control_state base = current;
    if (ops.extra_cr4_mask && reg == FCM_CR4 &&
        (value & ops.extra_cr4_mask & ~ops.allowed_extra_cr4))
        return false;
    uint64_t vmxe = 0;
    if (ops.nested_policy) {
        vmxe = (reg == FCM_CR4 ? value : base.cr4) & UINT64_C(0x2000);
        if (vmxe && !ops.nested_enabled)
            return false;
        if (!vmxe && ops.nested_vmcs_root_active)
            return false;
        base.cr4 &= ~UINT64_C(0x2000);
        if (reg == FCM_CR4)
            value &= ~UINT64_C(0x2000);
    }
    cpu_control_state next{};
    if (!ops.read_gate(ops.ctx, &gate) ||
        !ops.dispatch_write(&base, ops.ram_size, reg, value, &gate, &next))
        return false;
    if (ops.nested_policy)
        next.cr4 |= vmxe;
    out = next;
    return true;
}

bool bsp_cr8_access(uint64_t rip, uint64_t q, unsigned len, uint64_t flags,
                    uint64_t blocking, uint64_t pending_debug, uint32_t vector,
                    const syle_bsp_cr8_ops &ops) noexcept {
    if (!ops.memory || !ops.gpr || !ops.clock_sync || !ops.irq_identity || !ops.rd)
        return false;
    if (ops.direct_tpr_mode) {
        if (!ops.priority_tpr || !ops.fetch_mem || !ops.boot_cr_encoding ||
            !ops.reg_read || !ops.reg_write || !ops.irq_write)
            return false;
        if (!ops.direct_irq_active && !ops.select_firmware_apic)
            return false;
    } else {
        if (!ops.sample_log || !ops.firmware_cr8)
            return false;
    }
    fmm_memory m{};
    m.memory = ops.memory;
    fat_exit e{};
    e.rip = rip;
    e.reason = 28u;
    e.qualification = q;
    e.rflags = flags;
    e.blocking = blocking;
    e.pending_debug = pending_debug;
    e.vectoring = vector;
    uint64_t ar = 0, selector = 0, event = 0, primary = 0;
    const bool write = (q & 0x30u) == 0u;
    if (ops.diag_rip)
        ops.diag_rip(rip);
    if (!ops.irq_session_ready || !ops.clock_sync(ops.ctx) || !ops.irq_identity(ops.ctx) ||
        !ops.rd(0x4002u, &primary) || !(primary & (UINT64_C(1) << (write ? 19u : 20u))) ||
        (primary & (UINT64_C(1) << 21u)) ||
        !ops.rd(0x6800u, &m.cr0) || !ops.rd(0x6802u, &m.cr3) ||
        !ops.rd(0x6804u, &m.cr4) || !ops.rd(0x2806u, &m.efer) ||
        !ops.rd(0x6808u, &m.cs_base) || !ops.rd(0x4816u, &ar) ||
        !ops.rd(0x0802u, &selector) || !ops.rd(0x681au, &e.dr7) ||
        !ops.rd(0x4016u, &event) || ar > UINT32_MAX || selector > UINT16_MAX ||
        event > UINT32_MAX)
        return false;
    m.cs_ar = static_cast<uint32_t>(ar);
    m.cs_selector = static_cast<uint16_t>(selector);
    e.entry_event = static_cast<uint32_t>(event);
    if (ops.direct_tpr_mode) {
        bool ready = false;
        uint8_t bytes[15]{};
        uint64_t value = 0;
        const unsigned reg = static_cast<unsigned>((q >> 8u) & 15u);
        if ((!ops.direct_irq_active && !ops.select_firmware_apic(ops.ctx, &ready)) ||
            (selector & 3u) || event || vector || blocking || pending_debug ||
            e.dr7 != 0x400u || !(flags & 2u) || (flags & ~UINT64_C(0x250ed7)) ||
            !ops.boot_cr_encoding(q, len, bytes, ops.fetch_mem(&m, rip, bytes)) ||
            rip > UINT64_MAX - len)
            return false;
        if (write && (!ops.reg_read(ops.gpr, reg, &value) || value > 15u))
            return false;
        if ((flags & 0x10000u) && !ops.irq_write(ops.ctx, 0x6820u, flags & ~UINT64_C(0x10000)))
            return false;
        if (!ops.irq_write(ops.ctx, 0x681eu, rip + len))
            return false;
        if (write) {
            const uint8_t next_tpr = static_cast<uint8_t>(value << 4u);
            if (ops.on_priority)
                ops.on_priority(ops.ctx, "cr8_write", *ops.priority_tpr, next_tpr, rip);
            *ops.priority_tpr = next_tpr;
            return true;
        }
        return ops.reg_write(ops.gpr, reg, *ops.priority_tpr >> 4u);
    }
    syle_bsp_cr8_log_state before{};
    ops.sample_log(ops.ctx, &before);
    syle::diag::text("OVMF.IRQ CR8_live value64="); syle::diag::hex(ops.gpr[0]);
    syle::diag::text(" reserved="); syle::diag::hex(before.reserved);
    syle::diag::text(" attempt="); syle::diag::hex(before.active_attempt);
    syle::diag::text(" phase="); syle::diag::hex(before.phase);
    syle::diag::text(" last="); syle::diag::hex(before.last);
    syle::diag::text(" deadline="); syle::diag::hex(before.deadline_bus);
    syle::diag::text(" period="); syle::diag::hex(before.period_bus);
    syle::diag::text(" fixed_live_timer_LVT20020_unmasked_no_reconfiguration\n");
    syle::diag::text("OVMF.IRQ CR8_access write="); syle::diag::hex(write);
    syle::diag::text(" primary="); syle::diag::hex(primary);
    syle::diag::text(" flags="); syle::diag::hex(flags);
    syle::diag::text(" tpr="); syle::diag::hex(before.tpr);
    syle::diag::text(" ISR="); syle::diag::hex(before.in_service);
    syle::diag::text(" pending="); syle::diag::hex(before.pending);
    syle::diag::text("\n");
    const int result = ops.firmware_cr8(ops.ctx, write, &m, &e, len);
    syle_bsp_cr8_log_state after{};
    ops.sample_log(ops.ctx, &after);
    syle::diag::text("OVMF.IRQ CR8_access result="); syle::diag::hex(static_cast<uint64_t>(static_cast<int64_t>(result)));
    syle::diag::text(" rax="); syle::diag::hex(ops.gpr[0]);
    syle::diag::text(" tpr="); syle::diag::hex(after.tpr);
    syle::diag::text(" ISR="); syle::diag::hex(after.in_service);
    syle::diag::text(" pending="); syle::diag::hex(after.pending);
    syle::diag::text(" terminal="); syle::diag::hex(after.terminal);
    syle::diag::text("\n");
    return result == 0;
}
}  // namespace syle::vm_runtime

extern "C" bool syle_bsp_mode_write(const struct cpu_control_state *current, enum fcm_register reg,
                                    uint64_t value, struct cpu_control_state *out,
                                    const struct syle_bsp_mode_write_ops *ops) {
    return current && out && ops && syle::vm_runtime::bsp_mode_write(*current, reg, value, *out, *ops);
}

extern "C" bool syle_bsp_cr8_access(uint64_t rip, uint64_t q, unsigned len, uint64_t flags,
                                    uint64_t blocking, uint64_t pending_debug, uint32_t vector,
                                    const struct syle_bsp_cr8_ops *ops) {
    return ops && syle::vm_runtime::bsp_cr8_access(rip, q, len, flags, blocking, pending_debug, vector, *ops);
}

namespace syle::vm_runtime {
bool bsp_round_prepare_nested(bool &idle, const syle_bsp_round_nested_ops &ops) noexcept {
    idle = false;
    if (!ops.clock_sync)
        return false;
    if (ops.poll_guest_devices) {
        if (!ops.disk_tick)
            return false;
        if (ops.legacy_pic_active && !ops.managed_input)
            return false;
        if (ops.interrupts_active) {
            if (!ops.poll_ps2 || !ops.poll_bus_lines)
                return false;
            if (ops.nested_halted) {
                if (!ops.nmi_pending || !ops.poll_pmu || !ops.poll_lapic)
                    return false;
                if (ops.nested_halt_if && !ops.select_apic)
                    return false;
            }
        }
    }
    if (!ops.clock_sync(ops.ctx))
        return false;
    if (ops.poll_guest_devices) {
        if (!ops.disk_tick(ops.ctx) ||
            (ops.legacy_pic_active && !ops.managed_input(ops.ctx)))
            return false;
        if (ops.interrupts_active) {
            if (!ops.poll_ps2(ops.ctx) || !ops.poll_bus_lines(ops.ctx))
                return false;
            if (ops.nested_halted) {
                uint64_t now = 0;
                uint8_t v = 0;
                ops.poll_pmu(ops.ctx);
                if (!ops.poll_lapic(ops.ctx, &now))
                    return false;
                if (!*ops.nmi_pending &&
                    (!ops.nested_halt_if || !ops.select_apic(ops.ctx, &v))) {
                    if (ops.on_wait_irq)
                        ops.on_wait_irq(ops.ctx);
                    idle = true;
                    return true;
                }
            }
        }
    }
    return true;
}
}  // namespace syle::vm_runtime

extern "C" bool syle_bsp_round_prepare_nested(bool *idle,
                                              const struct syle_bsp_round_nested_ops *ops) {
    if (idle)
        *idle = false;
    return idle && ops && syle::vm_runtime::bsp_round_prepare_nested(*idle, *ops);
}

namespace syle::vm_runtime {
bool bsp_round_dispatch_primary(uint64_t reason, const syle_bsp_round_dispatch_ops &ops) noexcept {
    if (!ops.out_reason || !ops.clock_sync || !ops.rd || !ops.dispatch_bsp || !ops.report_reject)
        return false;
    if (!ops.trace_quiet && !ops.report_exit)
        return false;
    *ops.out_reason = reason;
    if (!ops.clock_sync(ops.ctx))
        return false;
    uint64_t rip = 0, q = 0;
    if (reason != 1u && reason != 7u && reason != 37u && reason != 43u) {
        (void)ops.rd(0x681eu, &rip);
        (void)ops.rd(0x6400u, &q);
        if (!ops.trace_quiet)
            ops.report_exit(ops.ctx, reason, rip, q);
    }
    if (reason > UINT16_MAX || !ops.dispatch_bsp(ops.ctx, reason)) {
        ops.report_reject(ops.ctx, reason, rip, q);
        return false;
    }
    return true;
}
}  // namespace syle::vm_runtime

extern "C" bool syle_bsp_round_dispatch_primary(uint64_t reason,
                                                const struct syle_bsp_round_dispatch_ops *ops) {
    return ops && syle::vm_runtime::bsp_round_dispatch_primary(reason, *ops);
}

#ifdef SYLE_UEFI_BSP_PROVIDER
extern "C" bool syle_bsp_native_instructions(firmware_vm *vm, const firmware_exit_frame *frame) {
    return vm && frame && syle::vm_runtime::dispatch_bsp(vm->bsp, *frame, syle::vm_runtime::native_bsp(*vm));
}
extern "C" bool syle_bsp_native_tsc(firmware_vm *vm, uint64_t reason, const firmware_exit_frame *frame) {
    return vm && frame && syle::vm_runtime::tsc_exit(vm->bsp, reason, *frame, syle::vm_runtime::native_bsp(*vm));
}
#endif
