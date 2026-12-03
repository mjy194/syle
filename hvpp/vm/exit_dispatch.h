#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "../hv/cpu_exit.h"

#ifdef __cplusplus
    extern "C" {
#endif

    enum syle_vmx_exit_reason {
        SYLE_EXIT_EXCEPTION_NMI = 0,
        SYLE_EXIT_EXTERNAL_IRQ = 1,
        SYLE_EXIT_TRIPLE_FAULT = 2,
        SYLE_EXIT_IRQ_WINDOW = 7,
        SYLE_EXIT_CPUID = 10,
        SYLE_EXIT_HLT = 12,
        SYLE_EXIT_INVLPG = 14,
        SYLE_EXIT_RDPMC = 15,
        SYLE_EXIT_RDTSC = 16,
        SYLE_EXIT_VMCALL = 18,
        SYLE_EXIT_CR_ACCESS = 28,
        SYLE_EXIT_DR_ACCESS = 29,
        SYLE_EXIT_IO_INSN = 30,
        SYLE_EXIT_RDMSR = 31,
        SYLE_EXIT_WRMSR = 32,
        SYLE_EXIT_MONITOR_TRAP = 37,
        SYLE_EXIT_PAUSE = 40,
        SYLE_EXIT_TPR_THRESHOLD = 43,
        SYLE_EXIT_EPT_VIOLATION = 48,
        SYLE_EXIT_EPT_MISCONFIG = 49,
        SYLE_EXIT_PREEMPTION_TIMER = 52,
        SYLE_EXIT_WBINVD = 54,
        SYLE_EXIT_XSETBV = 55
    };

    enum vm_exit_action {
        VM_EXIT_CONTINUE = 0,
        VM_EXIT_PAUSE_BACKOFF,
        VM_EXIT_YIELD,
        VM_EXIT_POWER_OFF,
        VM_EXIT_RESET,
        VM_EXIT_UNHANDLED,
        VM_EXIT_FAULT
    };

    struct vm_exit_info {
            uint32_t cpu_id; /* Logical vCPU. */
            uint32_t reason;
            uint64_t qualification;
            uint64_t rip;
            uint32_t insn_len;
            uint64_t guest_gpa;
            uint64_t guest_gla;
            uint64_t guest_rflags;
            uint64_t vmcs;
            uint32_t valid;
            uint32_t owner_cpu;               /* Pinned physical executor, used for reentry detection. */
            uint32_t vectoring, interruption; /* Valid only with CPU_EXIT_EVENTS. */
    };

    struct vm_exit_receipt {
            uint32_t reason, vectoring, interruption;
    };

    /* Exit evidence belongs to this logical CPU and VMCS, before any reentry. */
    static inline bool vm_exit_receipt_read(const struct vm_exit_info *info, uint32_t cpu_id, uint64_t vmcs,
                                            struct vm_exit_receipt *out) {
        if (!out)
            return false;
        const struct vm_exit_receipt empty = {0, 0, 0};
        *out = empty;
        if (!info || !vmcs || info->cpu_id != cpu_id || info->vmcs != vmcs ||
            (info->valid & (CPU_EXIT_BASIC | CPU_EXIT_EVENTS)) != (CPU_EXIT_BASIC | CPU_EXIT_EVENTS) ||
            (info->reason & (1u << 31)))
            return false;
        out->reason = info->reason;
        out->vectoring = info->vectoring;
        out->interruption = info->interruption;
        return true;
    }

    typedef enum vm_exit_action (*vm_exit_handler_fn)(void *ctx, const struct vm_exit_info *info);

    struct vm_exit_handlers {
            void *ctx;
            vm_exit_handler_fn on_io;
            vm_exit_handler_fn on_mmio;
            vm_exit_handler_fn on_cpuid;
            vm_exit_handler_fn on_rdmsr;
            vm_exit_handler_fn on_wrmsr;
            vm_exit_handler_fn on_cr_access;
            vm_exit_handler_fn on_hlt;
            vm_exit_handler_fn on_pause;
            vm_exit_handler_fn on_exception;
            vm_exit_handler_fn on_external_irq;
            vm_exit_handler_fn on_irq_window;
            vm_exit_handler_fn on_preemption_timer;
            vm_exit_handler_fn on_fallback;
            vm_exit_handler_fn on_invlpg;
            vm_exit_handler_fn on_rdpmc;
            vm_exit_handler_fn on_rdtsc;
            vm_exit_handler_fn on_dr_access;
            vm_exit_handler_fn on_wbinvd;
            vm_exit_handler_fn on_xsetbv;
            vm_exit_handler_fn on_vmx_instruction;
            vm_exit_handler_fn on_monitor_trap;
            vm_exit_handler_fn on_tpr_threshold;
    };

    /* Stateless table-driven VM-exit dispatch for C runtime adapters. */
    enum vm_exit_action syle_vm_dispatch_exit(const struct vm_exit_handlers *handlers, const struct vm_exit_info *info);

#ifdef __cplusplus
    }
#endif
