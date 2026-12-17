#ifndef SYLE_HV_VMX_NESTED_CONTEXT_H
#define SYLE_HV_VMX_NESTED_CONTEXT_H

#include <stdbool.h>
#include <stdint.h>

#include "../../../../include/syle/host_cpu.h"
#include "vmx_nested_types.h"
#include "nested_ept.h"
#include "nested_ept_sparse.h"
#include "nested_vmx.h"
#ifndef SYLE_VMX_NESTED_MAX_FIELDS
#define SYLE_VMX_NESTED_MAX_FIELDS 96u
#endif

struct nested_vmcs_batch {
        struct {
                uint32_t field;
                uint64_t value;
        } entry[SYLE_VMX_NESTED_MAX_FIELDS];

        unsigned count;
};

#ifdef __cplusplus
    extern "C" {
#endif

    struct lvn_context;

#ifndef SYLE_GUEST_VCPU_COUNT
#ifdef SYLE_GUEST_VCPUS
#define SYLE_GUEST_VCPU_COUNT SYLE_GUEST_VCPUS
#else
#define SYLE_GUEST_VCPU_COUNT 1
#endif
#endif

    struct nested_page_budget {
            uint64_t vmcs;
            unsigned pages;
    };

#if defined(SYLE_RUNTIME_SMP) && (defined(SYLE_HOST_PARALLEL) || defined(SYLE_HOST_SMP))
#define NESTED_L1_CPUS 16u
#elif defined(SYLE_RUNTIME_SMP)
#define NESTED_L1_CPUS 8u
#elif (defined(SYLE_HOST_PARALLEL) || defined(SYLE_HOST_SMP)) && (SYLE_GUEST_VCPU_COUNT > 2)
#define NESTED_L1_CPUS (1u + HOST_AP_LIMIT)
#else
#define NESTED_L1_CPUS SYLE_GUEST_VCPU_COUNT
#endif

/* KVM can initialize every L2 vCPU on the same L1 CPU before running it. */
#if (defined(SYLE_HOST_PARALLEL) || defined(SYLE_HOST_SMP)) && (SYLE_GUEST_VCPU_COUNT > 2)
#define NESTED_PARKED_VMCS (SYLE_GUEST_VCPU_COUNT - 1u)
#else
#define NESTED_PARKED_VMCS (NESTED_L1_CPUS > 1 ? NESTED_L1_CPUS - 1 : 1)
#endif

#if (defined(SYLE_HOST_PARALLEL) || defined(SYLE_HOST_SMP)) && defined(SYLE_NESTED_VMX_TIMER) && NESTED_L1_CPUS > 2
#define SYLE_L2_TSC_SCALING
#endif

    struct nested_l1_context {
            struct nvmx vmcs, parked_vmcs[NESTED_PARKED_VMCS];
            uint64_t last_field;
#ifdef SYLE_KERNEL_DEBUG_NESTED
            uint32_t debug_cr0_exit;
#endif
#if NESTED_L1_CPUS > 2
            unsigned pause_backoff;
#endif
            struct cpu_control_state *l1_mode;
            struct lvn_context *l1_native;
            struct lvs_state *l1_state;
            struct lvs_ops *l1_ops;
            struct fbd_bank *debug;
            uint64_t *l1_page;
            /* L2 cache failure survives entry and virtual VMCS reset; fresh VM only. */
            struct fwb_state cache;
            struct {
                    uint64_t guest_cr0, guest_cr3, guest_cr4, eptp12, entry_count, exit_count, store_count;
                    uint64_t reason, qualification, gpa, vm_instruction_error;
                    uint64_t walk_status, fill_status, attempt, vectoring, exit_rip;
                    uint64_t stage, field, en, sec, event, rip, link;
                    uint8_t interrupt_vector;
                    bool entered, long_mode, unrestricted, suspended, halted, halt_if;
#ifdef SYLE_NESTED_VMX_TIMER
                    uint64_t timer_deadline;
                    bool timer_enabled;
#endif
#ifdef SYLE_L2_TSC_SCALING
                    uint32_t tsc_sequence;
#endif
#ifdef SYLE_TRACE_L2_CLOCK
                    bool trace_timer_pending;
#endif
#if defined(SYLE_HOST_PARALLEL) || defined(SYLE_HOST_SMP)
                    bool prefetched;
                    enum lvs_result outcome;
#endif
            } entry;

            struct nested_ept_sparse composed;
            struct nested_page_budget composed_budget;
            struct {
                    uint64_t root_hpa, eptp;
                    unsigned pages;
            } win_ept;
            uint64_t composed_source;
            /* Both physical VMCS pages stay pinned to the same CPU. A virtual
             * VMCLEAR, VMXOFF or guest teardown ends the VMCS02 lifetime. */
            struct {
                    uint64_t page, fields[SYLE_VMX_NESTED_MAX_FIELDS];
#ifdef SYLE_L2_TSC_SCALING
                    uint64_t tsc_multiplier;
#endif
                    bool launched;
            } cpu;
            struct {
                    uint64_t samples, begin, elapsed, over_period, vmx_ops, ops_begin, ops_total;
                    bool pending, eoi;
            } irq0_cost;
    };

#ifdef __cplusplus
    }
#endif
#endif /* SYLE_HV_VMX_NESTED_CONTEXT_H */
