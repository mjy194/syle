#include "bsp_exits.hpp"
#include "exception_handler.hpp"
#include "firmware_observe.h"
#include "../support/diag.hpp"

#include "ap_runtime.h"
#include "vcpu/instructions.h"
#include "vcpu/ext/pmu.h"
#include "../hv/nested_ops.h"

extern "C" {
#include "../../hv/arch/x86/code_segment.h"
#include "../../hv/core/firmware_vcpu.h"
#include "../../hv/firmware_boot_cpu.h"
#include "../../hv/firmware_cpu_mode_de.h"
#include "../../hv/firmware_memory.h"
#include "../../hv/firmware_tsc_read.h"
#include "../../hv/mach_profile.h"
}

namespace syle::vm_runtime {
    namespace {
        struct cpuid_call {
            firmware_vcpu_execution &cpu;
            const firmware_exit_frame &frame;
            const syle_bsp_exit_ops &ops;
        };

        bool inject_gp(firmware_vcpu_execution &cpu, uint64_t flags, const syle_bsp_exit_ops &o) {
            if (!o.inject_gp || !o.read || !o.write)
                return false;
            return exception_inject_gp(cpu.gp, cpu.legacy_pic.runtime.inflight, cpu.irq_window.armed,
                                       cpu.legacy_pic.window, flags, const_cast<syle_bsp_exit_ops *>(&o),
                [](void *raw, uint32_t field, uint64_t *out) {
                    return static_cast<const syle_bsp_exit_ops *>(raw)->read(field, out);
                },
                [](void *raw, uint32_t field, uint64_t value) {
                    return static_cast<const syle_bsp_exit_ops *>(raw)->write(field, value);
                });
        }

        bool cpuid_query(void *ctx, uint32_t leaf, uint32_t sub, cpu_cpuid_result *out) {
            auto &c = *static_cast<cpuid_call *>(ctx);
            const auto &profile = *syle_mach_active_profile();
            fcp_result r{};
            if (!c.ops.query_cpuid || !c.ops.query_cpuid(leaf, sub, &r))
                return false;
            if (profile.guest_smp && (!c.ops.trace_cpuid || !c.ops.trace_cpuid(leaf, sub, &r)))
                syle_ap_cpu_identity(leaf, sub, 0, c.ops.cpu_count, profile.runtime_smp || profile.win_guest_policy,
                                     &r);
            if (c.ops.nested && leaf == 1)
                r.c |= 1u << 5;
            if (profile.win_guest_policy) {
                if (c.ops.identity)
                    win_report_cpu_identity(c.ops.identity, leaf, &r);
                win_xstate_cpuid(leaf, sub, c.cpu.native.extra_cr4, c.cpu.mode.cr4, &r);
                if (leaf == 10 && c.cpu.native.pmu_available)
                    r = {GPM_CPUID_EAX, GPM_CPUID_EBX, 0, 0};
            }
            *out = {r.a, r.b, r.c, r.d};
            c.ops.trace_text("OVMF.CLOCK_APIC CPUID minimal startup profile\n");
            return true;
        }

        bool cpuid_write(void *ctx, uint32_t field, uint64_t value) {
            auto &c = *static_cast<cpuid_call *>(ctx);
            if (field == 0x681e && syle_mach_active_profile()->win_guest_policy)
                value = x86_flat_user_next_ip(c.frame.cs, c.frame.user_ar, value);
            return c.ops.write(field, value) || c.ops.commit_failed();
        }

        bool cpuid_exit(firmware_vcpu_execution &cpu, const firmware_exit_frame &f, const syle_bsp_exit_ops &o) {
            if (f.len != 2 || f.rip > UINT64_MAX - f.len || !o.commit_failed)
                return false;
            cpuid_call c{cpu, f, o};
            const cpu_instruction insn{cpu.native.gpr, f.rip, f.len, f.q, 10, cpu.mode.cr4};
            const cpu_instruction_io io{&c, nullptr, cpuid_write, nullptr};
            if (!cpu_instruction_cpuid(&insn, &io, cpuid_query))
                return false;
            if (syle_mach_active_profile()->win_guest_policy && (f.cs & 3) == 3)
                syle::diag::on_exit(SYLE_DIAG_FIRST_CPUID, f.rip);
            return true;
        }

