#include "../hv/cpu_abi.h"
#include "legacy_bridge.hpp"

extern "C" bool syle_vm_bind_cpu(unsigned id, lvs_state *bank) {
    return syle::management().bind_cpu(id, bank);
}

extern "C" bool syle_vm_close_cpu(unsigned id, lvs_state *bank) {
    return syle::management().close_cpu(id, bank);
}

extern "C" bool syle_vm_bind_execution(const vm_run_ops *ops, uint64_t budget) {
    return ops && syle::management().bind_execution(*ops, budget);
}

extern "C" bool syle_vm_run(void *context, vm_run_result *out) {
    if (!out)
        return false;
    vm_run_result result{VM_ROUND_FAILED, 0};
    const bool ok = syle::management().run(context, result);
    *out = result;
    return ok;
}

extern "C" bool syle_hv_bind_lane_access(uint32_t count, const syle_host_lane_access *access) {
    return access && syle::management().lanes().bind_access(count, *access);
}

extern "C" bool syle_hv_read_lane(uint32_t lane, uint32_t field, uint64_t *out) {
    return out && syle::management().lanes().read(lane, field, *out);
}

extern "C" bool syle_hv_write_lane(uint32_t lane, uint32_t field, uint64_t value) {
    return syle::management().lanes().write(lane, field, value);
}
