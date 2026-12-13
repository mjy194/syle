#include "../../hvpp/hv/host/host_mp.h"
extern "C" void test_host_cpus(bool);
int syle::hv_runtime::host_cpus(bool acquire, const sg_memory_ops &, lvn_context &, bool, void (*)()) noexcept {
    test_host_cpus(acquire);
    return 0;
}

extern "C" bool test_lane_read(uint32_t, uint32_t, uint64_t *);
extern "C" bool test_lane_write(uint32_t, uint32_t, uint64_t);

bool syle::hv_runtime::read_lane(unsigned lane, uint32_t field, uint64_t &value) noexcept {
    return test_lane_read(lane, field, &value);
}

bool syle::hv_runtime::write_lane(unsigned lane, uint32_t field, uint64_t value) noexcept {
    return test_lane_write(lane, field, value);
}

extern "C" bool syle_hv_read_lane(uint32_t lane, uint32_t field, uint64_t *out) {
    return out && test_lane_read(lane, field, out);
}

extern "C" bool syle_hv_write_lane(uint32_t lane, uint32_t field, uint64_t value) {
    return test_lane_write(lane, field, value);
}

bool syle::hv_runtime::invalidate_root(uint64_t) noexcept {
    return true;
}

extern "C" uint32_t syle_hv_selected_lane(void) {
    return 0u;
}

uint32_t syle::hv_runtime::current_pcpu() noexcept {
    return 0u;
}

uint8_t syle::hv_runtime::call_on_pcpu(uint32_t target_pcpu, bool (*fn)(void *) noexcept, void *fn_ctx,
                                       uint64_t) noexcept {
    if (!fn)
        return 1u;
    if (target_pcpu == 0u)
        return fn(fn_ctx) ? 0u : 1u;
    return 2u;
}

bool syle::hv_runtime::is_call_retired(uint32_t, uint64_t) noexcept {
    return false;
}
