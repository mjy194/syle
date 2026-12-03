#pragma once
#include <stdbool.h>
#include <stdint.h>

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
        SYLE_EXIT_RDTSC = 16,
        SYLE_EXIT_VMCALL = 18,
        SYLE_EXIT_CR_ACCESS = 28,
        SYLE_EXIT_DR_ACCESS = 29,
        SYLE_EXIT_IO_INSN = 30,
        SYLE_EXIT_RDMSR = 31,
        SYLE_EXIT_WRMSR = 32,
        SYLE_EXIT_PAUSE = 40,
        SYLE_EXIT_EPT_VIOLATION = 48,
        SYLE_EXIT_EPT_MISCONFIG = 49,
        SYLE_EXIT_PREEMPTION_TIMER = 52,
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
            uint32_t cpu_id;
            uint32_t reason;
            uint64_t qualification;
            uint64_t rip;
            uint32_t insn_len;
            uint64_t guest_gpa;
            uint64_t guest_gla;
            uint64_t guest_rflags;
    };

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
    };

    /* Stateless table-driven VM-exit dispatch for C runtime adapters. */
    enum vm_exit_action syle_vm_dispatch_exit(const struct vm_exit_handlers *handlers, const struct vm_exit_info *info);

#ifdef __cplusplus
    }
#endif
