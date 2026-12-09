#include "../../../hv/firmware_port92.h"
#include "fw_devs.hpp"

bool fp92_io(uint16_t port, unsigned width, bool input, uint64_t *rax) {
    return rax && syle::vm_devices::fw_port92_io(port, width, input, *rax);
}
