#include "../../../hv/firmware_tpm_absent.h"
#include "fw_devs.hpp"

bool fta_mmio(uint64_t gpa, unsigned width, bool write, uint64_t *value) {
    return value && syle::vm_devices::fw_tpm_absent_mmio(gpa, width, write, *value);
}
