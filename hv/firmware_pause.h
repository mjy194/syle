#ifndef SYLE_FIRMWARE_PAUSE_H
#define SYLE_FIRMWARE_PAUSE_H
#include "firmware_apic_transaction.h"
#ifdef __cplusplus
extern "C" {
#endif

struct fpa_state { uint64_t completed; bool busy,failed; };
struct fpa_trace {
 uint64_t rip,flags,length,primary,secondary;
 unsigned available;
 uint8_t bytes[2];
};
/* Fresh zeroed state for one serialized VMCS lifetime. The caller excludes
 * guest execution and freezes owned memory/page tables throughout this call.
 * The outer adapter proves current VMCS/EPT identity and safe host recovery.
 * Reads actual VMCS state and owned F3 90 bytes with PAUSE exiting and no PLE.
 * Address-mode admission follows fmm_fetch; the extended configuration also
 * admits validated user code segments.
 * Retires RF and the STI/MOV-SS interrupt shadow before advancing RIP, publishing completed last. A failed VMWRITE may have
 * taken effect: latch failed permanently, never resume/retry. Every rejection
 * also requires the caller to stop. No GPR, memory, timer or control writes.
 * VM-exit qualification has no PAUSE operand meaning and is not consulted. */
enum fat_result fpa_handle(struct fpa_state*,struct firmware_memory*,bool exclusive,
 void*,bool(*read)(void*,uint32_t,uint64_t*),
 bool(*write)(void*,uint32_t,uint64_t),struct fpa_trace*);
/* Real-mode adapter after caller proves reason 40, real mode and current
 * VMCS identity. Checks segment:offset, instruction bytes and event state;
 * uses the same failure receipt as protected-mode retirement. */
enum fat_result fpa_real_handle(struct fpa_state*,struct firmware_memory*,
 bool exclusive,uint64_t rip,unsigned length,void*,
 bool(*read)(void*,uint32_t,uint64_t*),bool(*write)(void*,uint32_t,uint64_t));
/* Commit an already validated PAUSE, for either real or protected mode.
 * Caller proves instruction bytes, current VMCS identity, execution mode and
 * next-IP validity, and freezes execution throughout validation/commit.
 * Any uncertain write or reentry poisons this state; never retry it. */
enum fat_result fpa_commit(struct fpa_state*,bool exclusive,uint64_t flags,
 uint64_t blocking,uint64_t next,void*,bool(*write)(void*,uint32_t,uint64_t));
#ifdef __cplusplus
}
#endif
#endif
