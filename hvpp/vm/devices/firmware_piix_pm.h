#ifndef SYLE_FIRMWARE_PIIX_PM_H
#define SYLE_FIRMWARE_PIIX_PM_H
#include "../../../hv/firmware_pci_probe.h"
#include "../../../hv/firmware_pmtimer.h"
/* absent_dword_port is a platform-declared unclaimed probe port, zero for none. */
struct fpp_features {struct fpm_features pm;uint16_t absent_dword_port;};
struct fpp_state {struct fpi_state pci;struct fpm_state pm;uint16_t absent_dword_port;bool failed,busy;};
bool fpp_init_features(struct fpp_state*,uint64_t,uint64_t,uint64_t,const struct fpp_features*);
bool fpp_init(struct fpp_state*,uint64_t epoch,uint64_t ref,uint64_t max_gap);
/* Exact limited PM config function00:01.3, no fabricated PCI header. Unknown
 * offsets at this present subset stop, never absent-all1. Old discovery reused.
 * Supports unprefixed byte/dword or 66-prefixed word forms in 32/64-bit
 * operand-default code; caller validates CS.L/CS.D, not 16-bit defaults.
 * Caller exclusive; busy detects synchronous reentry, not concurrent access.
 * Sample effects persist, configuration/GPR publish only
 * after RIP succeeds; any failure forbids resume. SCI status and S5 requests follow the supplied PM features; the platform
 * routes SCI and performs shutdown only after this transaction commits. */
bool fpp_io(struct fpp_state*,uint64_t gpr[15],uint64_t rip,unsigned cpl,uint64_t qualification,unsigned length,uint64_t epoch,uint64_t ref,const uint8_t *instruction,unsigned available,bool exclusive,void*,bool(*)(void*,uint32_t,uint64_t));
#endif
