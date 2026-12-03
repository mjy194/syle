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
    return access && syle::management().bind_lane_access(count, *access);
}

extern "C" bool syle_hv_read_lane(uint32_t lane, uint32_t field, uint64_t *out) {
    return out && syle::management().read_lane(lane, field, *out);
}

extern "C" bool syle_hv_write_lane(uint32_t lane, uint32_t field, uint64_t value) {
    return syle::management().write_lane(lane, field, value);
}

extern "C" vm_cpu_result syle_vm_ctx_enter_cpu(syle_vm_handle handle, uint32_t id, uint32_t owner_cpu, lvs_state *bank,
                                               const lvs_ops *ops,
                                               lvs_result (*execute)(void *, lvs_state *, const lvs_ops *),
                                               void *context) {
    if (!handle.owner)
        return {LVS_BAD_STATE, {}};
    const auto result =
        static_cast<syle::vm *>(handle.owner)->enter_cpu(handle.generation, id, owner_cpu, bank, ops, execute, context);
    return {result.status, result.exit};
}
