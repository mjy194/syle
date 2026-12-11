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

bool syle::hv_runtime::invalidate_root(uint64_t) noexcept {
    return true;
}

extern "C" uint32_t syle_hv_selected_lane(void) {
    return 0u;
}
