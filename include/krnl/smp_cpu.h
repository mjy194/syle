#ifndef SYLE_SMP_CPU_H
#define SYLE_SMP_CPU_H
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
#ifndef HOST_AP_LIMIT
#if defined(SYLE_HOST_CPU_COUNT)
#if SYLE_HOST_CPU_COUNT < 2 || SYLE_HOST_CPU_COUNT > 128
#error "SYLE_HOST_CPU_COUNT must include the BSP and 1 to 127 APs"
#endif
#define HOST_AP_LIMIT (SYLE_HOST_CPU_COUNT-1u)
#else
#define HOST_AP_LIMIT 127u
#endif
#endif
volatile uint64_t *smp_cpu_vmx_fault_slot(void);
/* BSP initializes valid=0 before startup and
 * reads fields only after acquire-loading valid. Fault handling never logs. */
struct smp_cpu_fault {
    uint64_t vector,error,rip,cr2;
    uint32_t valid;
};
extern const unsigned char smp_trampoline_start[],smp_trampoline_end[];
/* BSP-only, before SIPI. Fresh private 4K page and stack; no reuse while AP
 * may execute. Physical low page must be identity mapped by supplied CR3.
 * CR3 is a <4GiB page base; page/stack/C entry/context/private CPU tables must
 * be mapped in this page table. Caller gates long mode, PAE and NX support.
 * Entry and context follow SysV x86-64 ABI; entry must not return. */
bool smp_bootstrap_prepare(void *page,uint64_t physical,uint64_t cr3,
    uint64_t stack_top,void (*entry)(void *),void *context);
struct smp_cpu_boot {
    uint32_t apic_id;
    uint64_t stack_top;
    void *context;
};
/* Immutable APIC-indexed launch records in the same sealed SIPI page. */
bool smp_bootstrap_prepare_many(void *page,uint64_t physical,uint64_t cr3,
    void (*entry)(void *),const struct smp_cpu_boot *cpus,unsigned count);
/* Called on AP, IF=0, exactly once, before any diagnostic work. Installs
 * private GDT/TSS/IST/IDT; no firmware or BSP exception-state dependency.
 * The tiny pre-init transition window has no general exception recovery. */
void smp_cpu_init(struct smp_cpu_fault *fault);
void smp_cpu_init_at(unsigned slot,struct smp_cpu_fault *fault);
/* AP-only, after init and while IF=0. Install once before interrupts are
 * enabled; caller must not replace while a callback can run. Interrupt gate
 * clears IF; callback must not enable it. Callback owns APIC EOI, if needed.
 * Callback must use kernel general-register-only/no-red-zone ABI. */
void smp_cpu_set_ipi(void (*handler)(void *),void *context);
/* BSP-only, while IF=0. Installs the BSP's dedicated vector 0x40 IPI callback
 * used by APs to trigger lock-free BSP maintenance (e.g. INVEPT). */
void smp_cpu_set_bsp_ipi(void (*handler)(void *),void *context);
#ifdef __cplusplus
}
#endif
#endif
