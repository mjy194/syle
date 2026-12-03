#ifndef SYLE_PLATFORM_LEGACY_ISA_H
#define SYLE_PLATFORM_LEGACY_ISA_H
#include "../../hvpp/vm/devices/pit/channel0.h"
#include "../../hvpp/vm/devices/pic/master.h"
#include "../../hvpp/vm/devices/pic/masked.h"
#include "../../hvpp/vm/devices/uart/runtime.h"
/* ISA platform composition: PIC master/slave mask state, PIT0 and COM1.
 * Device sources are configured per instance; no Guest OS policy belongs here.
 * All mutable device data is committed together. After any value copy call
 * lpd_bind before use: UART callback must target this copy's master.
 * Helpers require single-BSP serialization and no reserved ticket. Device
 * access and send/recv publish neither result nor domain on failure. */
/* UART sub-character numerator, denominator derived from divisor/LCR. */
struct lpd_domain {uint64_t uart_fraction;bool replay_periodic;struct pit0 timer;struct pic_master_04 master;struct lpic_state slave;struct linux_uart_runtime uart;bool failed;};
bool lpd_init(struct lpd_domain*,uint64_t);
bool lpd_init_sources(struct lpd_domain*,uint64_t,uint8_t sources);
void lpd_bind(struct lpd_domain*);
bool lpd_valid(const struct lpd_domain*);
bool lpd_entry_ok(const struct lpd_domain*,uint64_t);
bool lpd_sync(struct lpd_domain*);
bool lpd_tick(struct lpd_domain*,uint64_t);
/* Device-only accesses: no GPR/RIP/VMCS arguments. Failure leaves domain
 * and value unchanged. CPU adapters use a staged domain until retirement. */
bool lpd_pic_access(struct lpd_domain*,unsigned port,bool write,uint8_t*,uint64_t rflags);
bool lpd_uart_access(struct lpd_domain*,unsigned port,bool write,uint8_t*);
bool lpd_pit_access(struct lpd_domain*,uint64_t tick,unsigned port,bool write,uint8_t*);
bool lpd_send(struct lpd_domain*,uint8_t,bool*);
bool lpd_recv(struct lpd_domain*,bool*,uint8_t*);
#endif
