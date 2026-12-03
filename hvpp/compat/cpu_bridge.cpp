#include "../hv/cpu_abi.h"
#include "legacy_bridge.hpp"

extern "C" bool syle_vm_bind_cpu(unsigned id, lvs_state *bank) {
    return syle::management().bind_cpu(id, bank);
}

extern "C" bool syle_vm_close_cpu(unsigned id, lvs_state *bank) {
    return syle::management().close_cpu(id, bank);
}
