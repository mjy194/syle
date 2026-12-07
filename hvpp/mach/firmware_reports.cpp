#include "firmware_reports.h"
#include "../support/diag.hpp"
#include "../vm/l1_latency_monitor.h"
extern "C" {
#include "../../hv/firmware_memory.h"
#include "../../include/syle/host_log.h"
}

namespace syle::mach_report {

void report_disk_queue_failure(firmware_memory *mem, uint32_t pfn, uint16_t bar,
                               bool disk_failed, uint64_t failure_line, bool adapter_active,
                               uint64_t last_index, bool vmcs_selected,
                               bool (*rd)(uint32_t, uint64_t *)) noexcept {
    uint64_t qualification = 0;
    if (!mem || !pfn) return;
    if (!disk_failed && (!vmcs_selected || !rd || !rd(0x6400u, &qualification) ||
        qualification != ((static_cast<uint64_t>(bar) + 16u) << 16 | 1u)))
        return;
    const uint64_t base = static_cast<uint64_t>(pfn) << 12;
    uint16_t avail = 0, used = 0, head = 0;
    log_text("FMG.DISK_NOTIFY device_failed="); log_hex(disk_failed);
    log_text(" backend_failure_line="); log_hex(failure_line);
    log_text(" adapter_active="); log_hex(adapter_active);
    log_text(" last_index="); log_hex(last_index);
    if (!fwm_read_ram(mem, base + 2050u, &avail, 2u) || !fwm_read_ram(mem, base + 4098u, &used, 2u))
        return;
    log_text(" avail="); log_hex(avail); log_text(" used="); log_hex(used); log_text("\n");
    if (avail == used || !fwm_read_ram(mem, base + 2052u + 2u * (used % 128u), &head, 2u))
        return;
    bool seen[128]{};
    for (unsigned i = 0; head < 128u && !seen[head]; ++i) {
        struct { uint64_t addr; uint32_t length; uint16_t flags, next; } desc{};
        if (!fwm_read_ram(mem, base + 16u * head, &desc, sizeof(desc))) return;
        seen[head] = true;
        log_text(" desc="); log_hex(head); log_text(" addr="); log_hex(desc.addr);
        log_text(" length="); log_hex(desc.length); log_text(" flags="); log_hex(desc.flags);
        if (!i && desc.length == 16u && !(desc.flags & 2u)) {
            struct { uint32_t kind, reserved; uint64_t sector; } header{};
            if (fwm_read_ram(mem, desc.addr, &header, sizeof(header))) {
                log_text(" kind="); log_hex(header.kind); log_text(" sector="); log_hex(header.sector);
            }
        }
        log_text("\n");
        if (!(desc.flags & 1u)) return;
        head = desc.next;
    }
}

void report_l1_latency(const l1_latency *samples, unsigned cpu_count) noexcept {
    if (!samples) return;
    for (unsigned id = 0; id < cpu_count; ++id) {
        const l1_latency &t = samples[id];
        if (!t.end) continue;
        log_text("L1.LAT cpu="); log_hex(id); log_text(" span="); log_hex(t.end - t.begin);
        log_text(" ready_wait="); log_hex(t.wait); log_text(" ready_max="); log_hex(t.wait_max);
        log_text(" slots="); log_hex(t.slots); log_text(" pauses="); log_hex(t.pauses);
        log_text(" poll_max="); log_hex(t.poll_delay_max); log_text(" inject_max="); log_hex(t.inject_delay_max);
        log_text(" irqs="); log_hex(t.irqs); log_text(" irq_tail="); log_hex(t.last_irq ? t.end - t.last_irq : 0);
        log_text(" periodic="); log_hex(t.timer_periodic); log_text(" oneshot="); log_hex(t.timer_oneshot);
        log_text(" blocked_age="); log_hex(t.blocked_age); log_text(" blocked_gate="); log_hex(t.blocked_gate);
        log_text(" blocked_rip="); log_hex(t.blocked_rip); log_text(" blocked_exit="); log_hex(t.blocked_exit);
        log_text(" blocked_mmio="); log_hex(t.blocked_operand);
        log_text("\n");
    }
}

void report_nested_irq0(uint64_t samples, uint64_t elapsed, uint64_t over_period, uint64_t ops_total) noexcept {
    log_text("NESTED.irq0 samples="); log_hex(samples);
    log_text(" ticks_100ns="); log_hex(elapsed);
    log_text(" at_least_4ms="); log_hex(over_period);
    log_text(" l1_vmx_ops="); log_hex(ops_total); log_text("\n");
}

void report_nested_failure_cpu(const syle_nested_failure_view &v) noexcept {
    log_text("NESTED.l1_cpu="); log_hex(v.cpu);
    log_text("NESTED.walk="); log_hex(v.walk_status); log_text(" fill="); log_hex(v.fill_status);
    log_text(" attempt="); log_hex(v.attempt); log_text(" vectoring="); log_hex(v.vectoring);
    log_text(" exit_rip="); log_hex(v.exit_rip);
    log_text("NESTED.stage="); log_hex(v.stage); log_text(" field="); log_hex(v.field);
    log_text(" en="); log_hex(v.en); log_text(" sec="); log_hex(v.sec);
    log_text(" event="); log_hex(v.event); log_text(" rip="); log_hex(v.rip); log_text(" link="); log_hex(v.link);
    log_text("NESTED.entry eptp12="); log_hex(v.eptp12);
    log_text(" entry_loads="); log_hex(v.entry_count); log_text(" exit_loads="); log_hex(v.exit_count);
    log_text(" exit_stores="); log_hex(v.store_count); log_text(" cr0="); log_hex(v.guest_cr0);
    log_text(" cr3="); log_hex(v.guest_cr3); log_text(" cr4="); log_hex(v.guest_cr4);
    log_text(" entered="); log_hex(v.entered); log_text(" exit02="); log_hex(v.reason);
    log_text(" qualification="); log_hex(v.qualification); log_text(" l2_gpa="); log_hex(v.gpa);
    log_text(" instruction_error="); log_hex(v.vm_instruction_error); log_text("\n");
}

void report_ap_failure_tail(const char *step, unsigned cpu, bool current_exit, uint64_t reason,
                            uint64_t rip, uint64_t qual, const uint64_t gpr[15]) noexcept {
    if (!step || !gpr) return;
    log_text("FMG.AP_FAILURE_TAIL step="); log_text(step);
    log_text(" cpu="); log_hex(cpu);
    log_text(" current_exit="); log_hex(current_exit);
    log_text(" reason="); log_hex(reason);
    log_text(" rip="); log_hex(rip);
    log_text(" qual="); log_hex(qual);
    log_text(" rax="); log_hex(gpr[0]);
    log_text(" rcx="); log_hex(gpr[2]);
    log_text(" rdx="); log_hex(gpr[3]); log_text("\n");
}

void report_step_failure_core(uint64_t generation, unsigned line, uint64_t exits, uint64_t reason,
                              const uint64_t gpr[15], bool vmcs_selected, bool show_rsi,
                              bool extended_vmcs, uint64_t guest_cr4,
                              bool (*rd)(uint32_t, uint64_t *),
                              size_t (*fetch)(uint64_t, uint8_t[15]),
                              bool (*reg_rd)(uint64_t *, unsigned, uint64_t *)) noexcept {
    log_text("FMG.STEP_FAILED generation="); log_hex(generation); log_text(" line="); log_hex(line);
    log_text(" exits="); log_hex(exits); log_text(" reason="); log_hex(reason);
    if (gpr && (reason == 31u || reason == 32u)) {
        log_text(" guest_msr="); log_hex(static_cast<uint32_t>(gpr[2]));
        if (reason == 32u) {
            log_text(" guest_value=");
            log_hex((static_cast<uint64_t>(static_cast<uint32_t>(gpr[3])) << 32) | static_cast<uint32_t>(gpr[0]));
        }
    }
    if (vmcs_selected && rd) {
        uint64_t v = 0;
        rd(0x681eu, &v); log_text(" rip="); log_hex(v);
        rd(0x6400u, &v); log_text(" qual="); log_hex(v);
        if (reason == 48u && rd(0x2400u, &v)) {
            log_text(" gpa="); log_hex(v);
            if (show_rsi && gpr) { log_text(" rsi="); log_hex(gpr[4]); }
        }
        if (extended_vmcs) {
            uint64_t rip = 0, qual = 0, value = 0;
            if (fetch && rd(0x681eu, &rip)) {
                uint8_t bytes[15]{};
                const size_t count = fetch(rip, bytes);
                log_text(" instruction_bytes="); log_hex(count);
                for (size_t i = 0; i < count && i < 6u; ++i) {
                    log_text(" byte="); log_hex(bytes[i]);
                }
            }
            if (reason == 28u && gpr && reg_rd && rd(0x6400u, &qual) &&
                reg_rd(const_cast<uint64_t *>(gpr), static_cast<unsigned>((qual >> 8) & 15u), &value)) {
                log_text(" cr_operand="); log_hex(value);
                if ((qual & 15u) == 4u) {
                    log_text(" guest_cr4="); log_hex(guest_cr4);
                    if (rd(0x6002u, &value)) { log_text(" cr4_mask="); log_hex(value); }
                    if (rd(0x6006u, &value)) { log_text(" cr4_shadow="); log_hex(value); }
                }
            }
            if (reason == 0u && rd(0x4404u, &value)) { log_text(" interruption="); log_hex(value); }
            if (rd(0x6800u, &value)) { log_text(" cr0="); log_hex(value); }
            if (rd(0x6804u, &value)) { log_text(" cr4="); log_hex(value); }
            if (rd(0x6820u, &value)) { log_text(" rflags="); log_hex(value); }
        }
    }
    log_text("\n");
}

void report_release_summary(const syle_release_summary &s) noexcept {
    if (s.has_win_profile) {
        log_text("FMG.WINDOWS_PROFILE hpet_exits="); log_hex(s.hpet_exits);
        log_text(" hpet_100ns="); log_hex(s.hpet_ticks);
        log_text(" pause_exits="); log_hex(s.pause_exits);
        log_text(" pause_100ns="); log_hex(s.pause_ticks); log_text("\n");
    }
    log_text("FMG.RELEASE generation="); log_hex(s.generation);
    log_text(" pages_baseline="); log_hex(s.baseline_pages);
    log_text(" pages_after="); log_hex(s.after_pages);
    log_text(" vmx_active="); log_hex(s.vmx_active);
    log_text(" vmxon="); log_hex(s.vmxon_page);
    log_text(" vmcs="); log_hex(s.vmcs_page);
    log_text(" ept_released="); log_hex(s.ept_released);
    log_text(" adapter_revoked="); log_hex(s.adapter_revoked);
    log_text(" reads="); log_hex(s.disk_reads);
    log_text(" writes="); log_hex(s.disk_writes);
    log_text(" flushes="); log_hex(s.disk_flushes);
    log_text(" irq5="); log_hex(s.irq5_receipts);
    log_text(" rx_sent="); log_hex(s.rx_sent);
    log_text(" rx_delivered="); log_hex(s.rx_delivered);
    log_text(" tx_produced="); log_hex(s.tx_produced);
    log_text(" tx_received="); log_hex(s.tx_received);
    const syle_diag_receipt trace = syle::diag::receipt();
    log_text(" trace_failed="); log_hex(trace.failed);
    log_text(" trace_dropped="); log_hex(trace.dropped);
    log_text(" trace_encoded="); log_hex(trace.encoded);
    log_text(" trace_summary_only1\n");
}

void report_round_primary_exit(uint64_t reason, uint64_t rip, uint64_t qual, uint64_t cr0,
                               uint64_t cr4, uint64_t efer, uint64_t rax, uint64_t rcx,
                               bool (*rd)(uint32_t, uint64_t *)) noexcept {
    log_text("OVMF.CLOCK_APIC exit reason="); log_hex(reason);
    log_text(" rip="); log_hex(rip); log_text(" qual="); log_hex(qual);
    log_text(" cr0="); log_hex(cr0); log_text(" cr4="); log_hex(cr4);
    log_text(" efer="); log_hex(efer); log_text(" rax="); log_hex(rax);
    log_text(" rcx="); log_hex(rcx);
    if (reason == 48u && rd) {
        uint64_t gpa = 0;
        rd(0x2400u, &gpa);
        log_text(" gpa="); log_hex(gpa);
    }
    log_text("\n");
}

void report_round_dispatch_reject(uint64_t reason, uint64_t rip, uint64_t qual,
                                  const uint64_t gpr[15], void (*diag_insn)(uint64_t)) noexcept {
    syle::diag::quiet(false);
    if (diag_insn) diag_insn(rip);
    if (gpr) {
        log_text("OVMF.DISK rejected_rax="); log_hex(gpr[0]);
        log_text(" rcx="); log_hex(gpr[2]); log_text(" rdx="); log_hex(gpr[3]); log_text("\n");
    }
    log_text("OVMF.PM_DELAY dispatch_rejected reason="); log_hex(reason);
    log_text(" rip="); log_hex(rip); log_text(" qual="); log_hex(qual); log_text("\n");
}

void report_e1_trace(const syle_e1_report_view &v) noexcept {
    if (!v.boundary) return;
    log_text("PERF.E1 boundary="); log_text(v.boundary);
    log_text(" sequence="); log_hex(v.sequence);
    log_text(" entry_tpr="); log_hex(v.entry_tpr);
    log_text(" interrupted_ip="); log_hex(v.interrupted_ip);
    log_text(" handler_ip="); log_hex(v.handler_ip);
    log_text(" iret_ip="); log_hex(v.iret_ip);
    log_text(" interrupted_sp="); log_hex(v.interrupted_sp);
    log_text(" ip="); log_hex(v.ip); log_text(" sp="); log_hex(v.sp);
    log_text(" tpr="); log_hex(v.tpr);
    log_text(" steps="); log_hex(v.steps);
    log_text(" lost="); log_hex(v.lost); log_text("\n");
    if (v.boundary[0] == 'h' && v.last_calls) {
        const unsigned first = v.calls > 16u ? v.calls - 16u : 0u;
        for (unsigned i = first; i < v.calls; ++i) {
            log_text("PERF.E1_CALL ip="); log_hex(v.last_calls[i % 16u].ip);
            log_text(" target="); log_hex(v.last_calls[i % 16u].target); log_text("\n");
        }
    }
    if (v.writes) {
        for (unsigned i = 0; i < v.count; ++i) {
            log_text("PERF.E1_CR8 rip="); log_hex(v.writes[i].ip);
            log_text(" value="); log_hex(v.writes[i].value);
            log_text(" before="); log_hex(v.writes[i].before);
            log_text(" readback="); log_hex(v.writes[i].after); log_text("\n");
        }
    }
}

[[noreturn]] void reboot_host_cf9(bool checkpoint) noexcept {
    if (checkpoint) host_log_checkpoint();
    __asm__ volatile("outb %0,%1" : : "a"(static_cast<uint8_t>(6u)), "Nd"(static_cast<uint16_t>(0xcf9u)) : "memory");
    for (;;) __asm__ volatile("cli;hlt");
}

void report_io_instruction_diag(uint64_t rip, size_t (*fetch)(uint64_t, uint8_t[15])) noexcept {
    if (syle::diag::quiet() || !fetch)
        return;
    uint8_t bytes[15]{};
    const size_t count = fetch(rip, bytes);
    syle::diag::text("OVMF.CLOCK_APIC io_bytes rip="); syle::diag::hex(rip);
    syle::diag::text(" available="); syle::diag::hex(count);
    for (size_t i = 0; i < count; ++i) {
        syle::diag::text(" byte="); syle::diag::hex(bytes[i]);
    }
    syle::diag::text("\n");
}

void report_smp_failure(const syle_smp_failure_view &v) noexcept {
    log_text("FMG.LAPIC svr_writes="); log_hex(v.svr_changes);
    log_text(" svr="); log_hex(v.bsp_svr);
    log_text(" pic="); log_hex(v.legacy_pic_active); log_text("\n");
    if (v.log_ap_msr && (v.ap_reason == 31u || v.ap_reason == 32u)) {
        log_text("FMG.AP_MSR cpu="); log_hex(v.selected_ap);
        log_text(" msr="); log_hex(v.ap_msr); log_text("\n");
    }
    log_text("FMG.AP id="); log_hex(v.selected_ap);
    log_text(" entries="); log_hex(v.ap_entries);
    log_text(" init_count="); log_hex(v.ap_starts);
    log_text(" reason="); log_hex(v.ap_reason);
    log_text(" rip="); log_hex(v.ap_rip);
    log_text(" qual="); log_hex(v.ap_qual);
    log_text(" cr0="); log_hex(v.ap_cr0);
    log_text(" cr4="); log_hex(v.ap_cr4);
    log_text(" efer="); log_hex(v.ap_efer);
    log_text(" operand="); log_hex(v.ap_operand);
    log_text(" mmio_value="); log_hex(v.ap_mmio_value);
    log_text(" icr="); log_hex(v.icr_low); log_text("\n");
}

void report_guest_failure(const syle_guest_failure_view &v) noexcept {
    log_text("FMG.WINDOWS irq_handoff="); log_hex(v.irq_handoff);
    if (v.rd && (v.reason == 10u || v.reason == 16u || v.reason == 30u || v.reason == 52u)) {
        uint64_t field = 0;
        if (v.rd(0x0802u, &field)) { log_text(" cs="); log_hex(field); }
        if (v.rd(0x4816u, &field)) { log_text(" cs_ar="); log_hex(field); }
        if (v.rd(0x0804u, &field)) { log_text(" ss="); log_hex(field); }
        if (v.rd(0x4818u, &field)) { log_text(" ss_ar="); log_hex(field); }
        if (v.rd(0x4824u, &field)) { log_text(" interruptibility="); log_hex(field); }
        if (v.rd(0x6822u, &field)) { log_text(" pending_debug="); log_hex(field); }
        if (v.rd(0x681au, &field)) { log_text(" dr7="); log_hex(field); }
        if (v.rd(0x4016u, &field)) { log_text(" entry_event="); log_hex(field); }
    }
    log_text(" disk_bar="); log_hex(v.disk_bar);
    log_text(" disk_command="); log_hex(v.disk_command);
    log_text(" disk_status="); log_hex(v.disk_status);
    log_text(" disk_pfn="); log_hex(v.disk_pfn);
    log_text(" cmos_index="); log_hex(v.cmos_index);
    log_text(" ioapic_selector="); log_hex(v.ioapic_selector);
    log_text(" firmware_timer_masked="); log_hex(v.timer_masked);
    log_text(" firmware_timer_pending="); log_hex(v.timer_pending);
    log_text(" firmware_timer_isr="); log_hex(v.timer_isr);
    log_text(" irq_staged="); log_hex(v.irq_staged);
    log_text(" irq_accepted="); log_hex(v.irq_accepted);
    log_text(" lapic_eois="); log_hex(v.lapic_eois);
    log_text(" hpet_irq_enabled="); log_hex(v.hpet_irq_enabled);
    log_text(" rax="); log_hex(v.rax);
    log_text(" rdx="); log_hex(v.rdx); log_text("\n");
}

void report_apic_id_diag(const syle_apic_id_diag_view &v) noexcept {
    report_io_instruction_diag(v.rip, v.io_fetch);
    syle::diag::text("OVMF.CACHE_KVM APIC_ID_diag decoded="); syle::diag::hex(v.decoded);
    if (v.decoded) {
        syle::diag::text(" decoded_linear="); syle::diag::hex(v.decoded_linear);
        syle::diag::text(" next_rip="); syle::diag::hex(v.next_rip);
    }
    syle::diag::text(" observed_gla="); syle::diag::hex(v.observed_gla);
    syle::diag::text(" observed_gpa="); syle::diag::hex(v.observed_gpa);
    syle::diag::text(" cr0="); syle::diag::hex(v.cr0);
    syle::diag::text(" cr3="); syle::diag::hex(v.cr3);
    syle::diag::text(" cr4="); syle::diag::hex(v.cr4);
    syle::diag::text(" efer="); syle::diag::hex(v.efer);
    syle::diag::text(" advanced="); syle::diag::hex(v.advanced_ept_info);
    syle::diag::text("\n");
    if (v.walk.valid) {
        syle::diag::text("OVMF.CACHE_KVM APIC_ID_walk mode="); syle::diag::hex(v.walk.mode_ok);
        syle::diag::text(" canonical="); syle::diag::hex(v.walk.canonical);
        syle::diag::text(" read_ok="); syle::diag::hex(v.walk.read_ok);
        syle::diag::text(" read_gpa="); syle::diag::hex(v.walk.read_gpa);
        syle::diag::text(" attrs="); syle::diag::hex(v.walk.read_attributes);
        syle::diag::text(" write_ok="); syle::diag::hex(v.walk.write_ok);
        syle::diag::text(" write_gpa="); syle::diag::hex(v.walk.write_gpa);
        syle::diag::text(" write_attrs="); syle::diag::hex(v.walk.write_attributes);
        syle::diag::text(" stop="); syle::diag::hex(v.walk.stop);
        syle::diag::text("\n");
        const unsigned limit = v.walk.count < 4u ? v.walk.count : 4u;
        for (unsigned i = 0; i < limit; ++i) {
            syle::diag::text("OVMF.CACHE_KVM APIC_ID_PTE level="); syle::diag::hex(i);
            syle::diag::text(" entry_gpa="); syle::diag::hex(v.walk.entry_gpa[i]);
            syle::diag::text(" value="); syle::diag::hex(v.walk.entry_value[i]);
            syle::diag::text("\n");
        }
    }
}

void report_irq_lvt_diag(const syle_irq_lvt_diag_view &v) noexcept {
    report_io_instruction_diag(v.rip, v.io_fetch);
    syle::diag::text("OVMF.IRQ LVT_same_diag decoded="); syle::diag::hex(v.decoded);
    if (v.decoded) {
        syle::diag::text(" width="); syle::diag::hex(v.width);
        syle::diag::text(" write="); syle::diag::hex(v.write);
        syle::diag::text(" reg="); syle::diag::hex(v.reg);
        syle::diag::text(" value="); syle::diag::hex(v.store_value);
        syle::diag::text(" linear="); syle::diag::hex(v.linear);
        syle::diag::text(" next_rip="); syle::diag::hex(v.next_rip);
    }
    syle::diag::text(" observed_gla="); syle::diag::hex(v.observed_gla);
    syle::diag::text(" observed_gpa="); syle::diag::hex(v.observed_gpa);
    syle::diag::text(" flags="); syle::diag::hex(v.rflags);
    syle::diag::text(" blocking="); syle::diag::hex(v.blocking);
    syle::diag::text(" debug="); syle::diag::hex(v.pending_debug);
    syle::diag::text(" entry="); syle::diag::hex(v.entry_event);
    syle::diag::text("\n");
    for (unsigned i = 0; i < 16u; ++i) {
        syle::diag::text("OVMF.IRQ LVT_gpr index="); syle::diag::hex(i);
        syle::diag::text(" value="); syle::diag::hex(v.regs[i]);
    }
    syle::diag::text("OVMF.IRQ LVT_live fixed_value20020 last="); syle::diag::hex(v.timer_last);
    syle::diag::text(" origin="); syle::diag::hex(v.timer_origin);
    syle::diag::text(" deadline="); syle::diag::hex(v.timer_deadline);
    syle::diag::text(" period="); syle::diag::hex(v.timer_period);
    syle::diag::text(" expirations="); syle::diag::hex(v.timer_expirations);
    syle::diag::text(" pending="); syle::diag::hex(v.timer_pending);
    syle::diag::text(" ISR="); syle::diag::hex(v.timer_isr);
    syle::diag::text(" reserved="); syle::diag::hex(v.timer_reserved);
    syle::diag::text(" active_attempt="); syle::diag::hex(v.active_attempt);
    syle::diag::text(" terminal="); syle::diag::hex(v.timer_terminal);
    syle::diag::text(" source_epoch="); syle::diag::hex(v.source_epoch);
    syle::diag::text("\n");
    if (v.walk.valid) {
        syle::diag::text("OVMF.IRQ LVT_walk mode="); syle::diag::hex(v.walk.mode_ok);
        syle::diag::text(" read_ok="); syle::diag::hex(v.walk.read_ok);
        syle::diag::text(" write_ok="); syle::diag::hex(v.walk.write_ok);
        syle::diag::text(" write_gpa="); syle::diag::hex(v.walk.write_gpa);
        syle::diag::text(" write_attrs="); syle::diag::hex(v.walk.write_attributes);
        syle::diag::text(" stop="); syle::diag::hex(v.walk.stop);
        syle::diag::text(" VARS_backing_inapplicable\n");
        const unsigned limit = v.walk.count < 4u ? v.walk.count : 4u;
        for (unsigned i = 0; i < limit; ++i) {
            syle::diag::text("OVMF.IRQ LVT_PTE gpa="); syle::diag::hex(v.walk.entry_gpa[i]);
            syle::diag::text(" value="); syle::diag::hex(v.walk.entry_value[i]);
        }
    }
}

void report_disk_failed(const char *stage, uint64_t backend_line, uint64_t index,
                        void (*report_backing)(void *), void *ctx) noexcept {
    log_text("FMG.DISK_FAILED stage=");
    log_text(stage ? stage : "transport");
    log_text(" backend_line="); log_hex(backend_line);
    log_text(" index="); log_hex(index);
    if (report_backing)
        report_backing(ctx);
    log_text("\n");
}

void report_create_failed(uint64_t stage) noexcept {
    log_text("FMG.CREATE_FAILED stage="); log_hex(stage); log_text("\n");
}

void report_create_complete(uint64_t generation, uint64_t vmcs, uint64_t ept,
                            uint64_t allocated_delta) noexcept {
    log_text("FMG.CREATE generation="); log_hex(generation);
    log_text(" vmcs="); log_hex(vmcs);
    log_text(" ept="); log_hex(ept);
    log_text(" allocated_delta="); log_hex(allocated_delta);
    log_text("\n");
}

void report_smp_clock(uint64_t scaled_ap_slots, uint64_t idle_bsp_skips) noexcept {
    log_text("FMG.SMP_CLOCK scaled_ap_slots="); log_hex(scaled_ap_slots);
    log_text(" idle_bsp_skips="); log_hex(idle_bsp_skips);
    log_text("\n");
}

void report_gfx_release(uint64_t generation, uint64_t configs, uint64_t dma,
                        uint64_t frames, uint64_t pixels, uint64_t last_hash,
                        bool scanout_revoked) noexcept {
    log_text("GFX.RELEASE generation="); log_hex(generation);
    log_text(" configs="); log_hex(configs);
    log_text(" dma="); log_hex(dma);
    log_text(" frames="); log_hex(frames);
    log_text(" pixels="); log_hex(pixels);
    log_text(" last_hash="); log_hex(last_hash);
    log_text(" scanout_revoked="); log_hex(scanout_revoked);
    log_text("\n");
}

static void report_debug_vm_field(const char *name, uint32_t encoding,
                                  bool (*rd)(uint32_t, uint64_t *)) noexcept {
    uint64_t value = 0;
    log_text(name);
    if (rd && rd(encoding, &value))
        log_hex(value);
    else
        log_text("unavailable\n");
}

void report_debug_pf_snapshot(unsigned id, uint64_t address, uint64_t error,
                              const uint64_t gpr[15],
                              bool (*rd)(uint32_t, uint64_t *)) noexcept {
    static constexpr const char *names[15] = {
        "rax=", "rbx=", "rcx=", "rdx=", "rsi=", "rdi=", "rbp=",
        "r8=", "r9=", "r10=", "r11=", "r12=", "r13=", "r14=", "r15=",
    };
    log_text("L1 vCPU="); log_hex(id);
    log_text("fault VA="); log_hex(address);
    log_text("PF error="); log_hex(error);
    report_debug_vm_field("L1 RIP=", 0x681eu, rd);
    report_debug_vm_field("L1 RSP=", 0x681cu, rd);
    report_debug_vm_field("L1 CR3=", 0x6802u, rd);
    report_debug_vm_field("L1 RFLAGS=", 0x6820u, rd);
    if (gpr) {
        for (unsigned i = 0; i < 15u; ++i) {
            log_text(names[i]); log_hex(gpr[i]);
        }
    }
}

void report_debug_failed_step(unsigned line, uint64_t reason, bool vmcs_selected,
                              bool (*rd)(uint32_t, uint64_t *)) noexcept {
    log_text("source line="); log_hex(line);
    log_text("managed exit reason="); log_hex(reason);
    if (vmcs_selected) {
        report_debug_vm_field("guest RIP=", 0x681eu, rd);
        report_debug_vm_field("guest CR3=", 0x6802u, rd);
        report_debug_vm_field("exit qualification=", 0x6400u, rd);
    }
}

void report_debug_trace_cr0(unsigned cpu, bool entering, uint64_t prev_or_cur_reason,
                            uint64_t qualification, uint64_t rax, uint64_t rcx, uint64_t rdx,
                            bool (*rd)(uint32_t, uint64_t *)) noexcept {
    log_text(entering ? "KDB.CR0 ENTER cpu=" : "KDB.CR0 EXIT cpu="); log_hex(cpu);
    log_text("previous_or_current_reason="); log_hex(prev_or_cur_reason);
    report_debug_vm_field("rip=", 0x681eu, rd);
    report_debug_vm_field("rsp=", 0x681cu, rd);
    report_debug_vm_field("cs=", 0x0802u, rd);
    report_debug_vm_field("cr0=", 0x6800u, rd);
    report_debug_vm_field("cr0_mask=", 0x6000u, rd);
    report_debug_vm_field("cr0_shadow=", 0x6004u, rd);
    report_debug_vm_field(entering ? "entry_event=" : "exit_interruption=",
                          entering ? 0x4016u : 0x4404u, rd);
    if (!entering) {
        log_text("qualification="); log_hex(qualification);
    }
    log_text("rax="); log_hex(rax);
    log_text("rcx="); log_hex(rcx);
    log_text("rdx="); log_hex(rdx);
}

void report_debug_nested_exit(unsigned cpu, uint64_t reason, uint64_t qualification,
                              uint32_t msr, bool (*rd)(uint32_t, uint64_t *)) noexcept {
    log_text("L1 vCPU="); log_hex(cpu);
    log_text("L2 exit reason="); log_hex(reason);
    log_text("L2 exit qualification="); log_hex(qualification);
    report_debug_vm_field("L2 RIP=", 0x681eu, rd);
    if (reason == 48u)
        report_debug_vm_field("L2 guest physical address=", 0x2400u, rd);
    if (reason == 31u || reason == 32u) {
        log_text("L2 MSR="); log_hex(msr);
        report_debug_vm_field("L2 CS=", 0x0802u, rd);
    }
    if (reason == 0u)
        report_debug_vm_field("L2 exit interruption=", 0x4404u, rd);
}

}  // namespace syle::mach_report

