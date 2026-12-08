#ifndef SYLE_FIRMWARE_PMTIMER_H
#define SYLE_FIRMWARE_PMTIMER_H
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Immutable per-VM capabilities; platform tables must advertise the same
 * PM1 control, timer IRQ and S5 sleep type. No Guest identity is consulted. */
struct fpm_features { bool sci_control,timer_irq,s5; uint8_t s5_type; };
struct fpm_state {
 uint64_t origin,last,epoch,max_gap,ticks;
 struct fpm_features features;
 bool timer_irq_enabled,poweroff,sci_enabled;
 uint32_t pmba;uint8_t enable;bool ready,failed,timer_status;
};
bool fpm_init_features(struct fpm_state*,uint64_t,uint64_t,uint64_t,const struct fpm_features*);
bool fpm_init(struct fpm_state*,uint64_t epoch,uint64_t ref,uint64_t max_gap);
bool fpm_sample(struct fpm_state*,uint64_t epoch,uint64_t ref);
/* Only exact PMBA dword40 and PMREGMISC byte80. PMBA fixed selectable B000;
 * reset IO flag1/base0, decode disabled. Other registers/values rejected. */
bool fpm_config(struct fpm_state*,unsigned off,unsigned width,bool write,uint32_t*);
/* B008 timer reads; optional PM1 status/enable and SCI/S5 control are
 * admitted by the immutable features supplied at initialization. */
bool fpm_io(struct fpm_state*,uint64_t epoch,uint64_t ref,unsigned port,unsigned width,bool input,uint32_t*);
#ifdef __cplusplus
}
#endif
#endif
