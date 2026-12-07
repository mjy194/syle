#ifndef SYLE_MACH_FIRMWARE_REPORTS_H
#define SYLE_MACH_FIRMWARE_REPORTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct firmware_memory;
struct l1_latency;

struct syle_nested_failure_view {
    unsigned cpu;
    uint64_t walk_status, fill_status, attempt, vectoring, exit_rip;
    uint64_t stage, field, en, sec, event, rip, link;
    uint64_t eptp12, entry_count, exit_count, store_count;
    uint64_t guest_cr0, guest_cr3, guest_cr4;
    uint64_t entered, reason, qualification, gpa, vm_instruction_error;
};

struct syle_release_summary {
    bool has_win_profile;
    uint64_t hpet_exits, hpet_ticks, pause_exits, pause_ticks;
    uint64_t generation, baseline_pages, after_pages;
    bool vmx_active;
    uint64_t vmxon_page, vmcs_page;
    bool ept_released, adapter_revoked;
    uint64_t disk_reads, disk_writes, disk_flushes, irq5_receipts;
    uint64_t rx_sent, rx_delivered, tx_produced, tx_received;
};

struct syle_e1_call_entry {
    uint64_t ip, target;
};

struct syle_e1_write_entry {
    uint64_t ip, value;
    unsigned before, after;
};

struct syle_e1_report_view {
    const char *boundary;
    unsigned sequence, entry_tpr, steps, lost, calls, count;
    uint64_t interrupted_ip, handler_ip, iret_ip, interrupted_sp;
    uint64_t ip, sp, tpr;
    const struct syle_e1_call_entry *last_calls;
    const struct syle_e1_write_entry *writes;
};

void syle_report_disk_queue_failure(struct firmware_memory *mem, uint32_t pfn, uint16_t bar,
                                    bool disk_failed, uint64_t failure_line, bool adapter_active,
                                    uint64_t last_index, bool vmcs_selected,
                                    bool (*rd)(uint32_t, uint64_t *));
void syle_report_l1_latency(const struct l1_latency *samples, unsigned cpu_count);
void syle_report_nested_irq0(uint64_t samples, uint64_t elapsed, uint64_t over_period, uint64_t ops_total);
void syle_report_nested_failure_cpu(const struct syle_nested_failure_view *v);
void syle_report_ap_failure_tail(const char *step, unsigned cpu, bool current_exit, uint64_t reason,
                                 uint64_t rip, uint64_t qual, const uint64_t gpr[15]);
void syle_report_step_failure_core(uint64_t generation, unsigned line, uint64_t exits, uint64_t reason,
                                   const uint64_t gpr[15], bool vmcs_selected, bool show_rsi,
                                   bool extended_vmcs, uint64_t guest_cr4,
                                   bool (*rd)(uint32_t, uint64_t *),
                                   size_t (*fetch)(uint64_t, uint8_t[15]),
                                   bool (*reg_rd)(uint64_t *, unsigned, uint64_t *));
void syle_report_release_summary(const struct syle_release_summary *s);
void syle_report_round_primary_exit(uint64_t reason, uint64_t rip, uint64_t qual, uint64_t cr0,
                                    uint64_t cr4, uint64_t efer, uint64_t rax, uint64_t rcx,
                                    bool (*rd)(uint32_t, uint64_t *));
void syle_report_round_dispatch_reject(uint64_t reason, uint64_t rip, uint64_t qual,
                                       const uint64_t gpr[15], void (*diag_insn)(uint64_t));
void syle_report_e1_trace(const struct syle_e1_report_view *v);
void syle_machine_reboot_host_cf9(bool checkpoint);

void syle_report_io_instruction_diag(uint64_t rip, size_t (*fetch)(uint64_t, uint8_t[15]));