        bool dr_exit(firmware_vcpu_execution &cpu, const firmware_exit_frame &f, const syle_bsp_exit_ops &o) {
            if (f.len > 15 || !o.fetch || !o.clock_sync || !o.irq_identity || !o.debug_gate ||
                !o.irq_write)
                return false;
            uint8_t bytes[15];
            const size_t n = o.fetch(f.rip, bytes);
            fcmd_gate gate;
            uint64_t event, regs[16];
            if (!o.clock_sync() || !o.irq_identity() || !syle::diag::ok() || !o.debug_gate(&gate) ||
                !cpu.debug_read.ready || cpu.debug_read.failed || f.blocking || f.pending_debug ||
                static_cast<uint32_t>(f.vector) || !o.read(0x4016, &event) || event)
                return false;
            constexpr unsigned map[]{0, 2, 3, 1, 0, 6, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14};
            for (unsigned i = 0; i < 16; ++i) {
                if (i == 4) {
                    if (!o.read(0x681c, &regs[i]))
                        return false;
                } else
                    regs[i] = cpu.native.gpr[map[i]];
            }
            const bool virtual_dr6 = syle_mach_active_profile()->win_guest_policy;
            if (virtual_dr6)
                cpu.debug.single_step = (cpu.native.guest_dr6 & (1u << 14)) != 0;
            if (!fbd_apply(&cpu.debug, regs, f.rip, f.flags, f.q, static_cast<unsigned>(f.len), bytes, n, nullptr,
                           o.irq_write)) {
                if (cpu.debug.failed)
                    cpu.debug_read.failed = true;
                return false;
            }
            if (virtual_dr6) {
                if (syle_mach_active_profile()->win_guest_policy && (f.q & 0x17) == 0x16 && cpu.debug.single_step)
                    syle::diag::on_exit(SYLE_DIAG_FIRST_STEP, f.rip);
                if ((f.q & 0x17) == 6)
                    cpu.native.guest_dr6 = UINT64_C(0xffff0ff0) | (uint64_t{cpu.debug.single_step} << 14);
            }
            for (unsigned i = 0; i < 16; ++i)
                if (i != 4)
                    cpu.native.gpr[map[i]] = regs[i];
            return true;
        }

        bool write_vmcs(void *raw, uint32_t field, uint64_t value) {
            return static_cast<const syle_bsp_exit_ops *>(raw)->write(field, value);
        }

        bool halt_exit(firmware_vcpu_execution &cpu, const firmware_exit_frame &f, const syle_bsp_exit_ops &o) {
            if (!o.halt_io)
                return false;
            if (syle_mach_active_profile()->runtime_smp && o.handoff && cpu.legacy_pic.active && !(f.flags & 0x200)) {
                if (!o.bsp_halted || f.len != 1 || f.blocking || f.pending_debug || !o.write(0x681e, f.rip + f.len))
                    return false;
                *o.bsp_halted = true;
                return true;
            }
            if (!o.memory || !cpu.irq_session.ready || !o.irq_identity || !o.irq_identity() ||
                !syle::diag::ok())
                return false;
            const auto &owner = cpu.irq_session.owner;
            const bool ok = syle_halt_dispatch(&cpu.halt, o.memory, o.halt_io, cpu.firmware_apic.reference,
                                               owner.pending, owner.in_service, owner.deadline_bus);
            if (ok && o.observe_halt)
                o.observe_halt(f.rip, f.flags);
            return ok;
        }

