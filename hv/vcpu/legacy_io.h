#ifndef SYLE_VCPU_LEGACY_IO_H
#define SYLE_VCPU_LEGACY_IO_H
#include "../platform/legacy_isa.h"
/* Serialized CPU access adapters: validate encoding, stage device effects,
 * commit RIP, then publish device/GPR state. False after a write attempt
 * forbids resume/replay; caller owns VMCS failure isolation. */
bool lpd_ports(struct lpd_domain*,uint64_t[15],uint64_t,uint64_t,unsigned,uint64_t,void*,bool(*)(void*,uint32_t,uint64_t));
bool lpd_pit_io(struct lpd_domain*,uint64_t[15],uint64_t,uint64_t,unsigned,uint64_t,void*,bool(*)(void*,uint32_t,uint64_t));
bool lpd_uart_io(struct lpd_domain*,uint64_t[15],uint64_t,uint64_t,unsigned,void*,bool(*)(void*,uint32_t,uint64_t));
#endif
