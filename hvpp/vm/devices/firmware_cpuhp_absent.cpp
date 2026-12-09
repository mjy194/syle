#include "../../../hv/firmware_cpuhp_absent.h"
#include "fw_devs.hpp"

bool fcha_io(uint16_t port, unsigned width, bool input, uint64_t *rax) {
    return rax && syle::vm_devices::fw_cpuhp_absent_io(port, width, input, *rax);
}
