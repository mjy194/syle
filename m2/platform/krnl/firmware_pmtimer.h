#ifndef SYLE_FIRMWARE_PMTIMER_H
#define SYLE_FIRMWARE_PMTIMER_H
#include <stdint.h>
#include <stdbool.h>
/* Host-only PIIX4 PM subset draft; not a complete PCI function or ACPI table.
 * Same admitted Hv 10MHz reference/epoch as RTC/APIC, fixed 3579545Hz 24-bit
 * counter read as dword. The Windows profile routes enabled PM timer
 * status through SCI on GSI 9.
 * Caller owns lifecycle, stages register transactions, never rolls back fatal. */
struct fpm_state {
 uint64_t origin,last,epoch,max_gap,ticks;
 #ifdef SYLE_FPM_SCI_CONTROL
 #ifdef SYLE_M2_WINDOWS
 bool timer_irq_enabled;
 bool poweroff;
 #endif
 bool sci_enabled;
#endif
 uint32_t pmba;uint8_t enable;bool ready,failed,timer_status;
};
bool fpm_init(struct fpm_state*,uint64_t epoch,uint64_t ref,uint64_t max_gap);
bool fpm_sample(struct fpm_state*,uint64_t epoch,uint64_t ref);
/* Only exact PMBA dword40 and PMREGMISC byte80. PMBA fixed selectable B000;
 * reset IO flag1/base0, decode disabled. Other registers/values rejected. */
bool fpm_config(struct fpm_state*,unsigned off,unsigned width,bool write,uint32_t*);
/* Enabled B008 dword reads. SCI profile also accepts B004 word control
 * reads/writes limited to SCI_EN. Windows also decodes PM1 status and enable. */
bool fpm_io(struct fpm_state*,uint64_t epoch,uint64_t ref,unsigned port,unsigned width,bool input,uint32_t*);
#endif
