#include "../mach_profile.h"
#include <assert.h>

int main(void) {
    const struct syle_mach_profile *p = syle_mach_active_profile();
#ifdef EXPECT_EXTENDED
    assert(p->msr_bmp && p->tsc_sync && p->s5_menu && p->warm_restart);
#else
    assert(!p->msr_bmp && !p->s5_menu && !p->warm_restart);
#endif
#ifdef EXPECT_HIGH_RAM
    assert(p->high_ram);
#else
    assert(!p->high_ram);
#endif
#ifdef EXPECT_TSC_SYNC
    assert(p->tsc_sync);
#else
    assert(!p->tsc_sync);
#endif
    assert(p == syle_mach_active_profile());
}
