#include "../../hv/firmware_memory.h"
#include "legacy_bridge.hpp"

namespace {
    syle::memory_binding *find_binding(const firmware_memory *memory) noexcept {
        return syle::management().find_memory(memory);
    }
}  // namespace

extern "C" bool fwm_cpp_bind(firmware_memory *memory, const fwm_cpp_lifecycle_ops *ops) {
    return syle::management().bind_memory(memory, ops);
}

extern "C" bool fwm_cpp_can_reset(const firmware_memory *memory, bool retained) {
    auto *binding = find_binding(memory);
    return binding && binding->can_reset(retained);
}

extern "C" bool fwm_cpp_prepare(firmware_memory *memory, const sg_memory_ops *ops, const void *code, size_t code_size,
                                const void *vars, size_t vars_size, unsigned bits) {
    auto *binding = find_binding(memory);
    return binding && ops && binding->prepare(*ops, code, code_size, vars, vars_size, bits);
}

extern "C" bool fwm_cpp_publish(firmware_memory *memory) {
    auto *binding = find_binding(memory);
    return binding && binding->publish();
}

extern "C" bool fwm_cpp_release(firmware_memory *memory) {
    auto *binding = find_binding(memory);
    return binding && binding->close();
}

extern "C" bool fwm_cpp_retain(firmware_memory *memory) {
    auto *binding = find_binding(memory);
    return binding && binding->retain();
}

extern "C" bool fwm_cpp_warm_reset(firmware_memory *memory, const uint8_t *code, size_t bytes) {
    auto *binding = find_binding(memory);
    return binding && binding->warm_reset(code, bytes);
}

extern "C" bool fwm_cpp_query(const firmware_memory *memory, fwm_cpp_info *out) {
    auto *binding = find_binding(memory);
    if (!binding || !out)
        return false;
    *out = binding->_physical.query();
    // The old runner uses this state to choose retained restart vs full cleanup.
    // A healthy backing owner cannot hide a failed region/EPT transaction.
    if ((binding->_setup_failed || binding->_logical.failed()) &&
        (out->phase == fwm_cpp_ready || out->phase == fwm_cpp_published || out->phase == fwm_cpp_retained))
        out->phase = fwm_cpp_failed;
    return true;
}

extern "C" bool fwm_cpp_synchronize(firmware_memory *memory) {
    auto *binding = find_binding(memory);
    return binding && binding->synchronize();
}

extern "C" bool fwm_cpp_can_enter(const firmware_memory *memory) {
    auto *binding = find_binding(memory);
    return binding && binding->_logical.ready();
}
