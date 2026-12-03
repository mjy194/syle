#pragma once
#include "registers.h"
#include "cpu_state.h"

#ifdef __cplusplus
extern "C" {
#endif
/* Guest architectural registers, not VMCS encodings. GPR numbering is Intel
 * encoding order. No host state, interrupt-injection receipts or VMX controls. */
enum cpu_register {
 CPU_RAX, CPU_RCX, CPU_RDX, CPU_RBX, CPU_RSP, CPU_RBP, CPU_RSI, CPU_RDI,
 CPU_R8, CPU_R9, CPU_R10, CPU_R11, CPU_R12, CPU_R13, CPU_R14, CPU_R15,
 CPU_RIP, CPU_RFLAGS, CPU_CR0, CPU_CR2, CPU_CR3, CPU_CR4, CPU_EFER,
 CPU_ES_SELECTOR, CPU_CS_SELECTOR, CPU_SS_SELECTOR, CPU_DS_SELECTOR,
 CPU_FS_SELECTOR, CPU_GS_SELECTOR, CPU_LDTR_SELECTOR, CPU_TR_SELECTOR,
 CPU_ES_BASE, CPU_CS_BASE, CPU_SS_BASE, CPU_DS_BASE, CPU_FS_BASE, CPU_GS_BASE,
 CPU_LDTR_BASE, CPU_TR_BASE,
 CPU_ES_LIMIT, CPU_CS_LIMIT, CPU_SS_LIMIT, CPU_DS_LIMIT, CPU_FS_LIMIT, CPU_GS_LIMIT,
 CPU_LDTR_LIMIT, CPU_TR_LIMIT,
 CPU_ES_ACCESS, CPU_CS_ACCESS, CPU_SS_ACCESS, CPU_DS_ACCESS, CPU_FS_ACCESS, CPU_GS_ACCESS,
 CPU_LDTR_ACCESS, CPU_TR_ACCESS,
 CPU_GDTR_BASE, CPU_IDTR_BASE, CPU_GDTR_LIMIT, CPU_IDTR_LIMIT,
 CPU_DR0, CPU_DR1, CPU_DR2, CPU_DR3, CPU_DR6, CPU_DR7, CPU_DEBUGCTL,
 CPU_PAT, CPU_SYSENTER_CS, CPU_SYSENTER_ESP, CPU_SYSENTER_EIP,
 CPU_STAR, CPU_LSTAR, CPU_CSTAR, CPU_SFMASK, CPU_KERNEL_GS_BASE, CPU_TSC_AUX,
 CPU_INTERRUPTIBILITY, CPU_ACTIVITY, CPU_PENDING_DEBUG,
 CPU_XCR0, CPU_PMC0, CPU_PMC1, CPU_PERFEVTSEL0, CPU_PERFEVTSEL1,
 CPU_PERF_GLOBAL_CTRL, CPU_PERF_GLOBAL_STATUS, CPU_PERF_PMI_PENDING,
 CPU_REGISTER_COUNT
};
/* Every callback runs on the pinned owner with its VMCS current. identity must
 * identify that VMCS (VMPTRST in production); zero is not a valid identity.
 * A pending update may never be applied to another VMCS, including nested L2. */
struct cpu_arch_backend {
 struct cpu_vmcs_io vmcs;
 uint64_t (*identity)(void*);
 struct cpu_fixed_bits fixed;
 struct cpu_control_state *controls;
};
bool syle_vcpu_bind_architecture(struct lvs_state*,const struct cpu_arch_backend*);
bool syle_vcpu_read_register(struct lvs_state*,enum cpu_register,uint64_t*);
bool syle_vcpu_stage_register(struct lvs_state*,enum cpu_register,uint64_t);
#ifdef __cplusplus
}
#endif
