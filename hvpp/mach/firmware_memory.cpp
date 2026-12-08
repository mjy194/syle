#include "../../hv/firmware_memory.h"
#include "../../hv/mach_profile.h"
#include "mach_mem_backing.h"

bool fwm_warm_reset_supported(void) { return syle_mach_active_profile()->win_guest_policy; }

void fwm_wipe_profile_extras(firmware_memory *m) {
#ifdef SYLE_FWM_HAS_WIN_MSRS
    if (m && syle_mach_active_profile()->win_guest_policy)
        m->win_msrs = {};
#else
    (void)m;
#endif
}

bool fwm_update_types(firmware_memory *m) { return fwm_update_ram_types(m); }