extern "C" {

void syle_report_disk_queue_failure(struct firmware_memory *mem, uint32_t pfn, uint16_t bar,
                                    bool disk_failed, uint64_t failure_line, bool adapter_active,
                                    uint64_t last_index, bool vmcs_selected,
                                    bool (*rd)(uint32_t, uint64_t *)) {
    syle::mach_report::report_disk_queue_failure(mem, pfn, bar, disk_failed, failure_line,
                                                 adapter_active, last_index, vmcs_selected, rd);
}

void syle_report_l1_latency(const struct l1_latency *samples, unsigned cpu_count) {
    syle::mach_report::report_l1_latency(samples, cpu_count);
}

void syle_report_nested_irq0(uint64_t samples, uint64_t elapsed, uint64_t over_period, uint64_t ops_total) {
    syle::mach_report::report_nested_irq0(samples, elapsed, over_period, ops_total);
}

void syle_report_nested_failure_cpu(const struct syle_nested_failure_view *v) {
    if (v) syle::mach_report::report_nested_failure_cpu(*v);
}

void syle_report_ap_failure_tail(const char *step, unsigned cpu, bool current_exit, uint64_t reason,
                                 uint64_t rip, uint64_t qual, const uint64_t gpr[15]) {
    syle::mach_report::report_ap_failure_tail(step, cpu, current_exit, reason, rip, qual, gpr);
}

void syle_report_step_failure_core(uint64_t generation, unsigned line, uint64_t exits, uint64_t reason,
                                   const uint64_t gpr[15], bool vmcs_selected, bool show_rsi,
                                   bool extended_vmcs, uint64_t guest_cr4,
                                   bool (*rd)(uint32_t, uint64_t *),
                                   size_t (*fetch)(uint64_t, uint8_t[15]),
                                   bool (*reg_rd)(uint64_t *, unsigned, uint64_t *)) {
    syle::mach_report::report_step_failure_core(generation, line, exits, reason, gpr, vmcs_selected,
                                                show_rsi, extended_vmcs, guest_cr4, rd, fetch, reg_rd);
}

void syle_report_release_summary(const struct syle_release_summary *s) {
    if (s) syle::mach_report::report_release_summary(*s);
}

void syle_report_round_primary_exit(uint64_t reason, uint64_t rip, uint64_t qual, uint64_t cr0,
                                    uint64_t cr4, uint64_t efer, uint64_t rax, uint64_t rcx,
                                    bool (*rd)(uint32_t, uint64_t *)) {
    syle::mach_report::report_round_primary_exit(reason, rip, qual, cr0, cr4, efer, rax, rcx, rd);
}

void syle_report_round_dispatch_reject(uint64_t reason, uint64_t rip, uint64_t qual,
                                       const uint64_t gpr[15], void (*diag_insn)(uint64_t)) {
    syle::mach_report::report_round_dispatch_reject(reason, rip, qual, gpr, diag_insn);
}

void syle_report_e1_trace(const struct syle_e1_report_view *v) {
    if (v) syle::mach_report::report_e1_trace(*v);
}

void syle_machine_reboot_host_cf9(bool checkpoint) {
    syle::mach_report::reboot_host_cf9(checkpoint);
}

void syle_report_io_instruction_diag(uint64_t rip, size_t (*fetch)(uint64_t, uint8_t[15])) {
    syle::mach_report::report_io_instruction_diag(rip, fetch);
}

void syle_report_smp_failure(const struct syle_smp_failure_view *v) {
    if (v) syle::mach_report::report_smp_failure(*v);
}

void syle_report_guest_failure(const struct syle_guest_failure_view *v) {
    if (v) syle::mach_report::report_guest_failure(*v);
}

void syle_report_apic_id_diag(const struct syle_apic_id_diag_view *v) {
    if (v) syle::mach_report::report_apic_id_diag(*v);
}

void syle_report_irq_lvt_diag(const struct syle_irq_lvt_diag_view *v) {
    if (v) syle::mach_report::report_irq_lvt_diag(*v);
}

void syle_report_disk_failed(const char *stage, uint64_t backend_line, uint64_t index,
                             void (*report_backing)(void *), void *ctx) {
    syle::mach_report::report_disk_failed(stage, backend_line, index, report_backing, ctx);
}

void syle_report_create_failed(uint64_t stage) {
    syle::mach_report::report_create_failed(stage);
}

void syle_report_create_complete(uint64_t generation, uint64_t vmcs, uint64_t ept,
                                 uint64_t allocated_delta) {
    syle::mach_report::report_create_complete(generation, vmcs, ept, allocated_delta);
}

void syle_report_smp_clock(uint64_t scaled_ap_slots, uint64_t idle_bsp_skips) {
    syle::mach_report::report_smp_clock(scaled_ap_slots, idle_bsp_skips);
}

void syle_report_gfx_release(uint64_t generation, uint64_t configs, uint64_t dma,
                             uint64_t frames, uint64_t pixels, uint64_t last_hash,
                             bool scanout_revoked) {
    syle::mach_report::report_gfx_release(generation, configs, dma, frames, pixels, last_hash, scanout_revoked);
}

void syle_report_debug_pf_snapshot(unsigned id, uint64_t address, uint64_t error,
                                   const uint64_t gpr[15], bool (*rd)(uint32_t, uint64_t *)) {
    syle::mach_report::report_debug_pf_snapshot(id, address, error, gpr, rd);
}

void syle_report_debug_failed_step(unsigned line, uint64_t reason, bool vmcs_selected,
                                   bool (*rd)(uint32_t, uint64_t *)) {
    syle::mach_report::report_debug_failed_step(line, reason, vmcs_selected, rd);
}

void syle_report_debug_trace_cr0(unsigned cpu, bool entering, uint64_t prev_or_cur_reason,
                                 uint64_t qualification, uint64_t rax, uint64_t rcx, uint64_t rdx,
                                 bool (*rd)(uint32_t, uint64_t *)) {
    syle::mach_report::report_debug_trace_cr0(cpu, entering, prev_or_cur_reason, qualification, rax, rcx, rdx, rd);
}

void syle_report_debug_nested_exit(unsigned cpu, uint64_t reason, uint64_t qualification,
                                   uint32_t msr, bool (*rd)(uint32_t, uint64_t *)) {
    syle::mach_report::report_debug_nested_exit(cpu, reason, qualification, msr, rd);
}

}  // extern "C"
