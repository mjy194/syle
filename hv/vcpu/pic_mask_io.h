#ifndef SYLE_VCPU_PIC_MASK_IO_H
#define SYLE_VCPU_PIC_MASK_IO_H
#include "../devices/pic/masked.h"
/* CPU encoding and RIP commit adapters for the restricted masked PIC model.
 * Device register access is declared separately by devices/pic/masked.h. */
bool lpic_io_flags(struct lpic_state*,uint64_t gpr[15],uint64_t rip,unsigned cpl,
 uint64_t reason,uint64_t qualification,unsigned length,uint64_t rflags,void*,bool(*write)(void*,uint32_t,uint64_t));
bool lpic_io(struct lpic_state*,uint64_t gpr[15],uint64_t rip,unsigned cpl,
 uint64_t reason,uint64_t qualification,unsigned length,void*,bool(*write)(void*,uint32_t,uint64_t));
#endif
