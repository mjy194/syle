#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Architectural read shadows; hardware fixed bits are applied only at commit. */
struct cpu_control_state { uint64_t cr0,cr3,cr4,efer; bool ia32e; };
struct cpu_vmcs_io {
 void *context;
 bool (*read)(void*,uint32_t,uint64_t*);
 bool (*write)(void*,uint32_t,uint64_t);
};
struct cpu_fixed_bits { uint64_t cr0_fixed0,cr0_fixed1,cr4_fixed0,cr4_fixed1; };
/* Intel GPR numbering, with RSP resident in VMCS. On failure, outputs and the
 * software bank are unchanged. Caller excludes entries and selects its VMCS. */
bool cpu_gpr_read(const uint64_t[15],unsigned,uint64_t*,void*,bool(*)(void*,uint32_t,uint64_t*));
bool cpu_gpr_write(uint64_t[15],unsigned,uint64_t,void*,bool(*)(void*,uint32_t,uint64_t));
/* Commit actual CRs, read shadows, EFER and entry IA32e together. Policy has
 * already admitted the requested mode. Partial hardware writes require stop;
 * software current is published only after all writes succeed. */
enum cpu_control_result { CPU_CONTROL_REJECTED, CPU_CONTROL_COMMITTED, CPU_CONTROL_PARTIAL };
enum cpu_control_result cpu_control_commit(struct cpu_control_state*,const struct cpu_control_state*,
 const struct cpu_fixed_bits*,const struct cpu_vmcs_io*);
#ifdef __cplusplus
}
#endif