        bool pause_exit(firmware_vcpu_execution &cpu, const firmware_exit_frame &f, const syle_bsp_exit_ops &o) {
            if (!o.pause_read || !o.memory || !o.trace_hex || !o.commit_failed)
                return false;
            const auto &profile = *syle_mach_active_profile();
            if (profile.guest_smp && !cpu.irq_session.ready) {
                if (!o.quiescent_gate || !o.quiescent_gate())
                    return false;
            } else if (!cpu.irq_session.ready || !o.irq_identity || !o.irq_identity())
                return false;
            if (!syle::diag::ok())
                return false;
            fpa_trace trace{};
            const auto result = fpa_handle(&cpu.pause, o.memory, true, const_cast<syle_bsp_exit_ops *>(&o),
                                           o.pause_read, write_vmcs, &trace);
            if (!o.trace_quiet || result != FAT_COMMITTED) {
                o.trace_text("OVMF.PAUSE result=");
                o.trace_hex(static_cast<uint64_t>(static_cast<int64_t>(result)));
                o.trace_text(" rip=");
                o.trace_hex(trace.rip);
                o.trace_text(" length=");
                o.trace_hex(trace.length);
                o.trace_text(" flags=");
                o.trace_hex(trace.flags);
                o.trace_text(" primary=");
                o.trace_hex(trace.primary);
                o.trace_text(" secondary=");
                o.trace_hex(trace.secondary);
                o.trace_text(" available=");
                o.trace_hex(trace.available);
                o.trace_text(" byte0=");
                o.trace_hex(trace.bytes[0]);
                o.trace_text(" byte1=");
                o.trace_hex(trace.bytes[1]);
                o.trace_text(" completed=");
                o.trace_hex(cpu.pause.completed);
                o.trace_text(" terminal=");
                o.trace_hex(cpu.pause.failed);
                o.trace_text(" same_instruction_and_clock_semantics\n");
            }
            if (result == FAT_FATAL)
                o.commit_failed();
            if (result == FAT_COMMITTED && profile.win_guest_policy && (f.cs & 3) == 3)
                syle::diag::on_exit(SYLE_DIAG_FIRST_PAUSE, f.rip);
            return result == FAT_COMMITTED;
        }
    }  // namespace

