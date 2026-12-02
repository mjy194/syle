#ifndef SYLE_FIRMWARE_CPU_MODE_H
#define SYLE_FIRMWARE_CPU_MODE_H
#include <stdbool.h>
#include <stdint.h>
/* Pure restricted tiny-ROM mode-transition model, not a general x86 emulator.
 * Guest read shadows only; caller must apply hardware fixed bits, update VMCS
 * EFER.LMA and VM-entry IA32e together, and fail-stop on partial commit.
 */
struct fcm_state { uint64_t cr0,cr3,cr4,efer; bool ia32e; };
#ifdef SYLE_M2_WINDOWS
#define FCM_FSGSBASE (UINT64_C(1)<<16)
#define FCM_OSXSAVE (UINT64_C(1)<<18)
#define FCM_EXTRA (FCM_FSGSBASE|FCM_OSXSAVE)
static inline bool fcm_xcr0_write(uint32_t *bank,uint32_t index,uint64_t value){
 if(index||(value!=1&&value!=3))return false;
 *bank=(uint32_t)value;return true;
}
#define FCM_PCE (UINT64_C(1)<<8)
#else
#define FCM_EXTRA UINT64_C(0)
#define FCM_PCE UINT64_C(0)
#endif
enum fcm_register { FCM_CR0,FCM_CR3,FCM_CR4,FCM_EFER };
bool fcm_write(const struct fcm_state*,uint64_t ram_size,enum fcm_register,uint64_t,struct fcm_state*);
#endif