struct syle_smp_failure_view {
    uint64_t svr_changes;
    uint32_t bsp_svr;
    bool legacy_pic_active;
    bool log_ap_msr;
    unsigned selected_ap;
    uint32_t ap_msr;
    uint64_t ap_entries, ap_starts, ap_reason, ap_rip, ap_qual;
    uint64_t ap_cr0, ap_cr4, ap_efer;
    uint64_t ap_operand, ap_mmio_value;
    uint32_t icr_low;
};
void syle_report_smp_failure(const struct syle_smp_failure_view *v);

struct syle_guest_failure_view {
    uint64_t reason;
    bool irq_handoff;
    uint32_t disk_bar, disk_pfn;
    uint16_t disk_command;
    uint8_t disk_status, cmos_index, ioapic_selector;
    bool timer_masked, timer_pending, timer_isr, hpet_irq_enabled;
    uint64_t irq_staged, irq_accepted, lapic_eois, rax, rdx;
    bool (*rd)(uint32_t, uint64_t *);
};
void syle_report_guest_failure(const struct syle_guest_failure_view *v);

struct syle_pte_walk_view {
    bool valid;
    bool mode_ok, canonical, read_ok, write_ok;
    uint64_t read_gpa, read_attributes, write_gpa, write_attributes;
    unsigned stop;
    unsigned count;
    uint64_t entry_gpa[4];
    uint64_t entry_value[4];
};

struct syle_apic_id_diag_view {
    uint64_t rip;
    size_t (*io_fetch)(uint64_t, uint8_t[15]);
    bool decoded;
    uint64_t decoded_linear, next_rip;
    uint64_t observed_gla, observed_gpa;
    uint64_t cr0, cr3, cr4, efer;
    bool advanced_ept_info;
    struct syle_pte_walk_view walk;
};
void syle_report_apic_id_diag(const struct syle_apic_id_diag_view *v);

struct syle_irq_lvt_diag_view {
    uint64_t rip;
    size_t (*io_fetch)(uint64_t, uint8_t[15]);
    bool decoded;
    unsigned width, reg;
    bool write;
    uint64_t store_value, linear, next_rip;
    uint64_t observed_gla, observed_gpa;
    uint64_t rflags, blocking, pending_debug, entry_event;
    uint64_t regs[16];
    uint64_t timer_last, timer_origin, timer_deadline, timer_period, timer_expirations;
    bool timer_pending, timer_isr, timer_reserved, timer_terminal;
    uint64_t active_attempt, source_epoch;
    struct syle_pte_walk_view walk;
};
void syle_report_irq_lvt_diag(const struct syle_irq_lvt_diag_view *v);

void syle_report_disk_failed(const char *stage, uint64_t backend_line, uint64_t index,
                             void (*report_backing)(void *), void *ctx);
void syle_report_create_failed(uint64_t stage);
void syle_report_create_complete(uint64_t generation, uint64_t vmcs, uint64_t ept,
                                 uint64_t allocated_delta);
void syle_report_smp_clock(uint64_t scaled_ap_slots, uint64_t idle_bsp_skips);
void syle_report_gfx_release(uint64_t generation, uint64_t configs, uint64_t dma,
                             uint64_t frames, uint64_t pixels, uint64_t last_hash,
                             bool scanout_revoked);
void syle_report_debug_pf_snapshot(unsigned id, uint64_t address, uint64_t error,
                                   const uint64_t gpr[15], bool (*rd)(uint32_t, uint64_t *));
void syle_report_debug_failed_step(unsigned line, uint64_t reason, bool vmcs_selected,
                                   bool (*rd)(uint32_t, uint64_t *));
void syle_report_debug_trace_cr0(unsigned cpu, bool entering, uint64_t prev_or_cur_reason,
                                 uint64_t qualification, uint64_t rax, uint64_t rcx, uint64_t rdx,
                                 bool (*rd)(uint32_t, uint64_t *));
void syle_report_debug_nested_exit(unsigned cpu, uint64_t reason, uint64_t qualification,
                                   uint32_t msr, bool (*rd)(uint32_t, uint64_t *));

#ifdef __cplusplus
}
#endif
#endif