    bool bsp_exit(firmware_vcpu_execution &cpu, const firmware_exit_frame &f, const syle_bsp_exit_ops &o) noexcept {
        if (!o.read || !o.write || !o.trace_text)
            return false;
        if (f.reason == 0) {
            cpu.debug_read.failed = true;
            o.trace_text("OVMF.IRQ exception_exit_no_debug_state_resume\n");
            return false;
        }
        if (f.reason == 12)
            return halt_exit(cpu, f, o);
        if (f.reason == 40)
            return pause_exit(cpu, f, o);
        if (f.reason == 29)
            return dr_exit(cpu, f, o);
        if (!syle_bsp_instruction_state(f.reason, &f)) {
            o.trace_text("OVMF.CLOCK_APIC reject=instruction_state\n");
            return false;
        }
        switch (f.reason) {
            case 10:
                return cpuid_exit(cpu, f, o);
            case 14:
                return o.invlpg && o.irq_identity && o.irq_identity() &&
                       o.invlpg(cpu.native.gpr, f.rip, f.q, static_cast<unsigned>(f.len), o.scaled_tsc);
            case 16:
                return bsp_tsc_exit(cpu, 16, f, o);
            case 55: {
                if (!syle_mach_active_profile()->win_guest_policy || f.len != 3 || !(cpu.mode.cr4 & FCM_OSXSAVE))
                    return false;
                const auto value = (uint64_t{static_cast<uint32_t>(cpu.native.gpr[3])} << 32) |
                                   static_cast<uint32_t>(cpu.native.gpr[0]);
                if (!fcm_xcr0_write(&cpu.native.guest_xcr0, cpu.native.gpr[2], value))
                    return inject_gp(cpu, f.flags, o);
                return o.write(0x681e, f.rip + f.len);
            }
            case 15: {
                if (!syle_mach_active_profile()->win_guest_policy)
                    return false;
                const auto result =
                    gpm_retire_rdpmc(&cpu.native.pmu, cpu.native.pmu_available, cpu.native.gpr, f.cs & 3, cpu.mode.cr4,
                                     f.rip, f.len, f.flags, false, const_cast<syle_bsp_exit_ops *>(&o), write_vmcs);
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
}  // namespace syle::vm_runtime

extern "C" bool syle_bsp_exit(firmware_vcpu_execution *cpu, const firmware_exit_frame *f, const syle_bsp_exit_ops *o) {
    return cpu && f && o && syle::vm_runtime::bsp_exit(*cpu, *f, *o);
}

extern "C" bool syle_bsp_tsc_exit(firmware_vcpu_execution *cpu, uint64_t reason, const firmware_exit_frame *f,
                                  const syle_bsp_exit_ops *o) {
    return cpu && f && o && syle::vm_runtime::bsp_tsc_exit(*cpu, reason, *f, *o);
}

bool syle::vm_runtime::bsp_tsc_exit(firmware_vcpu_execution &cpu, uint64_t reason, const firmware_exit_frame &f,
                                    const syle_bsp_exit_ops &o) noexcept {
    if (!o.memory || !o.tsc || !o.read || !o.write || !o.trace_text || !o.trace_hex || !o.clock_sync ||
        !o.irq_identity || !o.tsc_ready || !o.commit_failed)
        return false;

    const uint64_t rip = f.rip, len = f.len, q = f.q, vector = f.vector;
    const uint64_t flags = f.flags, blocking = f.blocking, pending_debug = f.pending_debug;
    if (!o.clock_sync() || !o.irq_identity() || !o.tsc_ready())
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
    if (!o.read(0x6800, &m.cr0) || !o.read(0x6802, &m.cr3) || !o.read(0x6804, &m.cr4) || !o.read(0x2806, &m.efer) ||
        !o.read(0x6808, &m.cs_base) || !o.read(0x4816, &ar) || !o.read(0x0802, &selector) || !o.read(0x681a, &e.dr7) ||
        !o.read(0x4016, &event) || event > UINT32_MAX || !o.read(0x4002, &primary) ||
        (reason == 16 && !(primary & (1u << 12))))
        return false;
    m.cs_ar = (uint32_t)ar;
    m.cs_selector = (uint16_t)selector;
    e.entry_event = (uint32_t)event;
    o.trace_text("OVMF.CLOCK_APIC ept_snapshot_ready cr0=");
    o.trace_hex(m.cr0);
    o.trace_text(" cr3=");
    o.trace_hex(m.cr3);
    o.trace_text(" cr4=");
    o.trace_hex(m.cr4);
    o.trace_text(" cs_ar=");
    o.trace_hex(ar);
    o.trace_text(" ept_caps=");
    o.trace_hex(o.ept_caps);
    o.trace_text("\n");
    uint8_t bytes[15];
    size_t available = fmm_fetch(&m, rip, bytes);
    o.trace_text("OVMF.TSC actual_bytes available=");
    o.trace_hex(available);
    for (size_t i = 0; i < available; i++) {
        o.trace_text(" byte=");
        o.trace_hex(bytes[i]);
    }
    o.trace_text(" len=");
    o.trace_hex(len);
    o.trace_text(" primary=");
    o.trace_hex(primary);
    o.trace_text(" cr4=");
    o.trace_hex(m.cr4);
    o.trace_text(" cs=");
    o.trace_hex(selector);
    o.trace_text(" flags=");
    o.trace_hex(flags);
    o.trace_text(" reference=");
    o.trace_hex(cpu.firmware_apic.reference);
    o.trace_text(" origin=");
    o.trace_hex(o.tsc->origin);
    o.trace_text(" last=");
    o.trace_hex(o.tsc->last);
    o.trace_text(" epoch=");
    o.trace_hex(o.tsc->epoch);
    o.trace_text(" cpu=");
    o.trace_hex(o.tsc->cpu);
    o.trace_text("\n");
    if (!syle::diag::ok())
        return false;
    struct ftsc_sample sample = {.domain = o.domain,
                                 .epoch = cpu.firmware_apic.epoch,
                                 .reference = cpu.firmware_apic.reference,
                                 .cpu = o.clock_cpu,
                                 .source_admitted = o.tsc_ready()};
    enum fat_result result = ftsc_read(o.tsc, &sample, cpu.native.gpr, &m, &e, (unsigned)len, true,
                                       const_cast<syle_bsp_exit_ops *>(&o), write_vmcs);
    o.trace_text("OVMF.TSC result=");
    o.trace_hex((uint64_t)(int64_t)result);
    o.trace_text(" eax=");
    o.trace_hex(cpu.native.gpr[0]);
    o.trace_text(" edx=");
    o.trace_hex(cpu.native.gpr[3]);
    o.trace_text(" terminal=");
    o.trace_hex(o.tsc->failed);
    o.trace_text("\n");
    if (result == FAT_FATAL)
        o.commit_failed();
    return result == FAT_COMMITTED;
}
