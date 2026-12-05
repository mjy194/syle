#include "firmware_memory.h"
#include "../hvpp/boot/firmware_memory_backing.h"

/* Build profile stays outside the common storage/backing implementation. */
bool fwm_warm_reset_supported(void){
#ifdef SYLE_WINDOWS_GUEST
 return true;
#else
 return false;
#endif
}
void fwm_wipe_profile_extras(struct firmware_memory *m){
#ifdef SYLE_WINDOWS_GUEST
 m->win_msrs=(struct win_cpu_msrs){0};
#else
 (void)m;
#endif
}
#ifdef SYLE_WINDOWS_GUEST
bool fwm_update_types(struct firmware_memory *m){return fwm_update_ram_types(m);}
#endif
