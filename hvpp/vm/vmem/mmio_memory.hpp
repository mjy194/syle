#ifndef SYLE_VM_VMEM_MMIO_MEMORY_HPP
#define SYLE_VM_VMEM_MMIO_MEMORY_HPP

extern "C" {
#include "../../../hv/firmware_mmio_memory.h"

/* Legacy composition hook. Not a policy source supplied by the guest. */
bool fmm_profile_allow_mmio64(void);
}

#endif
